#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace rightstamp::cli {

enum class Command : std::uint8_t {
	Help,
	Version,
	Check,
	Fix,
};

enum class Verbosity : std::uint8_t {
	Quiet,
	Normal,
	Verbose,
};

struct CliOptions {
	Command command = Command::Help;
	std::optional<std::filesystem::path> configPath;
	bool allowShallow = false;
	bool dryRun = false;
	Verbosity verbosity = Verbosity::Normal;
	bool hasPathSeparator = false;
	std::vector<std::string> paths;
};

} // namespace rightstamp::cli
