#include "style/styleRegistry.hpp"

#include "config/pathMatcher.hpp"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rightstamp::style {

namespace {

std::string toLowerAscii(std::string_view input) {
	std::string out;
	out.reserve(input.size());
	for (const char ch : input) {
		out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
	}
	return out;
}

std::string_view extractBasename(std::string_view normalizedPath) {
	const std::size_t slashPos = normalizedPath.rfind('/');
	if (slashPos == std::string_view::npos) {
		return normalizedPath;
	}
	return normalizedPath.substr(slashPos + 1);
}

std::optional<std::string> extractLowerExtension(std::string_view basename) {
	const std::size_t dotPos = basename.rfind('.');
	if (dotPos == std::string_view::npos || dotPos == 0 || dotPos + 1 >= basename.size()) {
		return std::nullopt;
	}
	return toLowerAscii(basename.substr(dotPos + 1));
}

} // namespace

const std::vector<CommentStyle>& builtinCommentStyles() {
	static const std::vector<CommentStyle> styles{
		CommentStyle{"slashstar", "/*", " * ", " */"},
		CommentStyle{"javadoc", "/**", " * ", " */"},
		CommentStyle{"doubleslash", "", "// ", ""},
		CommentStyle{"hash", "", "# ", ""},
		CommentStyle{"html", "<!--", "  ", "-->"},
		CommentStyle{"sql", "", "-- ", ""},
		CommentStyle{"semicolon", "", "; ", ""},
		CommentStyle{"bat", "", "REM ", ""},
	};
	return styles;
}

bool isBuiltinCommentStyle(std::string_view name) {
	const auto& styles = builtinCommentStyles();
	return std::any_of(styles.begin(), styles.end(), [name](const CommentStyle& style) {
		return style.name == name;
	});
}

StyleRegistry StyleRegistry::fromConfig(const config::Config& config) {
	StyleRegistry registry;

	for (const CommentStyle& builtin : builtinCommentStyles()) {
		registry.definitions.insert_or_assign(builtin.name, builtin);
	}

	for (const auto& [name, custom] : config.commentStyles) {
		registry.definitions.insert_or_assign(
			name, CommentStyle{custom.name, custom.open, custom.line, custom.close});
	}

	const auto registerBuiltinExts = [&](std::initializer_list<std::string_view> exts,
										 std::string primary,
										 std::vector<std::string> accept) {
		for (const std::string_view ext : exts) {
			registry.builtinExtensions.insert_or_assign(std::string{ext}, MappingEntry{primary, accept});
		}
	};

	const auto registerBuiltinFiles = [&](std::initializer_list<std::string_view> files,
										  std::string primary,
										  std::vector<std::string> accept) {
		for (const std::string_view file : files) {
			registry.builtinFilenames.insert_or_assign(std::string{file}, MappingEntry{primary, accept});
		}
	};

	// C-family defaults: slashstar primary, accepting slashstar, javadoc, doubleslash
	registerBuiltinExts(
		{"c",     "h",     "cc",    "hh",   "cpp",  "hpp",  "cxx",   "hxx",    "ixx",  "cppm", "cs",
		 "java",  "js",    "jsx",   "mjs",  "cjs",  "ts",   "tsx",   "mts",    "cts",  "php",  "go",
		 "rs",    "swift", "kt",    "kts",  "scala", "css", "scss",  "less",   "dart", "groovy",
		 "gradle", "proto"},
		"slashstar",
		{"slashstar", "javadoc", "doubleslash"});

	// Hash-family defaults
	registerBuiltinExts(
		{"py", "pyi", "sh", "bash", "zsh", "ksh", "rb", "pl", "pm", "r", "yaml", "yml", "toml", "cmake", "mk", "ps1",
		 "psm1", "psd1", "tf", "tfvars", "dockerfile"},
		"hash",
		{"hash"});
	registerBuiltinFiles(
		{"Makefile", "GNUmakefile", "Dockerfile", "Containerfile", "CMakeLists.txt", "Jenkinsfile", "Vagrantfile",
		 "Rakefile", "Gemfile"},
		"hash",
		{"hash"});

	// Markup defaults
	registerBuiltinExts({"html", "htm", "xml", "xhtml", "xsd", "xsl", "xslt", "vue", "svelte"}, "html", {"html"});

	// SQL / Lua / Haskell defaults
	registerBuiltinExts({"sql", "lua", "hs"}, "sql", {"sql"});

	// Semicolon defaults
	registerBuiltinExts({"ini", "asm", "s", "lisp", "cl", "clj", "cljs", "el"}, "semicolon", {"semicolon"});

	// Windows batch defaults
	registerBuiltinExts({"bat", "cmd"}, "bat", {"bat"});

	// User [[style]] overrides (first matching user rule wins per filename/extension)
	for (const config::StyleRule& rule : config.styles) {
		std::vector<std::string> acceptList = rule.accept;
		if (acceptList.empty()) {
			acceptList.push_back(rule.style);
		} else if (std::find(acceptList.begin(), acceptList.end(), rule.style) == acceptList.end()) {
			acceptList.insert(acceptList.begin(), rule.style);
		}

		const MappingEntry entry{rule.style, std::move(acceptList)};
		for (const std::string& filename : rule.filenames) {
			registry.userFilenames.try_emplace(filename, entry);
		}
		for (const std::string& ext : rule.extensions) {
			registry.userExtensions.try_emplace(toLowerAscii(ext), entry);
		}
	}

	return registry;
}

