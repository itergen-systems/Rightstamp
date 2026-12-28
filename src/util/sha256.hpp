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

#include "util/result.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace rightstamp::util {

/// Computes the lowercase hexadecimal SHA-256 digest of a byte sequence.
[[nodiscard]] std::string sha256Hex(std::span<const std::uint8_t> data);

/// Computes the lowercase hexadecimal SHA-256 digest of a string.
[[nodiscard]] std::string sha256Hex(std::string_view text);

/// Computes the lowercase hexadecimal SHA-256 digest of a file on disk.
[[nodiscard]] Result<std::string, std::string> sha256FileHex(const std::filesystem::path& filePath);

} // namespace rightstamp::util
