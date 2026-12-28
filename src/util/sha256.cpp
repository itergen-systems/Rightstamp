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

#include "util/sha256.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <span>
#include <string>
#include <string_view>

namespace rightstamp::util {

namespace {

constexpr std::array<std::uint32_t, 64> kRoundConstants = {
    0x428a2f98U,
    0x71374491U,
    0xb5c0fbcfU,
    0xe9b5dba5U,
    0x3956c25bU,
    0x59f111f1U,
    0x923f82a4U,
    0xab1c5ed5U,
    0xd807aa98U,
    0x12835b01U,
    0x243185beU,
    0x550c7dc3U,
    0x72be5d74U,
    0x80deb1feU,
    0x9bdc06a7U,
    0xc19bf174U,
    0xe49b69c1U,
    0xefbe4786U,
    0x0fc19dc6U,
    0x240ca1ccU,
    0x2de92c6fU,
    0x4a7484aaU,
    0x5cb0a9dcU,
    0x76f988daU,
    0x983e5152U,
    0xa831c66dU,
    0xb00327c8U,
    0xbf597fc7U,
    0xc6e00bf3U,
    0xd5a79147U,
    0x06ca6351U,
    0x14292967U,
    0x27b70a85U,
    0x2e1b2138U,
    0x4d2c6dfcU,
    0x53380d13U,
    0x650a7354U,
    0x766a0abbU,
    0x81c2c92eU,
    0x92722c85U,
    0xa2bfe8a1U,
    0xa81a664bU,
    0xc24b8b70U,
    0xc76c51a3U,
    0xd192e819U,
    0xd6990624U,
    0xf40e3585U,
    0x106aa070U,
    0x19a4c116U,
    0x1e376c08U,
    0x2748774cU,
    0x34b0bcb5U,
    0x391c0cb3U,
    0x4ed8aa4aU,
    0x5b9cca4fU,
    0x682e6ff3U,
    0x748f82eeU,
    0x78a5636fU,
    0x84c87814U,
    0x8cc70208U,
    0x90befffaU,
    0xa4506cebU,
    0xbef9a3f7U,
    0xc67178f2U,
};

class Sha256State {
  public:
	void update(std::span<const std::uint8_t> bytes) noexcept {
		std::size_t offset = 0;
		while (offset < bytes.size()) {
			const std::size_t space = block.size() - blockUsed;
			const std::size_t toCopy = std::min(space, bytes.size() - offset);
			std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(offset), static_cast<std::ptrdiff_t>(toCopy),
			    block.begin() + static_cast<std::ptrdiff_t>(blockUsed));
			blockUsed += toCopy;
			totalBytes += toCopy;
			offset += toCopy;
			if (blockUsed == block.size()) {
				compressBlock();
				blockUsed = 0;
			}
		}
	}

	[[nodiscard]] std::string finalizeHex() {
		const std::uint64_t totalBits = totalBytes * 8U;

		block.at(blockUsed++) = 0x80U;
		if (blockUsed > 56U) {
			std::fill(block.begin() + static_cast<std::ptrdiff_t>(blockUsed), block.end(), std::uint8_t{0});
			compressBlock();
			blockUsed = 0;
		}
		std::fill(block.begin() + static_cast<std::ptrdiff_t>(blockUsed), block.begin() + 56, std::uint8_t{0});

		for (std::size_t i = 0; i < 8U; ++i) {
			const auto shift = static_cast<unsigned int>((7U - i) * 8U);
			block.at(56U + i) = static_cast<std::uint8_t>((totalBits >> shift) & 0xFFU);
		}
		compressBlock();

		constexpr std::string_view hexDigits = "0123456789abcdef";
		std::string result;
		result.reserve(64U);
		for (const std::uint32_t word : hash) {
			for (int shift = 28; shift >= 0; shift -= 4) {
				const auto nibble = static_cast<std::size_t>((word >> static_cast<unsigned int>(shift)) & 0xFU);
				result.push_back(hexDigits[nibble]);
			}
		}
		return result;
	}

