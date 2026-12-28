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

#include "document/documentProcessor.hpp"

#include "document/preamble.hpp"
#include "style/commentStyle.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <re2/re2.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rightstamp::document {

namespace {

constexpr std::string_view utf8Bom = "\xEF\xBB\xBF";
constexpr std::size_t binaryScanLimit = 8192;
constexpr std::size_t gitLfsPointerMaxBytes = 1024;
constexpr std::string_view gitLfsVersionLine = "version https://git-lfs.github.com/spec/v1";
constexpr std::string_view gitLfsOidPrefix = "oid sha256:";
constexpr std::string_view gitLfsSizePrefix = "size ";
constexpr std::size_t sha256HexLength = 64;

bool isBinaryContent(std::string_view content) {
	const std::size_t scanLen = std::min(content.size(), binaryScanLimit);
	return content.substr(0, scanLen).find('\0') != std::string_view::npos;
}

bool isValidSha256Hex(std::string_view value) {
	if (value.size() != sha256HexLength) {
		return false;
	}
	return std::ranges::all_of(value, [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)) != 0; });
}

bool isDecimalDigits(std::string_view value) {
	if (value.empty()) {
		return false;
	}
	return std::ranges::all_of(value, [](char ch) { return ch >= '0' && ch <= '9'; });
}

bool isGitLfsPointer(std::string_view content) {
	if (content.empty() || content.size() > gitLfsPointerMaxBytes) {
		return false;
	}

	const std::size_t firstLf = content.find('\n');
	if (firstLf == std::string_view::npos) {
		return false;
	}
	std::string_view firstLine = content.substr(0, firstLf);
	if (!firstLine.empty() && firstLine.back() == '\r') {
		firstLine.remove_suffix(1);
	}
	if (firstLine != gitLfsVersionLine) {
		return false;
	}

	bool hasOid = false;
	bool hasSize = false;
	std::size_t pos = firstLf + 1;
	while (pos < content.size()) {
		const std::size_t lfPos = content.find('\n', pos);
		const std::size_t lineEnd = (lfPos == std::string_view::npos) ? content.size() : lfPos;
		std::string_view line = content.substr(pos, lineEnd - pos);
		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		if (line.starts_with(gitLfsOidPrefix) && isValidSha256Hex(line.substr(gitLfsOidPrefix.size()))) {
			hasOid = true;
		} else if (line.starts_with(gitLfsSizePrefix) && isDecimalDigits(line.substr(gitLfsSizePrefix.size()))) {
			hasSize = true;
		}
		if (lfPos == std::string_view::npos) {
			break;
		}
		pos = lfPos + 1;
	}

	return hasOid && hasSize;
}

bool isWhitespaceOnly(std::string_view content) {
	return std::ranges::all_of(content,
	    [](char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\f' || ch == '\v'; });
}

std::string_view detectLineEnding(std::string_view content) {
	const std::size_t lfPos = content.find('\n');
	if (lfPos != std::string_view::npos && lfPos > 0 && content[lfPos - 1] == '\r') {
		return "\r\n";
	}
	return "\n";
}

std::size_t skipOneLineEnding(std::string_view text, std::size_t pos) {
	while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) {
		++pos;
	}
	if (pos < text.size() && text[pos] == '\r') {
		++pos;
	}
	if (pos < text.size() && text[pos] == '\n') {
		++pos;
	}
	return pos;
}

std::size_t skipLeadingBlankLines(std::string_view text, std::size_t pos) {
	while (pos < text.size()) {
		const std::size_t lfPos = text.find('\n', pos);
		const std::size_t lineEnd = (lfPos == std::string_view::npos) ? text.size() : lfPos;
		std::size_t contentEnd = lineEnd;
		if (contentEnd > pos && text[contentEnd - 1] == '\r') {
			--contentEnd;
		}

		bool blank = true;
		for (std::size_t i = pos; i < contentEnd; ++i) {
			if (text[i] != ' ' && text[i] != '\t') {
				blank = false;
				break;
			}
		}
		if (!blank) {
			break;
		}
		if (lfPos == std::string_view::npos) {
			return text.size();
		}
		pos = lfPos + 1;
	}
	return pos;
}

std::string normalizeForYearComparison(std::string_view text) {
	// Split lines, trim horizontal whitespace per line, drop leading/trailing blank lines.
	std::vector<std::string> lines;
	std::size_t start = 0;
	while (start <= text.size()) {
		const std::size_t lfPos = text.find('\n', start);
		const std::size_t end = (lfPos == std::string_view::npos) ? text.size() : lfPos;
		std::string_view line = text.substr(start, end - start);
		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
			line.remove_prefix(1);
		}
		while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
			line.remove_suffix(1);
		}
		lines.emplace_back(line);
		if (lfPos == std::string_view::npos) {
			break;
		}
		start = lfPos + 1;
	}

	while (!lines.empty() && lines.front().empty()) {
		lines.erase(lines.begin());
	}
	while (!lines.empty() && lines.back().empty()) {
		lines.pop_back();
	}

	std::string joined;
	for (std::size_t i = 0; i < lines.size(); ++i) {
		if (i > 0) {
			joined.push_back('\n');
		}
		joined.append(lines[i]);
	}

	// Normalise 4-digit year values and hyphen/en-dash/em-dash/comma year ranges.
	static const re2::RE2 yearRangeRegex{R"(\b(?:19|20)\d{2}(?:\s*(?:-|\x{2013}|\x{2014}|,)\s*(?:19|20)\d{2})*\b)"};
	re2::RE2::GlobalReplace(&joined, yearRangeRegex, "<YEAR>");
	return joined;
}

