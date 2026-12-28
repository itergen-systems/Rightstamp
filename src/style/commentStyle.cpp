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

#include "style/commentStyle.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::style {

namespace {

std::string_view trimRightHorizontal(std::string_view text) {
	while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
		text.remove_suffix(1);
	}
	return text;
}

std::string_view trimLeftHorizontal(std::string_view text) {
	while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
		text.remove_prefix(1);
	}
	return text;
}

std::string_view trimHorizontal(std::string_view text) {
	return trimRightHorizontal(trimLeftHorizontal(text));
}

bool isHorizontalBlank(std::string_view text) {
	return trimHorizontal(text).empty();
}

std::vector<std::string_view> splitLines(std::string_view text) {
	std::vector<std::string_view> lines;
	std::size_t start = 0;

	while (start <= text.size()) {
		const std::size_t lfPos = text.find('\n', start);
		if (lfPos == std::string_view::npos) {
			std::string_view tail = text.substr(start);
			if (!tail.empty() && tail.back() == '\r') {
				tail.remove_suffix(1);
			}
			lines.push_back(tail);
			break;
		}

		std::size_t lineEnd = lfPos;
		if (lineEnd > start && text[lineEnd - 1] == '\r') {
			--lineEnd;
		}
		lines.push_back(text.substr(start, lineEnd - start));
		start = lfPos + 1;
	}

	return lines;
}

std::string joinTrimmedLines(std::vector<std::string> lines) {
	while (!lines.empty() && lines.front().empty()) {
		lines.erase(lines.begin());
	}
	while (!lines.empty() && lines.back().empty()) {
		lines.pop_back();
	}

	std::string out;
	for (std::size_t i = 0; i < lines.size(); ++i) {
		if (i > 0) {
			out.push_back('\n');
		}
		out.append(lines[i]);
	}
	return out;
}

bool isDecorativeStarLine(std::string_view trimmed) {
	if (trimmed.empty()) {
		return false;
	}
	return std::ranges::all_of(trimmed, [](char ch) { return ch == '*'; });
}

bool iequalsAscii(std::string_view lhs, std::string_view rhs) {
	if (lhs.size() != rhs.size()) {
		return false;
	}
	for (std::size_t i = 0; i < lhs.size(); ++i) {
		const auto a = static_cast<unsigned char>(lhs[i]);
		const auto b = static_cast<unsigned char>(rhs[i]);
		if (std::tolower(a) != std::tolower(b)) {
			return false;
		}
	}
	return true;
}

bool isAlphaWord(std::string_view token) {
	if (token.empty()) {
		return false;
	}
	return std::ranges::all_of(token, [](char ch) { return std::isalpha(static_cast<unsigned char>(ch)) != 0; });
}

bool lineStartsWithPrefix(std::string_view lineText, std::string_view prefixToken, bool caseInsensitive) {
	if (lineText.size() < prefixToken.size()) {
		return false;
	}

	const std::string_view head = lineText.substr(0, prefixToken.size());
	const bool prefixMatches = caseInsensitive ? iequalsAscii(head, prefixToken) : (head == prefixToken);
	if (!prefixMatches) {
		return false;
	}

	// For word-like prefixes (e.g. "REM"), require whitespace or end-of-line after the word.
	if (isAlphaWord(prefixToken) && lineText.size() > prefixToken.size()) {
		const char next = lineText[prefixToken.size()];
		if (next != ' ' && next != '\t') {
			return false;
		}
	}

	return true;
}

