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

#pragma once

#include "config/pathMatcher.hpp"
#include "style/styleRegistry.hpp"
#include "util/propertyValue.hpp"
#include "util/regexPattern.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace rightstamp::config {

using util::PropertyMap;
using util::PropertyValue;
using util::RegexPattern;

struct Diagnostic {
	std::string section;
	std::string key;
	std::optional<std::size_t> line;
	std::string message;

	[[nodiscard]] std::string format() const;
};

struct GitConfig {
	bool followRenames = true;
	bool respectGitignore = true;
};

struct CommentStyleDefinition {
	std::string name;
	std::string open;
	std::string line;
	std::string close;
	bool padTop = false;
	bool padBottom = false;
};

struct StyleRule {
	std::vector<std::string> extensions;
	std::vector<std::string> filenames;
	std::string style;
	std::vector<std::string> accept;
	std::optional<std::size_t> preambleBlankLines = std::nullopt;
	std::optional<std::size_t> headerBlankLines = std::nullopt;
};

struct LicenseRule {
	std::string name;
	std::vector<PathMatcher> includes;
	std::vector<PathMatcher> excludes;
	std::string text;
	std::optional<std::filesystem::path> sourceFile;
	std::vector<RegexPattern> replaces;
	PropertyMap props;
};

struct Config {
	std::optional<std::filesystem::path> configPath;
	std::filesystem::path baseDir;
	std::optional<std::string> minVersion;
	std::size_t preambleBlankLines = 1;
	std::size_t headerBlankLines = 1;
	GitConfig git;
	PropertyMap props;
	std::vector<PathMatcher> excludes;
	std::vector<LicenseRule> licenses;
	std::vector<StyleRule> styles;
	std::map<std::string, CommentStyleDefinition, std::less<>> commentStyles;
};

/// Builds a StyleRegistry populated with built-in defaults plus all custom styles
/// and [[style]] rules from the loaded configuration.
[[nodiscard]] style::StyleRegistry buildStyleRegistry(const Config& config);

} // namespace rightstamp::config
