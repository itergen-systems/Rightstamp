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

#include "style/styleRegistry.hpp"

#include "util/pathUtil.hpp"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <optional>
#include <span>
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
	    CommentStyle{.name = "slashstar", .open = "/*", .line = " * ", .close = " */"},
	    CommentStyle{.name = "javadoc", .open = "/**", .line = " * ", .close = " */"},
	    CommentStyle{.name = "doubleslash", .open = "", .line = "// ", .close = ""},
	    CommentStyle{.name = "hash", .open = "", .line = "# ", .close = ""},
	    CommentStyle{.name = "html", .open = "<!--", .line = "  ", .close = "-->"},
	    CommentStyle{.name = "sql", .open = "", .line = "-- ", .close = ""},
	    CommentStyle{.name = "semicolon", .open = "", .line = "; ", .close = ""},
	    CommentStyle{.name = "bat", .open = "", .line = "REM ", .close = ""},
	};
	return styles;
}

bool isBuiltinCommentStyle(std::string_view name) {
	const auto& styles = builtinCommentStyles();
	return std::ranges::any_of(styles, [name](const CommentStyle& style) { return style.name == name; });
}

StyleRegistry StyleRegistry::withDefaults(std::size_t defaultPreambleBlankLines, std::size_t defaultHeaderBlankLines) {
	StyleRegistry registry;
	registry.defaultPreambleBlankLines = defaultPreambleBlankLines;
	registry.defaultHeaderBlankLines = defaultHeaderBlankLines;

	for (const CommentStyle& builtin : builtinCommentStyles()) {
		registry.definitions.insert_or_assign(builtin.name, builtin);
	}

	const auto registerBuiltinExts = [&](std::initializer_list<std::string_view> exts, const std::string& primary,
	                                     const std::vector<std::string>& accept) {
		for (const std::string_view ext : exts) {
			registry.builtinExtensions.insert_or_assign(
			    std::string{ext}, MappingEntry{.primaryName = primary, .acceptNames = accept});
		}
	};

	const auto registerBuiltinFiles = [&](std::initializer_list<std::string_view> files, const std::string& primary,
	                                      const std::vector<std::string>& accept) {
		for (const std::string_view file : files) {
			registry.builtinFilenames.insert_or_assign(
			    std::string{file}, MappingEntry{.primaryName = primary, .acceptNames = accept});
		}
	};

	// C-family defaults: slashstar primary, accepting slashstar, javadoc, doubleslash
	registerBuiltinExts({"c", "h", "cc", "hh", "cpp", "hpp", "cxx", "hxx", "ixx", "cppm", "cs", "java", "js", "jsx",
	                        "mjs", "cjs", "ts", "tsx", "mts", "cts", "php", "go", "rs", "swift", "kt", "kts", "scala",
	                        "css", "scss", "less", "dart", "groovy", "gradle", "proto"},
	    "slashstar", {"slashstar", "javadoc", "doubleslash"});

	// Hash-family defaults
	registerBuiltinExts({"py", "pyi", "sh", "bash", "zsh", "ksh", "rb", "pl", "pm", "r", "yaml", "yml", "toml", "cmake",
	                        "mk", "ps1", "psm1", "psd1", "tf", "tfvars", "dockerfile"},
	    "hash", {"hash"});
	registerBuiltinFiles({"Makefile", "GNUmakefile", "Dockerfile", "Containerfile", "CMakeLists.txt", "Jenkinsfile",
	                         "Vagrantfile", "Rakefile", "Gemfile"},
	    "hash", {"hash"});

	// Markup defaults
	registerBuiltinExts({"html", "htm", "xml", "xhtml", "xsd", "xsl", "xslt", "vue", "svelte"}, "html", {"html"});

	// SQL / Lua / Haskell defaults
	registerBuiltinExts({"sql", "lua", "hs"}, "sql", {"sql"});

	// Semicolon defaults
	registerBuiltinExts({"ini", "asm", "s", "lisp", "cl", "clj", "cljs", "el"}, "semicolon", {"semicolon"});

	// Windows batch defaults
	registerBuiltinExts({"bat", "cmd"}, "bat", {"bat"});

	return registry;
}

void StyleRegistry::registerCustomStyle(CommentStyle style) {
	std::string name = style.name;
	definitions.insert_or_assign(std::move(name), std::move(style));
}

void StyleRegistry::addRule(std::span<const std::string> extensions, std::span<const std::string> filenames,
    std::string primaryStyle, std::vector<std::string> acceptStyles, std::optional<std::size_t> preambleBlankLines,
    std::optional<std::size_t> headerBlankLines) {
	if (acceptStyles.empty()) {
		acceptStyles.push_back(primaryStyle);
	} else if (std::ranges::find(acceptStyles, primaryStyle) == acceptStyles.end()) {
		acceptStyles.insert(acceptStyles.begin(), primaryStyle);
	}

	const MappingEntry entry{.primaryName = std::move(primaryStyle),
	    .acceptNames = std::move(acceptStyles),
	    .preambleBlankLines = preambleBlankLines,
	    .headerBlankLines = headerBlankLines};
	for (const std::string& filename : filenames) {
		userFilenames.try_emplace(filename, entry);
	}
	for (const std::string& ext : extensions) {
		userExtensions.try_emplace(toLowerAscii(ext), entry);
	}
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
	resolved.preambleBlankLines = entry.preambleBlankLines.value_or(defaultPreambleBlankLines);
	resolved.headerBlankLines = entry.headerBlankLines.value_or(defaultHeaderBlankLines);

	for (const std::string& name : entry.acceptNames) {
		if (auto def = findStyleDefinition(name); def.has_value()) {
			const bool alreadyAdded = std::ranges::any_of(
			    resolved.accept, [&def](const CommentStyle& existing) { return existing.name == def->name; });
			if (!alreadyAdded) {
				resolved.accept.push_back(std::move(*def));
			}
		}
	}

	// Ensure primary is always present in accept.
	const bool hasPrimary = std::ranges::any_of(
	    resolved.accept, [&resolved](const CommentStyle& existing) { return existing.name == resolved.primary.name; });
	if (!hasPrimary) {
		resolved.accept.insert(resolved.accept.begin(), resolved.primary);
	}

	return resolved;
}

std::optional<ResolvedStyle> StyleRegistry::resolveForPath(std::string_view repoRelativePath) const {
	const std::string normalized = util::normalizeRepoPath(repoRelativePath);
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
