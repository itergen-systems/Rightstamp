/*
 * Copyright (c) 2026 Itergen Systems Ltd.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     https://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "config/configLoader.hpp"

#include "style/styleRegistry.hpp"
#include "templating/templateEngine.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <toml++/toml.hpp>
#include <utility>
#include <vector>

namespace rightstamp::config {

namespace {

struct SemVerCore {
	int major = 0;
	int minor = 0;
	int patch = 0;

	[[nodiscard]] constexpr auto operator<=>(const SemVerCore&) const noexcept = default;
};

std::optional<int> parseStrictVersionComponent(std::string_view part) {
	if (part.empty()) {
		return std::nullopt;
	}
	if (part.size() > 1 && part[0] == '0') {
		return std::nullopt;
	}
	int value = 0;
	for (const char ch : part) {
		if (ch < '0' || ch > '9') {
			return std::nullopt;
		}
		if (value > 100000000) {
			return std::nullopt;
		}
		value = (value * 10) + static_cast<int>(ch - '0');
	}
	return value;
}

std::optional<SemVerCore> parseStrictSemVerCore(std::string_view raw) {
	const std::size_t firstDot = raw.find('.');
	if (firstDot == std::string_view::npos) {
		return std::nullopt;
	}
	const std::size_t secondDot = raw.find('.', firstDot + 1);
	if (secondDot == std::string_view::npos) {
		return std::nullopt;
	}
	if (raw.find('.', secondDot + 1) != std::string_view::npos) {
		return std::nullopt;
	}

	const auto major = parseStrictVersionComponent(raw.substr(0, firstDot));
	const auto minor = parseStrictVersionComponent(raw.substr(firstDot + 1, secondDot - firstDot - 1));
	const auto patch = parseStrictVersionComponent(raw.substr(secondDot + 1));
	if (!major.has_value() || !minor.has_value() || !patch.has_value()) {
		return std::nullopt;
	}
	return SemVerCore{.major = *major, .minor = *minor, .patch = *patch};
}

std::optional<SemVerCore> extractRunningSemVerCore(std::string_view runningVersion) {
	std::string_view corePart = runningVersion;
	if (corePart.starts_with('v')) {
		corePart.remove_prefix(1);
	}
	const std::size_t suffixPos = corePart.find_first_of("-+");
	if (suffixPos != std::string_view::npos) {
		corePart = corePart.substr(0, suffixPos);
	}
	return parseStrictSemVerCore(corePart);
}

std::optional<std::size_t> nodeLine(const toml::node& node) {
	const auto beginLine = node.source().begin.line;
	if (beginLine == 0) {
		return std::nullopt;
	}
	return static_cast<std::size_t>(beginLine);
}

void addDiagnostic(std::vector<Diagnostic>& diagnostics, std::string section, std::string key,
    std::optional<std::size_t> line, std::string message) {
	diagnostics.push_back(
	    Diagnostic{.section = std::move(section), .key = std::move(key), .line = line, .message = std::move(message)});
}

enum class MinVersionStatus : std::uint8_t {
	Ok,
	ShortCircuitUpgradeRequired,
};

MinVersionStatus evaluateMinVersion(
    const toml::table& root, std::string_view runningVersion, Config& config, std::vector<Diagnostic>& diagnostics) {
	const toml::node* minVerNode = root.get("min_version");
	if (minVerNode == nullptr) {
		return MinVersionStatus::Ok;
	}

	const auto* minVerStr = minVerNode->as_string();
	if (minVerStr == nullptr) {
		addDiagnostic(
		    diagnostics, "root", "min_version", nodeLine(*minVerNode), "expected a SemVer string in 'X.Y.Z' format");
		return MinVersionStatus::Ok;
	}

	const std::string& requiredRaw = minVerStr->get();
	const auto requiredCore = parseStrictSemVerCore(requiredRaw);
	if (!requiredCore.has_value()) {
		addDiagnostic(diagnostics, "root", "min_version", nodeLine(*minVerNode),
		    "invalid SemVer '" + requiredRaw + "' (expected strict 'X.Y.Z', e.g. '0.2.0')");
		return MinVersionStatus::Ok;
	}

	config.minVersion = requiredRaw;
	const auto runningCore = extractRunningSemVerCore(runningVersion);
	if (runningCore.has_value() && *runningCore < *requiredCore) {
		const std::string message = "configuration requires Rightstamp >= " + requiredRaw + " (running " +
		    std::string{runningVersion} + "); please upgrade Rightstamp";
		addDiagnostic(diagnostics, "root", "min_version", nodeLine(*minVerNode), message);
		return MinVersionStatus::ShortCircuitUpgradeRequired;
	}
	return MinVersionStatus::Ok;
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

std::optional<std::vector<std::string>> parseStringArray(
    const toml::node& node, const std::string& section, const std::string& key, std::vector<Diagnostic>& diagnostics) {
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
			addDiagnostic(
			    diagnostics, section, key + "[" + std::to_string(i) + "]", nodeLine(elem), "expected a string element");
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

std::vector<PathMatcher> parsePathMatcherArray(
    const toml::node& node, const std::string& section, const std::string& key, std::vector<Diagnostic>& diagnostics) {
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

void parsePropsTable(
    const toml::table& table, const std::string& section, PropertyMap& outProps, std::vector<Diagnostic>& diagnostics) {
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
			addDiagnostic(diagnostics, section, key, nodeLine(node),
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

std::optional<std::size_t> parsePreambleBlankLines(
    const toml::node& node, const std::string& section, std::vector<Diagnostic>& diagnostics) {
	const auto* intVal = node.as_integer();
	if (intVal == nullptr) {
		addDiagnostic(diagnostics, section, "preamble_blank_lines", nodeLine(node), "expected an integer (0 or 1)");
		return std::nullopt;
	}
	const std::int64_t value = intVal->get();
	if (value < 0 || value > 1) {
		addDiagnostic(diagnostics, section, "preamble_blank_lines", nodeLine(node), "expected 0 or 1");
		return std::nullopt;
	}
	return static_cast<std::size_t>(value);
}

bool hasNonHorizontalSpace(std::string_view text) {
	return std::ranges::any_of(text, [](char ch) { return ch != ' ' && ch != '\t'; });
}

struct CommentStylePadFlags {
	bool hasPadTop = false;
	std::optional<std::size_t> padTopLine;
	bool hasPadBottom = false;
	std::optional<std::size_t> padBottomLine;
};

void parseCommentStyleField(std::string_view field, const toml::node& fieldNode, const std::string& section,
    CommentStyleDefinition& def, CommentStylePadFlags& padFlags, std::vector<Diagnostic>& diagnostics) {
	if (field == "open" || field == "line" || field == "close") {
		const auto* strVal = fieldNode.as_string();
		if (strVal == nullptr) {
			addDiagnostic(diagnostics, section, std::string{field}, nodeLine(fieldNode), "expected a string");
			return;
		}
		if (field == "open") {
			def.open = strVal->get();
		} else if (field == "line") {
			def.line = strVal->get();
		} else {
			def.close = strVal->get();
		}
		return;
	}
	if (field == "pad_top" || field == "pad_bottom") {
		const auto* boolVal = fieldNode.as_boolean();
		if (boolVal == nullptr) {
			addDiagnostic(diagnostics, section, std::string{field}, nodeLine(fieldNode), "expected a boolean");
			return;
		}
		if (field == "pad_top") {
			def.padTop = boolVal->get();
			padFlags.hasPadTop = true;
			padFlags.padTopLine = nodeLine(fieldNode);
		} else {
			def.padBottom = boolVal->get();
			padFlags.hasPadBottom = true;
			padFlags.padBottomLine = nodeLine(fieldNode);
		}
		return;
	}
	addDiagnostic(diagnostics, section, std::string{field}, nodeLine(fieldNode), "unknown key in [" + section + "]");
}

std::optional<CommentStyleDefinition> parseSingleCommentStyle(const std::string& name, const toml::table& styleTable,
    std::optional<std::size_t> tableLine, std::vector<Diagnostic>& diagnostics) {
	const std::string section = "comment_styles." + name;
	CommentStyleDefinition def;
	def.name = name;
	CommentStylePadFlags padFlags;

	for (const auto& [fieldObj, fieldNode] : styleTable) {
		parseCommentStyleField(fieldObj.str(), fieldNode, section, def, padFlags, diagnostics);
	}

	const bool hasLine = !def.line.empty();
	const bool hasBlock = !def.open.empty() && !def.close.empty();
	const bool hasAnyDelimiter = !def.open.empty() || !def.close.empty();
	if (!hasLine && !hasBlock) {
		addDiagnostic(diagnostics, section, "", tableLine,
		    "comment style must define a non-empty 'line' prefix or both 'open' and 'close' delimiters");
		return std::nullopt;
	}
	if (def.open.empty() != def.close.empty()) {
		addDiagnostic(diagnostics, section, "", tableLine,
		    "'open' and 'close' delimiters must either both be set or both be omitted");
		return std::nullopt;
	}
	if (!hasAnyDelimiter && !hasNonHorizontalSpace(def.line)) {
		addDiagnostic(diagnostics, section, "line", tableLine,
		    "'line' prefix must contain at least one non-whitespace character for a line comment style");
		return std::nullopt;
	}
	if (hasAnyDelimiter && (padFlags.hasPadTop || padFlags.hasPadBottom)) {
		if (padFlags.hasPadTop) {
			addDiagnostic(diagnostics, section, "pad_top", padFlags.padTopLine,
			    "only valid for line comment styles (cannot be combined with 'open'/'close')");
		}
		if (padFlags.hasPadBottom) {
			addDiagnostic(diagnostics, section, "pad_bottom", padFlags.padBottomLine,
			    "only valid for line comment styles (cannot be combined with 'open'/'close')");
		}
		return std::nullopt;
	}

	return def;
}

void parseCommentStylesSection(const toml::table& table,
    std::map<std::string, CommentStyleDefinition, std::less<>>& commentStyles, std::vector<Diagnostic>& diagnostics) {
	for (const auto& [nameObj, node] : table) {
		const std::string name{nameObj.str()};
		const auto* styleTable = node.as_table();
		if (styleTable == nullptr) {
			addDiagnostic(diagnostics, "comment_styles", name, nodeLine(node), "expected a table");
			continue;
		}
		if (auto def = parseSingleCommentStyle(name, *styleTable, nodeLine(node), diagnostics); def.has_value()) {
			commentStyles.insert_or_assign(name, std::move(*def));
		}
	}
}

void parseReplacesArray(const toml::node& node, const std::string& section, std::vector<RegexPattern>& outReplaces,
    std::vector<Diagnostic>& diagnostics) {
	const auto* array = node.as_array();
	if (array == nullptr) {
		addDiagnostic(diagnostics, section, "replaces", nodeLine(node), "expected an array of regex strings");
		return;
	}

	outReplaces.reserve(array->size());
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
		outReplaces.push_back(std::move(compiled).value());
	}
}

struct LicenseParseFlags {
	bool hasName = false;
	bool hasIncludes = false;
	bool hasText = false;
	bool hasFile = false;
	std::optional<std::size_t> fileLine;
	std::string fileRelPath;
};

void parseLicenseNameField(const toml::node& node, const std::string& section,
    std::set<std::string, std::less<>>& seenNames, LicenseRule& rule, std::vector<Diagnostic>& diagnostics) {
	const auto* strVal = node.as_string();
	if (strVal == nullptr) {
		addDiagnostic(diagnostics, section, "name", nodeLine(node), "expected a string");
		return;
	}
	if (strVal->get().empty()) {
		addDiagnostic(diagnostics, section, "name", nodeLine(node), "license name cannot be empty");
		return;
	}
	rule.name = strVal->get();
	if (!seenNames.insert(rule.name).second) {
		addDiagnostic(diagnostics, section, "name", nodeLine(node), "duplicate license name '" + rule.name + "'");
	}
}

void parseLicenseField(std::string_view key, const toml::node& node, const std::string& section,
    std::set<std::string, std::less<>>& seenNames, LicenseRule& rule, LicenseParseFlags& flags,
    std::vector<Diagnostic>& diagnostics) {
	if (key == "name") {
		flags.hasName = true;
		parseLicenseNameField(node, section, seenNames, rule, diagnostics);
		return;
	}
	if (key == "includes") {
		flags.hasIncludes = true;
		rule.includes = parsePathMatcherArray(node, section, "includes", diagnostics);
		if (const auto* arr = node.as_array(); arr != nullptr && arr->empty()) {
			addDiagnostic(diagnostics, section, "includes", nodeLine(node), "'includes' must not be empty");
		}
		return;
	}
	if (key == "excludes") {
		rule.excludes = parsePathMatcherArray(node, section, "excludes", diagnostics);
		return;
	}
	if (key == "text") {
		flags.hasText = true;
		const auto* strVal = node.as_string();
		if (strVal == nullptr) {
			addDiagnostic(diagnostics, section, "text", nodeLine(node), "expected a string");
		} else {
			rule.text = normalizeLineEndings(strVal->get());
		}
		return;
	}
	if (key == "file") {
		flags.hasFile = true;
		flags.fileLine = nodeLine(node);
		const auto* strVal = node.as_string();
		if (strVal == nullptr) {
			addDiagnostic(diagnostics, section, "file", flags.fileLine, "expected a string path");
		} else if (strVal->get().empty()) {
			addDiagnostic(diagnostics, section, "file", flags.fileLine, "'file' path cannot be empty");
		} else {
			flags.fileRelPath = strVal->get();
		}
		return;
	}
	if (key == "replaces") {
		parseReplacesArray(node, section, rule.replaces, diagnostics);
		return;
	}
	if (key == "props") {
		const auto* propsTable = node.as_table();
		if (propsTable == nullptr) {
			addDiagnostic(diagnostics, section, "props", nodeLine(node), "expected a table");
		} else {
			parsePropsTable(*propsTable, section + ".props", rule.props, diagnostics);
		}
		return;
	}
	addDiagnostic(diagnostics, section, std::string{key}, nodeLine(node), "unknown key in [[license]]");
}

bool resolveLicenseFileTemplate(const std::string& section, const LicenseParseFlags& flags,
    const std::optional<std::filesystem::path>& baseDir, LicenseRule& rule, std::vector<Diagnostic>& diagnostics) {
	if (flags.fileRelPath.empty()) {
		return false;
	}
	if (!baseDir.has_value()) {
		addDiagnostic(diagnostics, section, "file", flags.fileLine,
		    "cannot resolve relative 'file' path without a base directory");
		return false;
	}

	std::filesystem::path resolved{flags.fileRelPath};
	if (resolved.is_relative()) {
		resolved = *baseDir / resolved;
	}
	auto content = readTextFile(resolved);
	if (!content) {
		addDiagnostic(diagnostics, section, "file", flags.fileLine, content.error());
		return false;
	}
	rule.sourceFile = resolved;
	rule.text = normalizeLineEndings(std::move(content).value());
	return true;
}

void parseLicenseEntry(const toml::table& table, std::size_t index, const std::optional<std::filesystem::path>& baseDir,
    std::set<std::string, std::less<>>& seenNames, std::vector<LicenseRule>& licenses,
    std::vector<Diagnostic>& diagnostics) {
	const std::string section = "license[" + std::to_string(index) + "]";
	LicenseRule rule;
	LicenseParseFlags flags;

	for (const auto& [keyObj, node] : table) {
		parseLicenseField(keyObj.str(), node, section, seenNames, rule, flags, diagnostics);
	}

	if (!flags.hasName) {
		addDiagnostic(diagnostics, section, "name", nodeLine(table), "missing required field 'name'");
	}
	if (!flags.hasIncludes) {
		addDiagnostic(diagnostics, section, "includes", nodeLine(table), "missing required field 'includes'");
	}

	bool templateLoaded = false;
	if (flags.hasText && flags.hasFile) {
		addDiagnostic(
		    diagnostics, section, "file", flags.fileLine, "'text' and 'file' are mutually exclusive; specify only one");
	} else if (!flags.hasText && !flags.hasFile) {
		addDiagnostic(diagnostics, section, "text", nodeLine(table), "must specify either 'text' or 'file'");
	} else if (flags.hasText) {
		templateLoaded = true;
	} else {
		templateLoaded = resolveLicenseFileTemplate(section, flags, baseDir, rule, diagnostics);
	}

	if (templateLoaded) {
		if (auto parsedTemplate = templating::Template::parse(rule.text); !parsedTemplate) {
			addDiagnostic(diagnostics, section, flags.hasFile ? "file" : "text",
			    flags.hasFile ? flags.fileLine : nodeLine(table),
			    "invalid template syntax: " + parsedTemplate.error().format());
		}
	}

	licenses.push_back(std::move(rule));
}

void parseStyleExtensions(const toml::node& node, const std::string& section, std::vector<std::string>& outExtensions,
    std::vector<Diagnostic>& diagnostics) {
	auto exts = parseStringArray(node, section, "extensions", diagnostics);
	if (!exts.has_value()) {
		return;
	}
	for (std::size_t i = 0; i < exts->size(); ++i) {
		std::string ext = (*exts)[i];
		if (!ext.empty() && ext.front() == '.') {
			ext.erase(ext.begin());
		}
		if (ext.empty()) {
			addDiagnostic(diagnostics, section, "extensions[" + std::to_string(i) + "]", nodeLine(node),
			    "extension cannot be empty");
			continue;
		}
		outExtensions.push_back(std::move(ext));
	}
}

void parseStyleFilenames(const toml::node& node, const std::string& section, std::vector<std::string>& outFilenames,
    std::vector<Diagnostic>& diagnostics) {
	auto names = parseStringArray(node, section, "filenames", diagnostics);
	if (!names.has_value()) {
		return;
	}
	for (std::size_t i = 0; i < names->size(); ++i) {
		const std::string& name = (*names)[i];
		const std::string elemKey = "filenames[" + std::to_string(i) + "]";
		if (name.empty()) {
			addDiagnostic(diagnostics, section, elemKey, nodeLine(node), "filename cannot be empty");
			continue;
		}
		if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
			addDiagnostic(
			    diagnostics, section, elemKey, nodeLine(node), "filename must be a basename without path separators");
			continue;
		}
		outFilenames.push_back(name);
	}
}

void parseStyleAccept(const toml::node& node, const std::string& section, std::vector<std::string>& outAccept,
    std::vector<Diagnostic>& diagnostics) {
	auto accepted = parseStringArray(node, section, "accept", diagnostics);
	if (!accepted.has_value()) {
		return;
	}
	for (std::size_t i = 0; i < accepted->size(); ++i) {
		if ((*accepted)[i].empty()) {
			addDiagnostic(diagnostics, section, "accept[" + std::to_string(i) + "]", nodeLine(node),
			    "accepted style name cannot be empty");
			continue;
		}
		outAccept.push_back((*accepted)[i]);
	}
}

void parseStyleEntry(
    const toml::table& table, std::size_t index, std::vector<StyleRule>& styles, std::vector<Diagnostic>& diagnostics) {
	const std::string section = "style[" + std::to_string(index) + "]";
	StyleRule rule;
	bool hasStyle = false;

	for (const auto& [keyObj, node] : table) {
		const std::string_view key = keyObj.str();
		if (key == "extensions") {
			parseStyleExtensions(node, section, rule.extensions, diagnostics);
		} else if (key == "filenames") {
			parseStyleFilenames(node, section, rule.filenames, diagnostics);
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
			parseStyleAccept(node, section, rule.accept, diagnostics);
		} else if (key == "preamble_blank_lines") {
			rule.preambleBlankLines = parsePreambleBlankLines(node, section, diagnostics);
		} else {
			addDiagnostic(diagnostics, section, std::string{key}, nodeLine(node), "unknown key in [[style]]");
		}
	}

	if (!hasStyle) {
		addDiagnostic(diagnostics, section, "style", nodeLine(table), "missing required field 'style'");
	}
	if (rule.extensions.empty() && rule.filenames.empty()) {
		addDiagnostic(diagnostics, section, "", nodeLine(table),
		    "[[style]] must specify at least one entry in 'extensions' or 'filenames'");
	}

	styles.push_back(std::move(rule));
}

void parseLicenseArray(const toml::node& node, const std::optional<std::filesystem::path>& baseDir,
    std::vector<LicenseRule>& licenses, std::vector<Diagnostic>& diagnostics) {
	const auto* licenseArray = node.as_array();
	if (licenseArray == nullptr || !licenseArray->is_array_of_tables()) {
		addDiagnostic(diagnostics, "root", "license", nodeLine(node), "expected an array of [[license]] tables");
		return;
	}

	std::set<std::string, std::less<>> seenNames;
	licenses.reserve(licenseArray->size());
	for (std::size_t i = 0; i < licenseArray->size(); ++i) {
		const auto* entryTable = (*licenseArray)[i].as_table();
		if (entryTable == nullptr) {
			addDiagnostic(diagnostics, "license[" + std::to_string(i) + "]", "", nodeLine((*licenseArray)[i]),
			    "expected a table");
			continue;
		}
		parseLicenseEntry(*entryTable, i, baseDir, seenNames, licenses, diagnostics);
	}
}

void parseStyleArray(const toml::node& node, std::vector<StyleRule>& styles, std::vector<Diagnostic>& diagnostics) {
	const auto* styleArray = node.as_array();
	if (styleArray == nullptr || !styleArray->is_array_of_tables()) {
		addDiagnostic(diagnostics, "root", "style", nodeLine(node), "expected an array of [[style]] tables");
		return;
	}

	styles.reserve(styleArray->size());
	for (std::size_t i = 0; i < styleArray->size(); ++i) {
		const auto* entryTable = (*styleArray)[i].as_table();
		if (entryTable == nullptr) {
			addDiagnostic(
			    diagnostics, "style[" + std::to_string(i) + "]", "", nodeLine((*styleArray)[i]), "expected a table");
			continue;
		}
		parseStyleEntry(*entryTable, i, styles, diagnostics);
	}
}

void parseTopLevelEntry(std::string_view key, const toml::node& node,
    const std::optional<std::filesystem::path>& baseDir, Config& config, bool& hasLicenseArray,
    std::vector<Diagnostic>& diagnostics) {
	if (key == "min_version") {
		return;
	}
	if (key == "preamble_blank_lines") {
		if (const auto parsed = parsePreambleBlankLines(node, "root", diagnostics); parsed.has_value()) {
			config.preambleBlankLines = *parsed;
		}
		return;
	}
	if (key == "excludes") {
		config.excludes = parsePathMatcherArray(node, "root", "excludes", diagnostics);
		return;
	}
	if (key == "git") {
		const auto* gitTable = node.as_table();
		if (gitTable == nullptr) {
			addDiagnostic(diagnostics, "root", "git", nodeLine(node), "expected a table");
		} else {
			parseGitSection(*gitTable, config.git, diagnostics);
		}
		return;
	}
	if (key == "props") {
		const auto* propsTable = node.as_table();
		if (propsTable == nullptr) {
			addDiagnostic(diagnostics, "root", "props", nodeLine(node), "expected a table");
		} else {
			parsePropsTable(*propsTable, "props", config.props, diagnostics);
		}
		return;
	}
	if (key == "comment_styles") {
		const auto* stylesTable = node.as_table();
		if (stylesTable == nullptr) {
			addDiagnostic(diagnostics, "root", "comment_styles", nodeLine(node), "expected a table");
		} else {
			parseCommentStylesSection(*stylesTable, config.commentStyles, diagnostics);
		}
		return;
	}
	if (key == "license") {
		hasLicenseArray = true;
		parseLicenseArray(node, baseDir, config.licenses, diagnostics);
		return;
	}
	if (key == "style") {
		parseStyleArray(node, config.styles, diagnostics);
		return;
	}
	addDiagnostic(diagnostics, "root", std::string{key}, nodeLine(node), "unknown top-level key");
}

void validateStyleReferences(const Config& config, std::vector<Diagnostic>& diagnostics) {
	const auto isKnownStyle = [&](std::string_view styleName) {
		return style::isBuiltinCommentStyle(styleName) || config.commentStyles.contains(styleName);
	};

	for (std::size_t i = 0; i < config.styles.size(); ++i) {
		const StyleRule& styleRule = config.styles[i];
		const std::string section = "style[" + std::to_string(i) + "]";

		if (!styleRule.style.empty() && !isKnownStyle(styleRule.style)) {
			addDiagnostic(
			    diagnostics, section, "style", std::nullopt, "unknown comment style '" + styleRule.style + "'");
		}
		for (std::size_t j = 0; j < styleRule.accept.size(); ++j) {
			if (!isKnownStyle(styleRule.accept[j])) {
				addDiagnostic(diagnostics, section, "accept[" + std::to_string(j) + "]", std::nullopt,
				    "unknown comment style '" + styleRule.accept[j] + "'");
			}
		}
	}
}

} // namespace

util::Result<Config, std::vector<Diagnostic>> loadConfigFromString(std::string_view tomlContent,
    const std::optional<std::filesystem::path>& baseDir, std::string_view runningVersion) {
	toml::table root;
	try {
		root = toml::parse(tomlContent);
	} catch (const toml::parse_error& err) {
		std::optional<std::size_t> line;
		if (err.source().begin.line > 0) {
			line = static_cast<std::size_t>(err.source().begin.line);
		}
		return util::Result<Config, std::vector<Diagnostic>>::err(std::vector<Diagnostic>{
		    Diagnostic{.section = "root", .key = "", .line = line, .message = std::string{err.description()}}});
	}

	Config config;
	if (baseDir.has_value()) {
		config.baseDir = *baseDir;
	}

	std::vector<Diagnostic> diagnostics;
	if (evaluateMinVersion(root, runningVersion, config, diagnostics) ==
	    MinVersionStatus::ShortCircuitUpgradeRequired) {
		return util::Result<Config, std::vector<Diagnostic>>::err(std::move(diagnostics));
	}

	bool hasLicenseArray = false;

	for (const auto& [keyObj, node] : root) {
		parseTopLevelEntry(keyObj.str(), node, baseDir, config, hasLicenseArray, diagnostics);
	}

	if (!hasLicenseArray || config.licenses.empty()) {
		const bool alreadyReportedLicenseError = std::ranges::any_of(
		    diagnostics, [](const Diagnostic& diag) { return diag.section == "root" && diag.key == "license"; });
		if (!alreadyReportedLicenseError) {
			addDiagnostic(diagnostics, "root", "license", std::nullopt,
			    "configuration must define at least one [[license]] block");
		}
	}

	validateStyleReferences(config, diagnostics);

	if (!diagnostics.empty()) {
		return util::Result<Config, std::vector<Diagnostic>>::err(std::move(diagnostics));
	}

	return util::Result<Config, std::vector<Diagnostic>>::ok(std::move(config));
}

util::Result<Config, std::vector<Diagnostic>> loadConfigFromFile(
    const std::filesystem::path& filePath, std::string_view runningVersion) {
	auto content = readTextFile(filePath);
	if (!content) {
		return util::Result<Config, std::vector<Diagnostic>>::err(std::vector<Diagnostic>{
		    Diagnostic{.section = "root", .key = "", .line = std::nullopt, .message = content.error()}});
	}

	const std::filesystem::path baseDir = filePath.parent_path();
	auto loaded = loadConfigFromString(content.value(), baseDir, runningVersion);
	if (!loaded) {
		return loaded;
	}

	loaded.value().configPath = filePath;
	loaded.value().baseDir = baseDir;
	return loaded;
}

} // namespace rightstamp::config
