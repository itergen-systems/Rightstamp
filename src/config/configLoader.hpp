#pragma once

#include "config/config.hpp"
#include "util/result.hpp"

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace rightstamp::config {

/// Parses and validates a Rightstamp TOML configuration from an in-memory string.
/// If baseDir is provided, relative `[[license]].file` paths are resolved against it.
[[nodiscard]] util::Result<Config, std::vector<Diagnostic>> loadConfigFromString(
    std::string_view tomlContent, const std::optional<std::filesystem::path>& baseDir = std::nullopt);

/// Reads, parses, and validates a Rightstamp TOML configuration file from disk.
[[nodiscard]] util::Result<Config, std::vector<Diagnostic>> loadConfigFromFile(const std::filesystem::path& filePath);

} // namespace rightstamp::config
