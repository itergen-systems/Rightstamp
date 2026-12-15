#include "config/configLoader.hpp"

#include "style/styleRegistry.hpp"
#include "templating/templateEngine.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rightstamp::config {

namespace {

std::optional<std::size_t> nodeLine(const toml::node& node) {
	const auto beginLine = node.source().begin.line;
	if (beginLine == 0) {
		return std::nullopt;
	}
	return static_cast<std::size_t>(beginLine);
}

void addDiagnostic(std::vector<Diagnostic>& diagnostics,
				   std::string section,
				   std::string key,
				   std::optional<std::size_t> line,
				   std::string message) {
	diagnostics.push_back(Diagnostic{std::move(section), std::move(key), line, std::move(message)});
}

util::Result<std::string, std::string> readTextFile(const std::filesystem::path& path) {
	std::error_code ec;
	if (!std::filesystem::exists(path, ec) || ec) {
		return util::Result<std::string, std::string>::err("file does not exist: '" + path.string() + "'");
	}
	if (!std::filesystem::is_regular_file(path, ec) || ec) {
		return util::Result<std::string, std::string>::err("path is not a regular file: '" + path.string() + "'");
	}

	std::ifstream stream(path, std::ios::binary);
	if (!stream.is_open()) {
		return util::Result<std::string, std::string>::err("failed to open file: '" + path.string() + "'");
	}

	std::ostringstream buffer;
	buffer << stream.rdbuf();
	if (stream.bad()) {
		return util::Result<std::string, std::string>::err("failed to read file: '" + path.string() + "'");
	}

	return util::Result<std::string, std::string>::ok(buffer.str());
}

std::string normalizeLineEndings(std::string input) {
	std::string out;
	out.reserve(input.size());
	for (std::size_t i = 0; i < input.size(); ++i) {
		if (input[i] == '\r' && i + 1 < input.size() && input[i + 1] == '\n') {
			continue;
		}
		out.push_back(input[i]);
	}
	return out;
}

std::optional<std::vector<std::string>> parseStringArray(const toml::node& node,
														 const std::string& section,
														 const std::string& key,
														 std::vector<Diagnostic>& diagnostics) {
	const auto* array = node.as_array();
	if (array == nullptr) {
		addDiagnostic(diagnostics, section, key, nodeLine(node), "expected an array of strings");
		return std::nullopt;
	}

	std::vector<std::string> values;
	values.reserve(array->size());
	bool hadError = false;

	for (std::size_t i = 0; i < array->size(); ++i) {
		const toml::node& elem = (*array)[i];
		const auto* strVal = elem.as_string();
		if (strVal == nullptr) {
			addDiagnostic(diagnostics,
						  section,
						  key + "[" + std::to_string(i) + "]",
						  nodeLine(elem),
						  "expected a string element");
			hadError = true;
			continue;
		}
		values.push_back(strVal->get());
	}

	if (hadError) {
		return std::nullopt;
	}
	return values;
}

std::vector<PathMatcher> parsePathMatcherArray(const toml::node& node,
											   const std::string& section,
											   const std::string& key,
											   std::vector<Diagnostic>& diagnostics) {
	std::vector<PathMatcher> matchers;
	const auto* array = node.as_array();
	if (array == nullptr) {
		addDiagnostic(diagnostics, section, key, nodeLine(node), "expected an array of glob or regex patterns");
		return matchers;
	}

	matchers.reserve(array->size());
	for (std::size_t i = 0; i < array->size(); ++i) {
		const toml::node& elem = (*array)[i];
		const auto* strVal = elem.as_string();
		const std::string elemKey = key + "[" + std::to_string(i) + "]";
		if (strVal == nullptr) {
			addDiagnostic(diagnostics, section, elemKey, nodeLine(elem), "expected a string pattern");
			continue;
		}

		auto compiled = PathMatcher::compile(strVal->get());
		if (!compiled) {
			addDiagnostic(diagnostics, section, elemKey, nodeLine(elem), compiled.error());
			continue;
		}
		matchers.push_back(std::move(compiled).value());
	}

	return matchers;
}

void parsePropsTable(const toml::table& table,
					 const std::string& section,
					 PropertyMap& outProps,
					 std::vector<Diagnostic>& diagnostics) {
	for (const auto& [keyObj, node] : table) {
		const std::string key{keyObj.str()};
		if (const auto* strVal = node.as_string(); strVal != nullptr) {
			outProps.insert_or_assign(key, strVal->get());
		} else if (const auto* boolVal = node.as_boolean(); boolVal != nullptr) {
			outProps.insert_or_assign(key, boolVal->get());
		} else if (const auto* intVal = node.as_integer(); intVal != nullptr) {
			outProps.insert_or_assign(key, intVal->get());
		} else if (const auto* arrVal = node.as_array(); arrVal != nullptr) {
			if (auto strings = parseStringArray(node, section, key, diagnostics); strings.has_value()) {
				outProps.insert_or_assign(key, std::move(*strings));
			}
		} else {
			addDiagnostic(diagnostics,
						  section,
						  key,
						  nodeLine(node),
						  "unsupported property type (allowed: string, bool, integer, or array of strings)");
		}
	}
}

void parseGitSection(const toml::table& table, GitConfig& git, std::vector<Diagnostic>& diagnostics) {
	for (const auto& [keyObj, node] : table) {
		const std::string_view key = keyObj.str();
		if (key == "follow_renames") {
			if (const auto* boolVal = node.as_boolean(); boolVal != nullptr) {
				git.followRenames = boolVal->get();
			} else {
				addDiagnostic(diagnostics, "git", "follow_renames", nodeLine(node), "expected a boolean");
			}
		} else if (key == "respect_gitignore") {
			if (const auto* boolVal = node.as_boolean(); boolVal != nullptr) {
				git.respectGitignore = boolVal->get();
			} else {
				addDiagnostic(diagnostics, "git", "respect_gitignore", nodeLine(node), "expected a boolean");
			}
		} else {
			addDiagnostic(diagnostics, "git", std::string{key}, nodeLine(node), "unknown key in [git]");
		}
	}
}

void parseCommentStylesSection(const toml::table& table,
							   std::map<std::string, CommentStyleDefinition, std::less<>>& commentStyles,
							   std::vector<Diagnostic>& diagnostics) {
	for (const auto& [nameObj, node] : table) {
		const std::string name{nameObj.str()};
		const std::string section = "comment_styles." + name;
		const auto* styleTable = node.as_table();
		if (styleTable == nullptr) {
			addDiagnostic(diagnostics, "comment_styles", name, nodeLine(node), "expected a table");
			continue;
		}

		CommentStyleDefinition def;
		def.name = name;

		for (const auto& [fieldObj, fieldNode] : *styleTable) {
			const std::string_view field = fieldObj.str();
			if (field == "open" || field == "line" || field == "close") {
				const auto* strVal = fieldNode.as_string();
				if (strVal == nullptr) {
					addDiagnostic(diagnostics, section, std::string{field}, nodeLine(fieldNode), "expected a string");
					continue;
				}
				if (field == "open") {
					def.open = strVal->get();
				} else if (field == "line") {
					def.line = strVal->get();
				} else {
					def.close = strVal->get();
				}
			} else {
				addDiagnostic(diagnostics,
							  section,
							  std::string{field},
							  nodeLine(fieldNode),
							  "unknown key in [" + section + "]");
			}
		}

		const bool hasLine = !def.line.empty();
		const bool hasBlock = !def.open.empty() && !def.close.empty();
		if (!hasLine && !hasBlock) {
			addDiagnostic(diagnostics,
						  section,
						  "",
						  nodeLine(node),
						  "comment style must define a non-empty 'line' prefix or both 'open' and 'close' delimiters");
			continue;
		}
		if (def.open.empty() != def.close.empty()) {
			addDiagnostic(diagnostics,
						  section,
						  "",
						  nodeLine(node),
						  "'open' and 'close' delimiters must either both be set or both be omitted");
			continue;
		}

		commentStyles.insert_or_assign(name, std::move(def));
	}
}

void parseLicenseEntry(const toml::table& table,
					   std::size_t index,
					   const std::optional<std::filesystem::path>& baseDir,
					   std::set<std::string, std::less<>>& seenNames,
					   std::vector<LicenseRule>& licenses,
					   std::vector<Diagnostic>& diagnostics) {
	const std::string section = "license[" + std::to_string(index) + "]";
	LicenseRule rule;

	bool hasName = false;
	bool hasIncludes = false;
	bool hasText = false;
	bool hasFile = false;
	std::optional<std::size_t> fileLine;
	std::string fileRelPath;

	for (const auto& [keyObj, node] : table) {
		const std::string_view key = keyObj.str();
		if (key == "name") {
			hasName = true;
			const auto* strVal = node.as_string();
			if (strVal == nullptr) {
				addDiagnostic(diagnostics, section, "name", nodeLine(node), "expected a string");
			} else if (strVal->get().empty()) {
				addDiagnostic(diagnostics, section, "name", nodeLine(node), "license name cannot be empty");
			} else {
				rule.name = strVal->get();
				if (!seenNames.insert(rule.name).second) {
					addDiagnostic(diagnostics,
								  section,
								  "name",
								  nodeLine(node),
								  "duplicate license name '" + rule.name + "'");
				}
			}
		} else if (key == "includes") {
			hasIncludes = true;
			rule.includes = parsePathMatcherArray(node, section, "includes", diagnostics);
			if (const auto* arr = node.as_array(); arr != nullptr && arr->empty()) {
				addDiagnostic(diagnostics, section, "includes", nodeLine(node), "'includes' must not be empty");
			}
		} else if (key == "excludes") {
			rule.excludes = parsePathMatcherArray(node, section, "excludes", diagnostics);
		} else if (key == "text") {
			hasText = true;
			const auto* strVal = node.as_string();
			if (strVal == nullptr) {
				addDiagnostic(diagnostics, section, "text", nodeLine(node), "expected a string");
			} else {
				rule.text = normalizeLineEndings(strVal->get());
			}
		} else if (key == "file") {
			hasFile = true;
			fileLine = nodeLine(node);
			const auto* strVal = node.as_string();
			if (strVal == nullptr) {
				addDiagnostic(diagnostics, section, "file", fileLine, "expected a string path");
			} else if (strVal->get().empty()) {
				addDiagnostic(diagnostics, section, "file", fileLine, "'file' path cannot be empty");
			} else {
				fileRelPath = strVal->get();
			}
		} else if (key == "replaces") {
			const auto* array = node.as_array();
			if (array == nullptr) {
				addDiagnostic(diagnostics, section, "replaces", nodeLine(node), "expected an array of regex strings");
			} else {
				rule.replaces.reserve(array->size());
				for (std::size_t i = 0; i < array->size(); ++i) {
					const toml::node& elem = (*array)[i];
					const std::string elemKey = "replaces[" + std::to_string(i) + "]";
					const auto* strVal = elem.as_string();
					if (strVal == nullptr) {
						addDiagnostic(diagnostics, section, elemKey, nodeLine(elem), "expected a regex string");
						continue;
					}
					auto compiled = RegexPattern::compile(strVal->get());
					if (!compiled) {
						addDiagnostic(diagnostics, section, elemKey, nodeLine(elem), compiled.error());
						continue;
					}
					rule.replaces.push_back(std::move(compiled).value());
				}
			}
		} else if (key == "props") {
			const auto* propsTable = node.as_table();
			if (propsTable == nullptr) {
				addDiagnostic(diagnostics, section, "props", nodeLine(node), "expected a table");
			} else {
				parsePropsTable(*propsTable, section + ".props", rule.props, diagnostics);
			}
		} else {
			addDiagnostic(diagnostics, section, std::string{key}, nodeLine(node), "unknown key in [[license]]");
		}
	}

	bool templateLoaded = false;
	if (!hasName) {
		addDiagnostic(diagnostics, section, "name", nodeLine(table), "missing required field 'name'");
	}
	if (!hasIncludes) {
		addDiagnostic(diagnostics, section, "includes", nodeLine(table), "missing required field 'includes'");
	}
	if (hasText && hasFile) {
		addDiagnostic(diagnostics,
					  section,
					  "file",
					  fileLine,
					  "'text' and 'file' are mutually exclusive; specify only one");
	} else if (!hasText && !hasFile) {
		addDiagnostic(diagnostics, section, "text", nodeLine(table), "must specify either 'text' or 'file'");
	} else if (hasText) {
		templateLoaded = true;
	} else if (hasFile && !fileRelPath.empty()) {
		if (!baseDir.has_value()) {
			addDiagnostic(diagnostics,
						  section,
						  "file",
						  fileLine,
						  "cannot resolve relative 'file' path without a base directory");
		} else {
			std::filesystem::path resolved = std::filesystem::path{fileRelPath};
			if (resolved.is_relative()) {
				resolved = *baseDir / resolved;
			}
			auto content = readTextFile(resolved);
			if (!content) {
				addDiagnostic(diagnostics, section, "file", fileLine, content.error());
			} else {
				rule.sourceFile = resolved;
				rule.text = normalizeLineEndings(std::move(content).value());
				templateLoaded = true;
			}
		}
	}

	if (templateLoaded) {
		if (auto parsedTemplate = templating::Template::parse(rule.text); !parsedTemplate) {
			addDiagnostic(diagnostics,
						  section,
						  hasFile ? "file" : "text",
						  hasFile ? fileLine : nodeLine(table),
						  "invalid template syntax: " + parsedTemplate.error().format());
		}
	}

	licenses.push_back(std::move(rule));
}

void parseStyleEntry(const toml::table& table,
					 std::size_t index,
					 std::vector<StyleRule>& styles,
					 std::vector<Diagnostic>& diagnostics) {
	const std::string section = "style[" + std::to_string(index) + "]";
	StyleRule rule;
	bool hasStyle = false;

	for (const auto& [keyObj, node] : table) {
		const std::string_view key = keyObj.str();
		if (key == "extensions") {
			if (auto exts = parseStringArray(node, section, "extensions", diagnostics); exts.has_value()) {
				for (std::size_t i = 0; i < exts->size(); ++i) {
					std::string ext = (*exts)[i];
					if (!ext.empty() && ext.front() == '.') {
						ext.erase(ext.begin());
					}
					if (ext.empty()) {
						addDiagnostic(diagnostics,
									  section,
									  "extensions[" + std::to_string(i) + "]",
									  nodeLine(node),
									  "extension cannot be empty");
						continue;
					}
					rule.extensions.push_back(std::move(ext));
				}
			}
		} else if (key == "filenames") {
			if (auto names = parseStringArray(node, section, "filenames", diagnostics); names.has_value()) {
				for (std::size_t i = 0; i < names->size(); ++i) {
					const std::string& name = (*names)[i];
					if (name.empty()) {
						addDiagnostic(diagnostics,
									  section,
									  "filenames[" + std::to_string(i) + "]",
									  nodeLine(node),
									  "filename cannot be empty");
						continue;
					}
					if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
						addDiagnostic(diagnostics,
									  section,
									  "filenames[" + std::to_string(i) + "]",
									  nodeLine(node),
									  "filename must be a basename without path separators");
						continue;
					}
					rule.filenames.push_back(name);
				}
			}
		} else if (key == "style") {
			hasStyle = true;
			const auto* strVal = node.as_string();
			if (strVal == nullptr) {
				addDiagnostic(diagnostics, section, "style", nodeLine(node), "expected a string");
			} else if (strVal->get().empty()) {
				addDiagnostic(diagnostics, section, "style", nodeLine(node), "'style' cannot be empty");
			} else {
				rule.style = strVal->get();
			}
		} else if (key == "accept") {
			if (auto accepted = parseStringArray(node, section, "accept", diagnostics); accepted.has_value()) {
				for (std::size_t i = 0; i < accepted->size(); ++i) {
					if ((*accepted)[i].empty()) {
						addDiagnostic(diagnostics,
									  section,
									  "accept[" + std::to_string(i) + "]",
									  nodeLine(node),
									  "accepted style name cannot be empty");
						continue;
					}
					rule.accept.push_back((*accepted)[i]);
				}
			}
		} else {
			addDiagnostic(diagnostics, section, std::string{key}, nodeLine(node), "unknown key in [[style]]");
		}
	}

