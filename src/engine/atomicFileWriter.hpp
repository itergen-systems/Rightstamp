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

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace rightstamp::engine {

/// Atomically writes content to targetPath via a same-directory temporary file
/// and atomic rename/replace, preserving file permissions where supported.
[[nodiscard]] util::Result<bool, std::string> atomicWriteFile(
    const std::filesystem::path& targetPath, std::string_view content);

namespace detail {

using TempNameGenerator = std::function<util::Result<std::string, std::string>()>;

[[nodiscard]] util::Result<std::string, std::string> generateRandomTempName();

[[nodiscard]] util::Result<bool, std::string> atomicWriteFileWithNameGenerator(
    const std::filesystem::path& targetPath, std::string_view content, const TempNameGenerator& generateTempName);

} // namespace detail

} // namespace rightstamp::engine
