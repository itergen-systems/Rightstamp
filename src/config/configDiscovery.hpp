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

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace rightstamp::config {

inline constexpr std::array<std::string_view, 2> defaultConfigFilenames{
    "rightstamp.toml",
    ".rightstamp.toml",
};

struct DiscoveredConfig {
	std::filesystem::path configPath;
	std::filesystem::path rootDir;
};

/// Walks upwards from startDir looking for a directory containing a `.git`
/// directory or file (for worktrees/submodules).
[[nodiscard]] std::optional<std::filesystem::path> findGitRoot(const std::filesystem::path& startDir);

/// Locates the Rightstamp config file. If explicitConfigPath is provided, validates
/// that it exists as a regular file. Otherwise searches for `rightstamp.toml` then
/// `.rightstamp.toml` in the git repository root (or startDir if outside a git repo).
[[nodiscard]] util::Result<DiscoveredConfig, std::string> discoverConfig(const std::filesystem::path& startDir,
    const std::optional<std::filesystem::path>& explicitConfigPath = std::nullopt);

} // namespace rightstamp::config
