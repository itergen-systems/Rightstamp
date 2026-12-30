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

#include "document/preamble.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <optional>
#include <re2/re2.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rightstamp::document {

namespace {

bool istartsWithAscii(std::string_view text, std::string_view prefix) noexcept {
	if (text.size() < prefix.size()) {
		return false;
	}
	for (std::size_t i = 0; i < prefix.size(); ++i) {
		const auto a = static_cast<unsigned char>(text[i]);
		const auto b = static_cast<unsigned char>(prefix[i]);
		if (std::tolower(a) != std::tolower(b)) {
			return false;
		}
	}
	return true;
}

bool iequalsAscii(std::string_view lhs, std::string_view rhs) noexcept {
	return lhs.size() == rhs.size() && istartsWithAscii(lhs, rhs);
}

bool isHorizontalSpace(char ch) {
	return ch == ' ' || ch == '\t';
}

bool isBlankLine(std::string_view line) {
	return std::ranges::all_of(line, isHorizontalSpace);
}

struct LineSlice {
	std::string_view content;
	std::size_t contentEnd = 0;
	std::size_t nextLineStart = 0;
};

LineSlice readLineAt(std::string_view text, std::size_t pos) {
	const std::size_t lfPos = text.find('\n', pos);
	if (lfPos == std::string_view::npos) {
		std::size_t end = text.size();
		if (end > pos && text[end - 1] == '\r') {
			--end;
		}
		return LineSlice{.content = text.substr(pos, end - pos), .contentEnd = end, .nextLineStart = text.size()};
	}

	std::size_t end = lfPos;
	if (end > pos && text[end - 1] == '\r') {
		--end;
	}
	return LineSlice{.content = text.substr(pos, end - pos), .contentEnd = end, .nextLineStart = lfPos + 1};
}

bool onlyHorizontalSpaceUntilEol(std::string_view text, std::size_t pos) {
	while (pos < text.size() && isHorizontalSpace(text[pos])) {
		++pos;
	}
	return pos >= text.size() || text[pos] == '\n' || text[pos] == '\r';
}

std::size_t advancePastLineEnding(std::string_view text, std::size_t pos) {
	while (pos < text.size() && isHorizontalSpace(text[pos])) {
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

bool isStandalonePhpOpenTag(std::string_view line) {
	if (!istartsWithAscii(line, "<?php")) {
		return false;
	}
	const std::string_view rest = line.substr(5);
	return isBlankLine(rest);
}

bool isPythonCodingLine(std::string_view line) {
	static const re2::RE2 codingRegex{R"(^[ \t\f]*#.*?coding[:=][ \t]*[-_.a-zA-Z0-9]+)"};
	return re2::RE2::PartialMatch(line, codingRegex);
}

bool isGoBuildTag(std::string_view line) {
	if (line.starts_with("//go:build")) {
		return line.size() == 10 || isHorizontalSpace(line[10]);
	}
	if (line.starts_with("// +build")) {
		return line.size() == 9 || isHorizontalSpace(line[9]);
	}
	return false;
}

std::optional<std::size_t> matchDelimitedTag(std::string_view text, std::size_t pos, std::string_view openPrefix,
    std::string_view closeToken, bool requireSpaceOrCloseAfterPrefix) {
	const std::string_view remaining = text.substr(pos);
	if (!istartsWithAscii(remaining, openPrefix)) {
		return std::nullopt;
	}

	if (requireSpaceOrCloseAfterPrefix && remaining.size() > openPrefix.size()) {
		const char next = remaining[openPrefix.size()];
		if (next != ' ' && next != '\t' && next != '\r' && next != '\n' && next != '?') {
			return std::nullopt;
		}
	}

	const std::size_t closePos = text.find(closeToken, pos + openPrefix.size());
	if (closePos == std::string_view::npos) {
		return std::nullopt;
	}

	const std::size_t tagEnd = closePos + closeToken.size();
	if (!onlyHorizontalSpaceUntilEol(text, tagEnd)) {
		return std::nullopt;
	}

	// Include trailing horizontal spaces on the same line? Keep end right at tagEnd.
	return tagEnd;
}

std::optional<std::string> parseDockerDirectiveKey(std::string_view line) {
	if (line.empty() || line[0] != '#') {
		return std::nullopt;
	}

	std::size_t pos = 1;
	while (pos < line.size() && isHorizontalSpace(line[pos])) {
		++pos;
	}

	if (pos >= line.size() || std::isalpha(static_cast<unsigned char>(line[pos])) == 0) {
		return std::nullopt;
	}

	const std::size_t keyStart = pos;
	++pos;
	while (pos < line.size() && std::isalnum(static_cast<unsigned char>(line[pos])) != 0) {
		++pos;
	}
	const std::string_view rawKey = line.substr(keyStart, pos - keyStart);

	while (pos < line.size() && isHorizontalSpace(line[pos])) {
		++pos;
	}
	if (pos >= line.size() || line[pos] != '=') {
		return std::nullopt;
	}
	++pos;

	if (isBlankLine(line.substr(pos))) {
		return std::nullopt;
	}

	std::string loweredKey;
	loweredKey.reserve(rawKey.size());
	for (const char ch : rawKey) {
		loweredKey.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
	}
	return loweredKey;
}

PreambleSpan scanDockerDirectives(std::string_view text, std::size_t startOffset) {
	PreambleSpan span{.startOffset = startOffset, .endOffset = startOffset};
	std::vector<std::string> seenKeys;
	std::size_t pos = startOffset;

	while (pos < text.size()) {
		const LineSlice line = readLineAt(text, pos);
		auto key = parseDockerDirectiveKey(line.content);
		if (!key.has_value()) {
			break;
		}
		if (std::ranges::find(seenKeys, *key) != seenKeys.end()) {
			break;
		}
		seenKeys.push_back(std::move(*key));
		span.endOffset = line.contentEnd;
		pos = line.nextLineStart;
	}

	return span;
}

} // namespace

bool isDockerfilePath(std::string_view repoRelativePath) noexcept {
	const std::size_t slashPos = repoRelativePath.find_last_of("/\\");
	const std::string_view basename =
	    (slashPos == std::string_view::npos) ? repoRelativePath : repoRelativePath.substr(slashPos + 1);
	if (basename.empty()) {
		return false;
	}

	if (iequalsAscii(basename, "dockerfile") || iequalsAscii(basename, "containerfile")) {
		return true;
	}
	if ((istartsWithAscii(basename, "dockerfile.") && basename.size() > 11) ||
	    (istartsWithAscii(basename, "containerfile.") && basename.size() > 14)) {
		return true;
	}

	const std::size_t dotPos = basename.rfind('.');
	if (dotPos != std::string_view::npos && dotPos > 0 && dotPos + 1 < basename.size()) {
		const std::string_view ext = basename.substr(dotPos + 1);
		if (iequalsAscii(ext, "dockerfile") || iequalsAscii(ext, "containerfile")) {
			return true;
		}
	}

	return false;
}

PreambleSpan scanPreamble(std::string_view text, std::size_t startOffset, PreambleOptions options) {
	PreambleSpan span{.startOffset = startOffset, .endOffset = startOffset};
	if (startOffset >= text.size()) {
		return span;
	}

	if (options.dockerDirectives) {
		return scanDockerDirectives(text, startOffset);
	}

	std::size_t pos = startOffset;
	std::size_t lineIndex = 0;
	bool sawShebang = false;

	while (pos < text.size()) {
		const LineSlice line = readLineAt(text, pos);

		// Allow blank lines ONLY if another preamble follows (tracked via span.endOffset).
		if (isBlankLine(line.content)) {
			if (!span.hasPreamble()) {
				// Leading blank lines before any preamble are not part of a preamble.
				break;
			}
			pos = line.nextLineStart;
			++lineIndex;
			continue;
		}

		// 1. Shebang on line 0
		if (lineIndex == 0 && line.content.starts_with("#!")) {
			sawShebang = true;
			span.endOffset = line.contentEnd;
			pos = line.nextLineStart;
			++lineIndex;
			continue;
		}

		// 2. PHP open tag (`<?php` on its own line)
		if (isStandalonePhpOpenTag(line.content)) {
			span.hasPhpOpenTag = true;
			span.endOffset = line.contentEnd;
			pos = line.nextLineStart;
			++lineIndex;
			continue;
		}

		// 3. XML declaration (`<?xml ... ?>`)
		if (auto xmlEnd = matchDelimitedTag(text, pos, "<?xml", "?>", true); xmlEnd.has_value()) {
			span.hasXmlDeclaration = true;
			span.endOffset = *xmlEnd;
			pos = advancePastLineEnding(text, *xmlEnd);
			++lineIndex;
			continue;
		}

		// 4. HTML / SGML DOCTYPE (`<!DOCTYPE ...>`)
		if (auto doctypeEnd = matchDelimitedTag(text, pos, "<!doctype", ">", true); doctypeEnd.has_value()) {
			span.endOffset = *doctypeEnd;
			pos = advancePastLineEnding(text, *doctypeEnd);
			++lineIndex;
			continue;
		}

		// 5. Python PEP 263 encoding comment (line 0, or line 1 immediately after shebang)
		if ((lineIndex == 0 || (lineIndex == 1 && sawShebang)) && isPythonCodingLine(line.content)) {
			span.endOffset = line.contentEnd;
			pos = line.nextLineStart;
			++lineIndex;
			continue;
		}

		// 6. Go build constraints (`//go:build` / `// +build`)
		if (isGoBuildTag(line.content)) {
			span.endOffset = line.contentEnd;
			pos = line.nextLineStart;
			++lineIndex;
			continue;
		}

		// First non-preamble line reached.
		break;
	}

	return span;
}

} // namespace rightstamp::document
