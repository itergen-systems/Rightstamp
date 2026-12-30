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

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rightstamp::style {

struct CommentStyle {
	std::string name;
	std::string open;
	std::string line;
	std::string close;
	bool padTop = false;
	bool padBottom = false;

	[[nodiscard]] bool isBlock() const noexcept {
		return !open.empty() && !close.empty();
	}

	/// Formats plain header text into this comment style using the given line ending.
	/// Block styles always render multi-line. Blank content lines omit trailing spaces.
	/// Line styles emit a bare (right-trimmed) prefix line above/below when padTop/padBottom are set.
	[[nodiscard]] std::string format(std::string_view headerText, std::string_view lineEnding = "\n") const;

	/// Returns a description of the problem when headerText cannot be written safely in this
	/// style: for example, when it contains control or bidirectional control characters, when
	/// formatting it would end the comment early, or when it contains a caller-supplied
	/// disallowed token (such as language breakout sequences). Header text can carry values
	/// nobody reviewed (git author names, an existing comment, a file path), so callers must
	/// refuse to write a header this rejects.
	[[nodiscard]] std::optional<std::string> headerTextHazard(
	    std::string_view headerText, std::span<const std::string> denyTokens = {}) const;
};

struct ExtractedComment {
	std::string styleName;
	std::size_t startOffset = 0;
	std::size_t endOffset = 0;
	std::string rawText;
	std::string strippedText;
};

/// Attempts to extract a standalone leading comment block beginning at startOffset
/// using any of the accepted comment styles (longer block openers are tried first).
[[nodiscard]] std::optional<ExtractedComment> extractLeadingComment(
    std::string_view text, std::size_t startOffset, std::span<const CommentStyle> acceptedStyles);

} // namespace rightstamp::style