  private:
	void compressBlock() noexcept {
		std::array<std::uint32_t, 64> w{};
		for (std::size_t i = 0; i < 16U; ++i) {
			const std::size_t base = i * 4U;
			w.at(i) = (static_cast<std::uint32_t>(block.at(base)) << 24U) |
			    (static_cast<std::uint32_t>(block.at(base + 1U)) << 16U) |
			    (static_cast<std::uint32_t>(block.at(base + 2U)) << 8U) |
			    static_cast<std::uint32_t>(block.at(base + 3U));
		}
		for (std::size_t i = 16U; i < 64U; ++i) {
			const std::uint32_t s0 = std::rotr(w.at(i - 15U), 7) ^ std::rotr(w.at(i - 15U), 18) ^ (w.at(i - 15U) >> 3U);
			const std::uint32_t s1 = std::rotr(w.at(i - 2U), 17) ^ std::rotr(w.at(i - 2U), 19) ^ (w.at(i - 2U) >> 10U);
			w.at(i) = w.at(i - 16U) + s0 + w.at(i - 7U) + s1;
		}

		std::uint32_t a = hash[0];
		std::uint32_t b = hash[1];
		std::uint32_t c = hash[2];
		std::uint32_t d = hash[3];
		std::uint32_t e = hash[4];
		std::uint32_t f = hash[5];
		std::uint32_t g = hash[6];
		std::uint32_t h = hash[7];

		for (std::size_t i = 0; i < 64U; ++i) {
			const std::uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
			const std::uint32_t ch = (e & f) ^ ((~e) & g);
			const std::uint32_t temp1 = h + s1 + ch + kRoundConstants.at(i) + w.at(i);
			const std::uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
			const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
			const std::uint32_t temp2 = s0 + maj;

			h = g;
			g = f;
			f = e;
			e = d + temp1;
			d = c;
			c = b;
			b = a;
			a = temp1 + temp2;
		}

		hash[0] += a;
		hash[1] += b;
		hash[2] += c;
		hash[3] += d;
		hash[4] += e;
		hash[5] += f;
		hash[6] += g;
		hash[7] += h;
	}

	std::array<std::uint32_t, 8> hash = {
	    0x6a09e667U,
	    0xbb67ae85U,
	    0x3c6ef372U,
	    0xa54ff53aU,
	    0x510e527fU,
	    0x9b05688cU,
	    0x1f83d9abU,
	    0x5be0cd19U,
	};
	std::array<std::uint8_t, 64> block{};
	std::size_t blockUsed = 0;
	std::uint64_t totalBytes = 0;
};

} // namespace

std::string sha256Hex(std::span<const std::uint8_t> data) {
	Sha256State state;
	state.update(data);
	return state.finalizeHex();
}

std::string sha256Hex(std::string_view text) {
	Sha256State state;
	std::array<std::uint8_t, 256> chunk{};
	std::size_t offset = 0;
	while (offset < text.size()) {
		const std::size_t count = std::min(chunk.size(), text.size() - offset);
		for (std::size_t i = 0; i < count; ++i) {
			chunk.at(i) = static_cast<std::uint8_t>(text[offset + i]);
		}
		state.update(std::span<const std::uint8_t>{chunk.data(), count});
		offset += count;
	}
	return state.finalizeHex();
}

Result<std::string, std::string> sha256FileHex(const std::filesystem::path& filePath) {
	std::ifstream stream(filePath, std::ios::binary);
	if (!stream.is_open()) {
		return Result<std::string, std::string>::err(
		    "failed to open file for SHA-256 verification: '" + filePath.string() + "'");
	}

	Sha256State state;
	std::array<char, 8192> rawBuf{};
	std::array<std::uint8_t, 8192> byteBuf{};
	while (stream.good()) {
		stream.read(rawBuf.data(), static_cast<std::streamsize>(rawBuf.size()));
		const std::streamsize readCount = stream.gcount();
		if (readCount > 0) {
			const auto count = static_cast<std::size_t>(readCount);
			for (std::size_t i = 0; i < count; ++i) {
				byteBuf.at(i) = static_cast<std::uint8_t>(rawBuf.at(i));
			}
			state.update(std::span<const std::uint8_t>{byteBuf.data(), count});
		}
	}
	if (stream.bad()) {
		return Result<std::string, std::string>::err(
		    "failed to read file for SHA-256 verification: '" + filePath.string() + "'");
	}
	return Result<std::string, std::string>::ok(state.finalizeHex());
}

} // namespace rightstamp::util
