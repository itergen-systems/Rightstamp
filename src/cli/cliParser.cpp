#include "cli/cliParser.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace rightstamp::cli {

util::Result<CliOptions, std::string> parseCliArgs(std::span<const std::string_view> args) {
	if (args.empty()) {
		return util::Result<CliOptions, std::string>::ok(CliOptions{});
	}

	CliOptions options;
	bool hasCommand = false;
	bool sawQuiet = false;
	bool sawVerbose = false;

	for (std::size_t i = 0; i < args.size(); ++i) {
		const std::string_view arg = args[i];

		if (options.hasPathSeparator) {
			options.paths.emplace_back(arg);
			continue;
		}

		if (arg == "--") {
			options.hasPathSeparator = true;
			continue;
		}

		if (arg == "-h" || arg == "--help") {
			options.command = Command::Help;
			return util::Result<CliOptions, std::string>::ok(std::move(options));
		}

		if (arg == "-V" || arg == "--version") {
			options.command = Command::Version;
			return util::Result<CliOptions, std::string>::ok(std::move(options));
		}

		if (arg == "-q" || arg == "--quiet") {
			sawQuiet = true;
			options.verbosity = Verbosity::Quiet;
			continue;
		}

		if (arg == "-v" || arg == "--verbose") {
			sawVerbose = true;
			options.verbosity = Verbosity::Verbose;
			continue;
		}

		if (arg == "--allow-shallow") {
			options.allowShallow = true;
			continue;
		}

		if (arg == "--dry-run") {
			options.dryRun = true;
			continue;
		}

		if (arg == "-c" || arg == "--config") {
			if (i + 1 >= args.size()) {
				return util::Result<CliOptions, std::string>::err("option '" + std::string{arg} +
																  "' requires a config file path");
			}
			const std::string_view value = args[++i];
			if (value.empty()) {
				return util::Result<CliOptions, std::string>::err("option '" + std::string{arg} +
																  "' path cannot be empty");
			}
			options.configPath = std::filesystem::path{value};
			continue;
		}

		constexpr std::string_view configPrefix = "--config=";
		if (arg.starts_with(configPrefix)) {
			const std::string_view value = arg.substr(configPrefix.size());
			if (value.empty()) {
				return util::Result<CliOptions, std::string>::err("option '--config=' path cannot be empty");
			}
			options.configPath = std::filesystem::path{value};
			continue;
		}

		if (arg.starts_with('-')) {
			return util::Result<CliOptions, std::string>::err("unknown option '" + std::string{arg} + "'");
		}

		if (!hasCommand) {
			if (arg == "check") {
				options.command = Command::Check;
				hasCommand = true;
				continue;
			}
			if (arg == "fix") {
				options.command = Command::Fix;
				hasCommand = true;
				continue;
			}
			return util::Result<CliOptions, std::string>::err("unknown command '" + std::string{arg} +
															  "' (expected 'check' or 'fix')");
		}

		options.paths.emplace_back(arg);
	}

	if (!hasCommand) {
		return util::Result<CliOptions, std::string>::err("missing subcommand (expected 'check' or 'fix')");
	}

	if (sawQuiet && sawVerbose) {
		return util::Result<CliOptions, std::string>::err("options '--quiet' and '--verbose' cannot be used together");
	}

	if (options.dryRun && options.command != Command::Fix) {
		return util::Result<CliOptions, std::string>::err("option '--dry-run' is only valid with the 'fix' subcommand");
	}

	return util::Result<CliOptions, std::string>::ok(std::move(options));
}

std::string usageText() {
	return "Usage: rightstamp <command> [options] [-- <paths>...]\n"
		   "\n"
		   "Commands:\n"
		   "  check              Verify copyright headers without modifying files\n"
		   "  fix                Insert or update copyright headers in place\n"
		   "\n"
		   "Options:\n"
		   "  -c, --config <path>  Path to rightstamp.toml config file\n"
		   "      --allow-shallow  Allow running in a shallow git clone\n"
		   "      --dry-run        Preview changes without writing (fix mode only)\n"
		   "  -q, --quiet          Suppress normal output (errors still print to stderr)\n"
		   "  -v, --verbose        Show unchanged and skipped files with reasons\n"
		   "  -h, --help           Show this help message\n"
		   "  -V, --version        Show the Rightstamp version\n"
		   "\n"
		   "Exit codes:\n"
		   "  0  All files compliant (or updated in fix mode)\n"
		   "  1  One or more files need header updates (check / fix --dry-run)\n"
		   "  2  Configuration, CLI, git, template, or I/O error\n";
}

} // namespace rightstamp::cli