bool matchesAnyReplace(const style::ExtractedComment& extracted, std::span<const util::RegexPattern> replaces) {
	return std::ranges::any_of(replaces, [&extracted](const util::RegexPattern& pattern) {
		return pattern.matches(extracted.rawText) || pattern.matches(extracted.strippedText);
	});
}

bool looksLikeForeignLicense(std::string_view strippedText) {
	static const re2::RE2 foreignRegex{
	    R"((?i)(?:copyright|\(c\)|\x{00A9}|spdx-license-identifier|licensed under|all rights reserved|permission is hereby granted|redistribution and use|apache license|mit license|gnu general public license|bsd \d-clause))"};
	return re2::RE2::PartialMatch(strippedText, foreignRegex);
}

std::string assembleDocument(bool hasBom, std::string_view preambleText, std::string_view formattedHeader,
    std::string_view bodyText, std::string_view lineEnding, std::size_t preambleBlankLines,
    std::size_t headerBlankLines) {
	std::string out;
	out.reserve((hasBom ? utf8Bom.size() : 0) + preambleText.size() + formattedHeader.size() + bodyText.size() +
	    (lineEnding.size() * (2 + preambleBlankLines + headerBlankLines)));

	if (hasBom) {
		out.append(utf8Bom);
	}
	if (!preambleText.empty()) {
		out.append(preambleText);
		out.append(lineEnding);
		for (std::size_t i = 0; i < preambleBlankLines; ++i) {
			out.append(lineEnding);
		}
	}

	out.append(formattedHeader);
	out.append(lineEnding);

	if (!bodyText.empty()) {
		for (std::size_t i = 0; i < headerBlankLines; ++i) {
			out.append(lineEnding);
		}
		out.append(bodyText);
	}

	return out;
}

} // namespace

std::optional<std::string> extractOriginalComment(
    std::string_view content, std::span<const style::CommentStyle> acceptedStyles, PreambleOptions preambleOptions) {
	if (isBinaryContent(content) || isGitLfsPointer(content) || acceptedStyles.empty()) {
		return std::nullopt;
	}

	const bool hasBom = content.starts_with(utf8Bom);
	const std::size_t bomOffset = hasBom ? utf8Bom.size() : 0;
	if (isWhitespaceOnly(content.substr(bomOffset))) {
		return std::nullopt;
	}

	const PreambleSpan preamble = scanPreamble(content, bomOffset, preambleOptions);
	const std::size_t afterPreamble =
	    preamble.hasPreamble() ? skipOneLineEnding(content, preamble.endOffset) : bomOffset;
	const std::size_t firstContentOffset = skipLeadingBlankLines(content, afterPreamble);

	auto extracted = style::extractLeadingComment(content, firstContentOffset, acceptedStyles);
	if (!extracted.has_value()) {
		return std::nullopt;
	}
	return std::move(extracted->strippedText);
}