	if (!hasStyle) {
		addDiagnostic(diagnostics, section, "style", nodeLine(table), "missing required field 'style'");
	}
	if (rule.extensions.empty() && rule.filenames.empty()) {
		addDiagnostic(diagnostics,
					  section,
					  "",
					  nodeLine(table),
					  "[[style]] must specify at least one entry in 'extensions' or 'filenames'");
	}

	styles.push_back(std::move(rule));
}

} // namespace

util::Result<Config, std::vector<Diagnostic>> loadConfigFromString(
	std::string_view tomlContent,
	const std::optional<std::filesystem::path>& baseDir) {
	toml::table root;
	try {
		root = toml::parse(tomlContent);
	} catch (const toml::parse_error& err) {
		std::optional<std::size_t> line;
		if (err.source().begin.line > 0) {
			line = static_cast<std::size_t>(err.source().begin.line);
		}
		return util::Result<Config, std::vector<Diagnostic>>::err(
			std::vector<Diagnostic>{Diagnostic{"root", "", line, std::string{err.description()}}});
	}

	Config config;
	if (baseDir.has_value()) {
		config.baseDir = *baseDir;
	}

	std::vector<Diagnostic> diagnostics;
	bool hasLicenseArray = false;

	for (const auto& [keyObj, node] : root) {
		const std::string_view key = keyObj.str();
		if (key == "excludes") {
			config.excludes = parsePathMatcherArray(node, "root", "excludes", diagnostics);
		} else if (key == "git") {
			const auto* gitTable = node.as_table();
			if (gitTable == nullptr) {
				addDiagnostic(diagnostics, "root", "git", nodeLine(node), "expected a table");
			} else {
				parseGitSection(*gitTable, config.git, diagnostics);
			}
		} else if (key == "props") {
			const auto* propsTable = node.as_table();
			if (propsTable == nullptr) {
				addDiagnostic(diagnostics, "root", "props", nodeLine(node), "expected a table");
			} else {
				parsePropsTable(*propsTable, "props", config.props, diagnostics);
			}
		} else if (key == "comment_styles") {
			const auto* stylesTable = node.as_table();
			if (stylesTable == nullptr) {
				addDiagnostic(diagnostics, "root", "comment_styles", nodeLine(node), "expected a table");
			} else {
				parseCommentStylesSection(*stylesTable, config.commentStyles, diagnostics);
			}
		} else if (key == "license") {
			hasLicenseArray = true;
			const auto* licenseArray = node.as_array();
			if (licenseArray == nullptr || !licenseArray->is_array_of_tables()) {
				addDiagnostic(diagnostics, "root", "license", nodeLine(node), "expected an array of [[license]] tables");
			} else {
				std::set<std::string, std::less<>> seenNames;
				config.licenses.reserve(licenseArray->size());
				for (std::size_t i = 0; i < licenseArray->size(); ++i) {
					const auto* entryTable = (*licenseArray)[i].as_table();
					if (entryTable == nullptr) {
						addDiagnostic(diagnostics,
									  "license[" + std::to_string(i) + "]",
									  "",
									  nodeLine((*licenseArray)[i]),
									  "expected a table");
						continue;
					}
					parseLicenseEntry(*entryTable, i, baseDir, seenNames, config.licenses, diagnostics);
				}
			}
		} else if (key == "style") {
			const auto* styleArray = node.as_array();
			if (styleArray == nullptr || !styleArray->is_array_of_tables()) {
				addDiagnostic(diagnostics, "root", "style", nodeLine(node), "expected an array of [[style]] tables");
			} else {
				config.styles.reserve(styleArray->size());
				for (std::size_t i = 0; i < styleArray->size(); ++i) {
					const auto* entryTable = (*styleArray)[i].as_table();
					if (entryTable == nullptr) {
						addDiagnostic(diagnostics,
									  "style[" + std::to_string(i) + "]",
									  "",
									  nodeLine((*styleArray)[i]),
									  "expected a table");
						continue;
					}
					parseStyleEntry(*entryTable, i, config.styles, diagnostics);
				}
			}
		} else {
			addDiagnostic(diagnostics, "root", std::string{key}, nodeLine(node), "unknown top-level key");
		}
	}

	if (!hasLicenseArray || config.licenses.empty()) {
		const bool alreadyReportedLicenseError = std::any_of(
			diagnostics.begin(), diagnostics.end(), [](const Diagnostic& diag) {
				return diag.section == "root" && diag.key == "license";
			});
		if (!alreadyReportedLicenseError) {
			addDiagnostic(diagnostics,
						  "root",
						  "license",
						  std::nullopt,
						  "configuration must define at least one [[license]] block");
		}
	}

	for (std::size_t i = 0; i < config.styles.size(); ++i) {
		const StyleRule& styleRule = config.styles[i];
		const std::string section = "style[" + std::to_string(i) + "]";
		const auto isKnownStyle = [&](std::string_view styleName) {
			return style::isBuiltinCommentStyle(styleName) || config.commentStyles.contains(styleName);
		};

		if (!styleRule.style.empty() && !isKnownStyle(styleRule.style)) {
			addDiagnostic(diagnostics,
						  section,
						  "style",
						  std::nullopt,
						  "unknown comment style '" + styleRule.style + "'");
		}
		for (std::size_t j = 0; j < styleRule.accept.size(); ++j) {
			if (!isKnownStyle(styleRule.accept[j])) {
				addDiagnostic(diagnostics,
							  section,
							  "accept[" + std::to_string(j) + "]",
							  std::nullopt,
							  "unknown comment style '" + styleRule.accept[j] + "'");
			}
		}
	}

	if (!diagnostics.empty()) {
		return util::Result<Config, std::vector<Diagnostic>>::err(std::move(diagnostics));
	}

	return util::Result<Config, std::vector<Diagnostic>>::ok(std::move(config));
}

util::Result<Config, std::vector<Diagnostic>> loadConfigFromFile(const std::filesystem::path& filePath) {
	auto content = readTextFile(filePath);
	if (!content) {
		return util::Result<Config, std::vector<Diagnostic>>::err(
			std::vector<Diagnostic>{Diagnostic{"root", "", std::nullopt, content.error()}});
	}

	const std::filesystem::path baseDir = filePath.parent_path();
	auto loaded = loadConfigFromString(content.value(), baseDir);
	if (!loaded) {
		return loaded;
	}

	loaded.value().configPath = filePath;
	loaded.value().baseDir = baseDir;
	return loaded;
}

} // namespace rightstamp::config
