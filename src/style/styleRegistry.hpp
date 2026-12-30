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

#include "style/commentStyle.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::style {

struct ResolvedStyle {
	CommentStyle primary;
	std::vector<CommentStyle> accept;
	std::size_t preambleBlankLines = 1;
	std::size_t headerBlankLines = 1;
	std::vector<std::string> denyTokens = {};
};

[[nodiscard]] const std::vector<CommentStyle>& builtinCommentStyles();
[[nodiscard]] bool isBuiltinCommentStyle(std::string_view name);

class StyleRegistry {
  public:
	/// Creates a registry populated with all built-in comment styles and default language mappings.
	[[nodiscard]] static StyleRegistry withDefaults(
	    std::size_t defaultPreambleBlankLines = 1, std::size_t defaultHeaderBlankLines = 1);

	/// Registers or overrides a named comment style definition.
	void registerCustomStyle(CommentStyle style);

	/// Adds a user style mapping rule (first matching user rule wins per filename/extension).
	/// If acceptStyles is empty, defaults to {primaryStyle}. primaryStyle is always accepted.
	void addRule(std::span<const std::string> extensions, std::span<const std::string> filenames,
	    std::string primaryStyle, std::vector<std::string> acceptStyles = {},
	    std::optional<std::size_t> preambleBlankLines = std::nullopt,
	    std::optional<std::size_t> headerBlankLines = std::nullopt);

	[[nodiscard]] std::optional<CommentStyle> findStyleDefinition(std::string_view name) const;

	/// Resolves the primary and accepted comment styles for a repository-relative path.
	/// Returns std::nullopt if no user rule or built-in default matches the file.
	[[nodiscard]] std::optional<ResolvedStyle> resolveForPath(std::string_view repoRelativePath) const;

  private:
	struct MappingEntry {
		std::string primaryName;
		std::vector<std::string> acceptNames;
		std::optional<std::size_t> preambleBlankLines = std::nullopt;
		std::optional<std::size_t> headerBlankLines = std::nullopt;
	};

	[[nodiscard]] std::optional<ResolvedStyle> buildResolvedStyle(
	    const MappingEntry& entry, std::optional<std::string_view> lowerExt) const;

	std::size_t defaultPreambleBlankLines = 1;
	std::size_t defaultHeaderBlankLines = 1;
	std::map<std::string, CommentStyle, std::less<>> definitions;
	std::map<std::string, MappingEntry, std::less<>> userFilenames;
	std::map<std::string, MappingEntry, std::less<>> userExtensions;
	std::map<std::string, MappingEntry, std::less<>> builtinFilenames;
	std::map<std::string, MappingEntry, std::less<>> builtinExtensions;
};

} // namespace rightstamp::style
