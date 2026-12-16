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

#include "cli/cliParser.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace rightstamp::cli {

namespace {

struct ParseState {
	CliOptions options;
	bool hasCommand = false;
	bool sawQuiet = false;
	bool sawVerbose = false;
	bool stopEarly = false;
};

std::optional<std::string> parseConfigOption(
    std::span<const std::string_view> args, std::size_t& index, CliOptions& options) {
	const std::string_view arg = args[index];
	if (arg == "-c" || arg == "--config") {
		if (index + 1 >= args.size()) {
			return "option '" + std::string{arg} + "' requires a config file path";
		}
		const std::string_view value = args[++index];
		if (value.empty()) {
			return "option '" + std::string{arg} + "' path cannot be empty";
		}
		options.configPath = std::filesystem::path{value};
		return std::nullopt;
	}

	constexpr std::string_view configPrefix = "--config=";
	const std::string_view value = arg.substr(configPrefix.size());
	if (value.empty()) {
		return "option '--config=' path cannot be empty";
	}
	options.configPath = std::filesystem::path{value};
	return std::nullopt;
}

std::optional<std::string> parseFlag(std::span<const std::string_view> args, std::size_t& index, ParseState& state) {
	const std::string_view arg = args[index];
	if (arg == "-h" || arg == "--help") {
		state.options.command = Command::Help;
		state.stopEarly = true;
		return std::nullopt;
	}
	if (arg == "-V" || arg == "--version") {
		state.options.command = Command::Version;
		state.stopEarly = true;
		return std::nullopt;
	}
	if (arg == "-q" || arg == "--quiet") {
		state.sawQuiet = true;
		state.options.verbosity = Verbosity::Quiet;
		return std::nullopt;
	}
	if (arg == "-v" || arg == "--verbose") {
		state.sawVerbose = true;
		state.options.verbosity = Verbosity::Verbose;
		return std::nullopt;
	}
	if (arg == "--allow-shallow") {
		state.options.allowShallow = true;
		return std::nullopt;
	}
	if (arg == "--dry-run") {
		state.options.dryRun = true;
		return std::nullopt;
	}
	if (arg == "-c" || arg == "--config" || arg.starts_with("--config=")) {
		return parseConfigOption(args, index, state.options);
	}
	return "unknown option '" + std::string{arg} + "'";
}

std::optional<std::string> parsePositional(std::string_view arg, ParseState& state) {
	if (state.hasCommand) {
		state.options.paths.emplace_back(arg);
		return std::nullopt;
	}
	if (arg == "check") {
		state.options.command = Command::Check;
		state.hasCommand = true;
		return std::nullopt;
	}
	if (arg == "fix") {
		state.options.command = Command::Fix;
		state.hasCommand = true;
		return std::nullopt;
	}
	return "unknown command '" + std::string{arg} + "' (expected 'check' or 'fix')";
}

} // namespace

util::Result<CliOptions, std::string> parseCliArgs(std::span<const std::string_view> args) {
	if (args.empty()) {
		return util::Result<CliOptions, std::string>::ok(CliOptions{});
	}

	ParseState state;
	for (std::size_t i = 0; i < args.size(); ++i) {
		const std::string_view arg = args[i];
		if (state.options.hasPathSeparator) {
			state.options.paths.emplace_back(arg);
			continue;
		}
		if (arg == "--") {
			state.options.hasPathSeparator = true;
			continue;
		}

		auto err = arg.starts_with('-') ? parseFlag(args, i, state) : parsePositional(arg, state);
		if (err.has_value()) {
			return util::Result<CliOptions, std::string>::err(std::move(*err));
		}
		if (state.stopEarly) {
			return util::Result<CliOptions, std::string>::ok(std::move(state.options));
		}
	}

	if (!state.hasCommand) {
		return util::Result<CliOptions, std::string>::err("missing subcommand (expected 'check' or 'fix')");
	}
	if (state.sawQuiet && state.sawVerbose) {
		return util::Result<CliOptions, std::string>::err("options '--quiet' and '--verbose' cannot be used together");
	}
	if (state.options.dryRun && state.options.command != Command::Fix) {
		return util::Result<CliOptions, std::string>::err("option '--dry-run' is only valid with the 'fix' subcommand");
	}

	return util::Result<CliOptions, std::string>::ok(std::move(state.options));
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
