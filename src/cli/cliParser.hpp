#pragma once

#include "cli/cliOptions.hpp"
#include "util/result.hpp"

#include <span>
#include <string>
#include <string_view>

namespace rightstamp::cli {

/// Parses command-line arguments (excluding argv[0]) into structured CliOptions.
[[nodiscard]] util::Result<CliOptions, std::string> parseCliArgs(std::span<const std::string_view> args);

/// Returns formatted CLI usage and help text.
[[nodiscard]] std::string usageText();

} // namespace rightstamp::cli