std::optional<CommentStyle> StyleRegistry::findStyleDefinition(std::string_view name) const {
	const auto it = definitions.find(name);
	if (it == definitions.end()) {
		return std::nullopt;
	}
	return it->second;
}

std::optional<ResolvedStyle> StyleRegistry::buildResolvedStyle(const MappingEntry& entry) const {
	auto primary = findStyleDefinition(entry.primaryName);
	if (!primary.has_value()) {
		return std::nullopt;
	}

	ResolvedStyle resolved;
	resolved.primary = std::move(*primary);

	for (const std::string& name : entry.acceptNames) {
		if (auto def = findStyleDefinition(name); def.has_value()) {
			const bool alreadyAdded = std::any_of(
				resolved.accept.begin(), resolved.accept.end(), [&def](const CommentStyle& existing) {
					return existing.name == def->name;
				});
			if (!alreadyAdded) {
				resolved.accept.push_back(std::move(*def));
			}
		}
	}

	// Ensure primary is always present in accept.
	const bool hasPrimary = std::any_of(
		resolved.accept.begin(), resolved.accept.end(), [&resolved](const CommentStyle& existing) {
			return existing.name == resolved.primary.name;
		});
	if (!hasPrimary) {
		resolved.accept.insert(resolved.accept.begin(), resolved.primary);
	}

	return resolved;
}

std::optional<ResolvedStyle> StyleRegistry::resolveForPath(std::string_view repoRelativePath) const {
	const std::string normalized = config::normalizeRepoPath(repoRelativePath);
	if (normalized.empty()) {
		return std::nullopt;
	}

	const std::string_view basename = extractBasename(normalized);
	const auto ext = extractLowerExtension(basename);

	if (const auto it = userFilenames.find(basename); it != userFilenames.end()) {
		return buildResolvedStyle(it->second);
	}
	if (ext.has_value()) {
		if (const auto it = userExtensions.find(*ext); it != userExtensions.end()) {
			return buildResolvedStyle(it->second);
		}
	}
	if (const auto it = builtinFilenames.find(basename); it != builtinFilenames.end()) {
		return buildResolvedStyle(it->second);
	}
	if (ext.has_value()) {
		if (const auto it = builtinExtensions.find(*ext); it != builtinExtensions.end()) {
			return buildResolvedStyle(it->second);
		}
	}

	return std::nullopt;
}

} // namespace rightstamp::style
