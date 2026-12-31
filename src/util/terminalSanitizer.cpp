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

#include "util/terminalSanitizer.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rightstamp::util {

namespace {

constexpr std::string_view hexDigits = "0123456789abcdef";

struct DecodedUtf8 {
	std::uint32_t codePoint = 0U;
	std::size_t length = 1U;
	bool valid = false;
};

std::uint32_t byteAt(std::string_view text, std::size_t pos) noexcept {
	return static_cast<std::uint32_t>(static_cast<unsigned char>(text[pos]));
}

bool isUtf8Continuation(std::uint32_t byte) noexcept {
	return (byte & 0xC0U) == 0x80U;
}

DecodedUtf8 decodeUtf8TwoByte(std::string_view text, std::size_t pos, std::uint32_t b0) noexcept {
	if (pos + 1U >= text.size()) {
		return {};
	}
	const std::uint32_t b1 = byteAt(text, pos + 1U);
	if (!isUtf8Continuation(b1)) {
		return {};
	}
	const std::uint32_t cp = ((b0 & 0x1FU) << 6U) | (b1 & 0x3FU);
	if (cp < 0x80U) {
		return {};
	}
	return DecodedUtf8{.codePoint = cp, .length = 2U, .valid = true};
}

DecodedUtf8 decodeUtf8ThreeByte(std::string_view text, std::size_t pos, std::uint32_t b0) noexcept {
	if (pos + 2U >= text.size()) {
		return {};
	}
	const std::uint32_t b1 = byteAt(text, pos + 1U);
	const std::uint32_t b2 = byteAt(text, pos + 2U);
	if (!isUtf8Continuation(b1) || !isUtf8Continuation(b2)) {
		return {};
	}
	const std::uint32_t cp = ((b0 & 0x0FU) << 12U) | ((b1 & 0x3FU) << 6U) | (b2 & 0x3FU);
	if (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU)) {
		return {};
	}
	return DecodedUtf8{.codePoint = cp, .length = 3U, .valid = true};
}

DecodedUtf8 decodeUtf8FourByte(std::string_view text, std::size_t pos, std::uint32_t b0) noexcept {
	if (pos + 3U >= text.size()) {
		return {};
	}
	const std::uint32_t b1 = byteAt(text, pos + 1U);
	const std::uint32_t b2 = byteAt(text, pos + 2U);
	const std::uint32_t b3 = byteAt(text, pos + 3U);
	if (!isUtf8Continuation(b1) || !isUtf8Continuation(b2) || !isUtf8Continuation(b3)) {
		return {};
	}
	const std::uint32_t cp = ((b0 & 0x07U) << 18U) | ((b1 & 0x3FU) << 12U) | ((b2 & 0x3FU) << 6U) | (b3 & 0x3FU);
	if (cp < 0x10000U || cp > 0x10FFFFU) {
		return {};
	}
	return DecodedUtf8{.codePoint = cp, .length = 4U, .valid = true};
}

DecodedUtf8 decodeUtf8At(std::string_view text, std::size_t pos) noexcept {
	const std::uint32_t b0 = byteAt(text, pos);
	if (b0 < 0x80U) {
		return DecodedUtf8{.codePoint = b0, .length = 1U, .valid = true};
	}
	if ((b0 & 0xE0U) == 0xC0U) {
		return decodeUtf8TwoByte(text, pos, b0);
	}
	if ((b0 & 0xF0U) == 0xE0U) {
		return decodeUtf8ThreeByte(text, pos, b0);
	}
	if ((b0 & 0xF8U) == 0xF0U) {
		return decodeUtf8FourByte(text, pos, b0);
	}
	return {};
}

bool isUnsafeUnicodeControl(std::uint32_t codePoint) noexcept {
	if (codePoint >= 0x0080U && codePoint <= 0x009FU) {
		return true;
	}
	if (codePoint == 0x061CU || codePoint == 0x200EU || codePoint == 0x200FU) {
		return true;
	}
	if (codePoint >= 0x2028U && codePoint <= 0x202EU) {
		return true;
	}
	return codePoint >= 0x2066U && codePoint <= 0x2069U;
}

void appendHexByte(std::string& out, std::uint32_t byte) {
	out.append("\\x");
	out.push_back(hexDigits[(byte >> 4U) & 0x0FU]);
	out.push_back(hexDigits[byte & 0x0FU]);
}

void appendUnicodeEscape(std::string& out, std::uint32_t codePoint) {
	out.append("\\u");
	out.push_back(hexDigits[(codePoint >> 12U) & 0x0FU]);
	out.push_back(hexDigits[(codePoint >> 8U) & 0x0FU]);
	out.push_back(hexDigits[(codePoint >> 4U) & 0x0FU]);
	out.push_back(hexDigits[codePoint & 0x0FU]);
}

void appendAsciiOrControl(std::string& out, std::uint32_t byte) {
	if (byte >= 0x20U && byte <= 0x7EU) {
		out.push_back(static_cast<char>(byte));
		return;
	}
	if (byte == '\n') {
		out.append("\\n");
		return;
	}
	if (byte == '\r') {
		out.append("\\r");
		return;
	}
	if (byte == '\t') {
		out.append("\\t");
		return;
	}
	appendHexByte(out, byte);
}

} // namespace

std::string sanitizeForDisplay(std::string_view text) {
	std::string out;
	out.reserve(text.size());

	std::size_t pos = 0U;
	while (pos < text.size()) {
		const std::uint32_t rawByte = byteAt(text, pos);
		if (rawByte < 0x80U) {
			appendAsciiOrControl(out, rawByte);
			++pos;
			continue;
		}

		const DecodedUtf8 decoded = decodeUtf8At(text, pos);
		if (!decoded.valid) {
			appendHexByte(out, rawByte);
			++pos;
			continue;
		}

		if (isUnsafeUnicodeControl(decoded.codePoint)) {
			appendUnicodeEscape(out, decoded.codePoint);
		} else {
			out.append(text.substr(pos, decoded.length));
		}
		pos += decoded.length;
	}

	return out;
}

} // namespace rightstamp::util