std::optional<ExtractedComment> tryExtractBlockComment(
    std::string_view text, std::size_t startOffset, const CommentStyle& style) {
	const std::string_view remaining = text.substr(startOffset);
	if (!remaining.starts_with(style.open)) {
		return std::nullopt;
	}

	const std::string_view closeToken = trimHorizontal(style.close);
	if (closeToken.empty()) {
		return std::nullopt;
	}

	const std::size_t searchStart = startOffset + style.open.size();
	const std::size_t closePos = text.find(closeToken, searchStart);
	if (closePos == std::string_view::npos) {
		return std::nullopt;
	}

	const std::size_t endOffset = closePos + closeToken.size();

	// Require only horizontal whitespace after the closing delimiter until EOL/EOF
	// so we never treat an inline comment like `/* @var int */ $x = 1;` as a header block.
	std::size_t checkPos = endOffset;
	while (checkPos < text.size() && (text[checkPos] == ' ' || text[checkPos] == '\t')) {
		++checkPos;
	}
	if (checkPos < text.size() && text[checkPos] != '\n' && text[checkPos] != '\r') {
		return std::nullopt;
	}

	const std::string_view inner = text.substr(searchStart, closePos - searchStart);
	const auto rawLines = splitLines(inner);
	const std::string_view linePrefixToken = trimHorizontal(style.line);

	std::vector<std::string> strippedLines;
	strippedLines.reserve(rawLines.size());

	for (std::size_t i = 0; i < rawLines.size(); ++i) {
		std::string_view lineView = trimHorizontal(rawLines[i]);

		// Handle decorative leading stars on the opening line (e.g. `/******` or `/***`)
		if (i == 0 && linePrefixToken == "*" && isDecorativeStarLine(lineView)) {
			lineView = {};
		} else if (!linePrefixToken.empty()) {
			if (linePrefixToken == "*" && isDecorativeStarLine(lineView)) {
				lineView = {};
			} else if (lineView.starts_with(linePrefixToken)) {
				lineView.remove_prefix(linePrefixToken.size());
				if (!lineView.empty() && (lineView.front() == ' ' || lineView.front() == '\t')) {
					lineView.remove_prefix(1);
				}
			}
		}

		strippedLines.emplace_back(trimRightHorizontal(lineView));
	}

	ExtractedComment extracted;
	extracted.styleName = style.name;
	extracted.startOffset = startOffset;
	extracted.endOffset = endOffset;
	extracted.rawText = std::string{text.substr(startOffset, endOffset - startOffset)};
	extracted.strippedText = joinTrimmedLines(std::move(strippedLines));
	return extracted;
}

std::optional<ExtractedComment> tryExtractLineComment(
    std::string_view text, std::size_t startOffset, const CommentStyle& style) {
	const std::string_view prefixToken = trimRightHorizontal(style.line);
	if (prefixToken.empty()) {
		return std::nullopt;
	}

	const bool caseInsensitive = isAlphaWord(prefixToken);
	std::vector<std::string> strippedLines;

	std::size_t pos = startOffset;
	std::size_t lastLineEnd = startOffset;
	bool matchedAny = false;

	while (pos < text.size()) {
		const std::size_t lfPos = text.find('\n', pos);
		const std::size_t rawLineEnd = (lfPos == std::string_view::npos) ? text.size() : lfPos;
		std::size_t lineContentEnd = rawLineEnd;
		if (lineContentEnd > pos && text[lineContentEnd - 1] == '\r') {
			--lineContentEnd;
		}

		const std::string_view lineView = text.substr(pos, lineContentEnd - pos);
		if (!lineStartsWithPrefix(lineView, prefixToken, caseInsensitive)) {
			break;
		}

		matchedAny = true;
		lastLineEnd = lineContentEnd;

		std::string_view stripped = lineView.substr(prefixToken.size());
		if (!stripped.empty() && (stripped.front() == ' ' || stripped.front() == '\t')) {
			stripped.remove_prefix(1);
		}
		strippedLines.emplace_back(trimRightHorizontal(stripped));

		if (lfPos == std::string_view::npos) {
			break;
		}
		pos = lfPos + 1;
	}

	if (!matchedAny) {
		return std::nullopt;
	}

	ExtractedComment extracted;
	extracted.styleName = style.name;
	extracted.startOffset = startOffset;
	extracted.endOffset = lastLineEnd;
	extracted.rawText = std::string{text.substr(startOffset, lastLineEnd - startOffset)};
	extracted.strippedText = joinTrimmedLines(std::move(strippedLines));
	return extracted;
}

} // namespace