DocumentResult processDocument(const ProcessRequest& request) {
	const std::string_view content = request.content;

	if (isBinaryContent(content)) {
		return DocumentResult{.status = DocumentStatus::SkippedBinary, .content = {}};
	}

	if (isGitLfsPointer(content)) {
		return DocumentResult{.status = DocumentStatus::SkippedLfsPointer, .content = {}};
	}

	if (!request.resolvedStyle.has_value()) {
		return DocumentResult{.status = DocumentStatus::SkippedUnsupported, .content = {}};
	}

	const bool hasBom = content.starts_with(utf8Bom);
	const std::size_t bomOffset = hasBom ? utf8Bom.size() : 0;

	if (isWhitespaceOnly(content.substr(bomOffset))) {
		return DocumentResult{.status = DocumentStatus::SkippedEmpty, .content = {}};
	}

	const std::string_view lineEnding = detectLineEnding(content.substr(bomOffset));
	const PreambleSpan preamble = scanPreamble(content, bomOffset, request.preambleOptions);
	const std::string_view preambleText = preamble.hasPreamble()
	    ? content.substr(preamble.startOffset, preamble.endOffset - preamble.startOffset)
	    : std::string_view{};

	const std::size_t afterPreamble =
	    preamble.hasPreamble() ? skipOneLineEnding(content, preamble.endOffset) : bomOffset;
	const std::size_t firstContentOffset = skipLeadingBlankLines(content, afterPreamble);

	const style::ResolvedStyle& resolvedStyle = *request.resolvedStyle;
	const std::string formattedHeader = resolvedStyle.primary.format(request.renderedHeader, lineEnding);

	const auto extracted = style::extractLeadingComment(content, firstContentOffset, resolvedStyle.accept);
	if (extracted.has_value()) {
		const std::size_t afterComment = skipOneLineEnding(content, extracted->endOffset);
		const std::size_t bodyStart = skipLeadingBlankLines(content, afterComment);
		const std::string_view bodyAfterComment = content.substr(bodyStart);

		// 1. Exact header match in primary style
		if (extracted->styleName == resolvedStyle.primary.name && extracted->rawText == formattedHeader) {
			std::string candidate = assembleDocument(hasBom, preambleText, formattedHeader, bodyAfterComment,
			    lineEnding, resolvedStyle.preambleBlankLines, resolvedStyle.headerBlankLines);
			if (candidate == content) {
				return DocumentResult{.status = DocumentStatus::Unchanged, .content = {}};
			}
			return DocumentResult{.status = DocumentStatus::Updated, .content = std::move(candidate)};
		}

		// 2. Outdated / legacy header (matches `replaces` regex or year/style-normalised target)
		const bool isLegacyOrOutdated = matchesAnyReplace(*extracted, request.replaces) ||
		    (normalizeForYearComparison(extracted->strippedText) == normalizeForYearComparison(request.renderedHeader));
		if (isLegacyOrOutdated) {
			std::string candidate = assembleDocument(hasBom, preambleText, formattedHeader, bodyAfterComment,
			    lineEnding, resolvedStyle.preambleBlankLines, resolvedStyle.headerBlankLines);
			if (candidate == content) {
				return DocumentResult{.status = DocumentStatus::Unchanged, .content = {}};
			}
			return DocumentResult{.status = DocumentStatus::Updated, .content = std::move(candidate)};
		}

		// 3. Different, legitimate third-party licence -> leave untouched
		if (looksLikeForeignLicense(extracted->strippedText)) {
			return DocumentResult{.status = DocumentStatus::SkippedForeignLicense, .content = {}};
		}

		// 4. Ordinary non-licence comment -> insert header above it
	}

	const std::string_view bodyText = content.substr(firstContentOffset);
	std::string updated = assembleDocument(hasBom, preambleText, formattedHeader, bodyText, lineEnding,
	    resolvedStyle.preambleBlankLines, resolvedStyle.headerBlankLines);
	if (updated == content) {
		return DocumentResult{.status = DocumentStatus::Unchanged, .content = {}};
	}
	return DocumentResult{.status = DocumentStatus::Updated, .content = std::move(updated)};
}

} // namespace rightstamp::document
