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
[[nodiscard]] util::Result<DiscoveredConfig, std::string>
discoverConfig(const std::filesystem::path& startDir,
               const std::optional<std::filesystem::path>& explicitConfigPath = std::nullopt);

} // namespace rightstamp::config