std::string CommentStyle::format(std::string_view headerText, std::string_view lineEnding) const {
	auto lines = splitLines(headerText);
	while (!lines.empty() && isHorizontalBlank(lines.back())) {
		lines.pop_back();
	}

	const std::string_view blankLinePrefix = trimRightHorizontal(line);
	std::string out;

	if (isBlock()) {
		out.append(open);
		out.append(lineEnding);
		for (const std::string_view contentLine : lines) {
			const std::string_view trimmed = trimRightHorizontal(contentLine);
			if (trimmed.empty()) {
				out.append(blankLinePrefix);
			} else {
				out.append(line);
				out.append(trimmed);
			}
			out.append(lineEnding);
		}
		out.append(close);
		return out;
	}

	bool wroteLine = false;
	const auto beginLine = [&]() {
		if (wroteLine) {
			out.append(lineEnding);
		}
		wroteLine = true;
	};

	if (padTop) {
		beginLine();
		out.append(blankLinePrefix);
	}

	for (const std::string_view contentLine : lines) {
		beginLine();
		const std::string_view trimmed = trimRightHorizontal(contentLine);
		if (trimmed.empty()) {
			out.append(blankLinePrefix);
		} else {
			out.append(line);
			out.append(trimmed);
		}
	}

	if (padBottom) {
		beginLine();
		out.append(blankLinePrefix);
	}

	return out;
}

std::optional<std::string> CommentStyle::headerTextHazard(std::string_view headerText) const {
	if (headerText.find('\0') != std::string_view::npos) {
		return "a NUL byte";
	}

	// format() splits on '\n' only. Anything else a language may read as a line break would end
	// a line comment part-way through the text.
	for (std::size_t i = 0; i < headerText.size(); ++i) {
		if (headerText[i] == '\r' && (i + 1 >= headerText.size() || headerText[i + 1] != '\n')) {
			return "a bare carriage return";
		}
	}
	if (headerText.find("\xE2\x80\xA8") != std::string_view::npos ||
	    headerText.find("\xE2\x80\xA9") != std::string_view::npos) {
		return "a Unicode line or paragraph separator";
	}

	if (!isBlock()) {
		return std::nullopt;
	}

	// The check runs on the formatted result, because a terminator can also be assembled from
	// the line prefix and the text (prefix "*" followed by a line starting with "/").
	const std::string_view closeToken = trimHorizontal(close);
	if (closeToken.empty()) {
		return std::nullopt;
	}
	const std::string formatted = format(headerText, "\n");
	const std::size_t expectedPos = formatted.size() - close.size() + close.find(closeToken);
	if (formatted.find(closeToken, open.size()) != expectedPos) {
		return "the comment terminator '" + std::string{closeToken} + "'";
	}
	return std::nullopt;
}

std::optional<ExtractedComment> extractLeadingComment(
    std::string_view text, std::size_t startOffset, std::span<const CommentStyle> acceptedStyles) {
	if (startOffset >= text.size() || acceptedStyles.empty()) {
		return std::nullopt;
	}

	std::vector<const CommentStyle*> blockStyles;
	std::vector<const CommentStyle*> lineStyles;
	blockStyles.reserve(acceptedStyles.size());
	lineStyles.reserve(acceptedStyles.size());

	for (const CommentStyle& style : acceptedStyles) {
		if (style.isBlock()) {
			blockStyles.push_back(&style);
		} else {
			lineStyles.push_back(&style);
		}
	}

	// Sort block openers longest-first (e.g. `/**` before `/*`).
	std::ranges::stable_sort(blockStyles,
	    [](const CommentStyle* lhs, const CommentStyle* rhs) { return lhs->open.size() > rhs->open.size(); });

	for (const CommentStyle* style : blockStyles) {
		if (auto found = tryExtractBlockComment(text, startOffset, *style); found.has_value()) {
			return found;
		}
	}

	// Sort line prefixes longest-first.
	std::ranges::stable_sort(lineStyles, [](const CommentStyle* lhs, const CommentStyle* rhs) {
		return trimRightHorizontal(lhs->line).size() > trimRightHorizontal(rhs->line).size();
	});

	for (const CommentStyle* style : lineStyles) {
		if (auto found = tryExtractLineComment(text, startOffset, *style); found.has_value()) {
			return found;
		}
	}

	return std::nullopt;
}

} // namespace rightstamp::style
