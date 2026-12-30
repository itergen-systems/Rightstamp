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

#include "config/config.hpp"
#include "util/result.hpp"

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace rightstamp::config {

/// Parses and validates a Rightstamp TOML configuration from an in-memory string.
/// If baseDir is provided, relative `[[license]].file` paths are resolved strictly within it
/// without traversing symbolic links.
[[nodiscard]] util::Result<Config, std::vector<Diagnostic>> loadConfigFromString(std::string_view tomlContent,
    const std::optional<std::filesystem::path>& baseDir = std::nullopt,
    std::string_view runningVersion = RIGHTSTAMP_VERSION);

/// Reads, parses, and validates a Rightstamp TOML configuration file from disk.
[[nodiscard]] util::Result<Config, std::vector<Diagnostic>> loadConfigFromFile(
    const std::filesystem::path& filePath, std::string_view runningVersion = RIGHTSTAMP_VERSION);

} // namespace rightstamp::config
