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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace rightstamp::cli {

namespace {

struct ParseState {
	CliOptions options;
	bool hasCommand = false;
	bool inSelfGroup = false;
	bool hasSelfSubcommand = false;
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

bool hasAnyInternalOption(const CliOptions& opts) noexcept {
	return opts.internalElevatedWorker || opts.internalUninstallHelper || opts.internalParentPid.has_value() ||
	    opts.internalStage1Pid.has_value() || opts.internalStatusPipe.has_value() || opts.internalTargetExe.has_value();
}

std::optional<std::uint32_t> parsePositiveUint32(std::string_view raw) noexcept {
	if (raw.empty()) {
		return std::nullopt;
	}
	std::uint64_t value = 0;
	for (const char ch : raw) {
		if (ch < '0' || ch > '9') {
			return std::nullopt;
		}
		value = (value * 10U) + static_cast<std::uint64_t>(ch - '0');
		if (value > std::numeric_limits<std::uint32_t>::max()) {
			return std::nullopt;
		}
	}
	if (value == 0U) {
		return std::nullopt;
	}
	return static_cast<std::uint32_t>(value);
}

bool isValidPipeToken(std::string_view token) noexcept {
	if (token.empty() || token.size() > 64U) {
		return false;
	}
	return std::ranges::all_of(token, [](char ch) {
		const bool isAlphaNum = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
		return isAlphaNum || ch == '_' || ch == '-';
	});
}

std::optional<std::string> parseInternalFlag(std::string_view arg, CliOptions& options) {
	if (arg == "--internal-elevated-worker") {
		options.internalElevatedWorker = true;
		return std::nullopt;
	}
	if (arg == "--internal-uninstall-helper") {
		options.internalUninstallHelper = true;
		return std::nullopt;
	}
	constexpr std::string_view parentPidPrefix = "--internal-parent-pid=";
	if (arg.starts_with(parentPidPrefix)) {
		const auto parsed = parsePositiveUint32(arg.substr(parentPidPrefix.size()));
		if (!parsed.has_value()) {
			return "option '--internal-parent-pid' requires a positive 32-bit integer";
		}
		options.internalParentPid = *parsed;
		return std::nullopt;
	}
	constexpr std::string_view stage1PidPrefix = "--internal-stage1-pid=";
	if (arg.starts_with(stage1PidPrefix)) {
		const auto parsed = parsePositiveUint32(arg.substr(stage1PidPrefix.size()));
		if (!parsed.has_value()) {
			return "option '--internal-stage1-pid' requires a positive 32-bit integer";
		}
		options.internalStage1Pid = *parsed;
		return std::nullopt;
	}
	constexpr std::string_view statusPipePrefix = "--internal-status-pipe=";
	if (arg.starts_with(statusPipePrefix)) {
		const std::string_view token = arg.substr(statusPipePrefix.size());
		if (!isValidPipeToken(token)) {
			return "option '--internal-status-pipe' has an invalid pipe token";
		}
		options.internalStatusPipe = std::string{token};
		return std::nullopt;
	}
	constexpr std::string_view targetExePrefix = "--internal-target-exe=";
	if (arg.starts_with(targetExePrefix)) {
		const std::string_view target = arg.substr(targetExePrefix.size());
		if (target.empty() || target.find('\0') != std::string_view::npos) {
			return "option '--internal-target-exe' requires a non-empty executable path";
		}
		options.internalTargetExe = std::filesystem::path{target};
		return std::nullopt;
	}
	return "unknown option '" + std::string{arg} + "'";
}

std::optional<std::string> parseFlag(std::span<const std::string_view> args, std::size_t& index, ParseState& state) {
	const std::string_view arg = args[index];
	if (arg == "-h" || arg == "--help") {
		state.options.command = state.inSelfGroup ? Command::SelfHelp : Command::Help;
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
	if (arg == "--check") {
		state.options.checkOnly = true;
		return std::nullopt;
	}
	if (arg == "-y" || arg == "--yes") {
		state.options.assumeYes = true;
		return std::nullopt;
	}
	if (arg == "-c" || arg == "--config" || arg.starts_with("--config=")) {
		return parseConfigOption(args, index, state.options);
	}
	if (arg.starts_with("--internal-")) {
		return parseInternalFlag(arg, state.options);
	}
	return "unknown option '" + std::string{arg} + "'";
}

std::optional<std::string> parsePositional(std::string_view arg, ParseState& state) {
	if (state.inSelfGroup) {
		if (!state.hasSelfSubcommand) {
			if (arg == "update") {
				state.options.command = Command::SelfUpdate;
				state.hasSelfSubcommand = true;
				return std::nullopt;
			}
			if (arg == "uninstall") {
				state.options.command = Command::SelfUninstall;
				state.hasSelfSubcommand = true;
				return std::nullopt;
			}
			return "unknown 'self' subcommand '" + std::string{arg} + "' (expected 'update' or 'uninstall')";
		}
		if (state.options.command == Command::SelfUpdate) {
			if (state.options.targetVersion.has_value()) {
				return "unexpected argument '" + std::string{arg} + "' for 'self update'";
			}
			state.options.targetVersion = std::string{arg};
			return std::nullopt;
		}
		return "unexpected argument '" + std::string{arg} + "' for 'self uninstall'";
	}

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
	if (arg == "self") {
		state.options.command = Command::SelfHelp;
		state.hasCommand = true;
		state.inSelfGroup = true;
		return std::nullopt;
	}
	return "unknown command '" + std::string{arg} + "' (expected 'check', 'fix', or 'self')";
}

std::optional<std::string> validateWorkerOptions(const CliOptions& opts) {
	if (opts.command == Command::SelfUpdate && !opts.targetVersion.has_value()) {
		return "option '--internal-elevated-worker' for 'self update' requires an explicit target version";
	}
	if (opts.command == Command::SelfUninstall && !opts.assumeYes) {
		return "option '--internal-elevated-worker' for 'self uninstall' requires '--yes'";
	}
	return std::nullopt;
}

std::optional<std::string> validateHelperOptions(const CliOptions& opts) {
	if (opts.command != Command::SelfUninstall) {
		return "option '--internal-uninstall-helper' is only valid with 'self uninstall'";
	}
	if (!opts.assumeYes) {
		return "option '--internal-uninstall-helper' requires '--yes'";
	}
	if (!opts.internalTargetExe.has_value()) {
		return "option '--internal-uninstall-helper' requires '--internal-target-exe'";
	}
	if (opts.internalStatusPipe.has_value()) {
		return "option '--internal-status-pipe' is not valid with '--internal-uninstall-helper'";
	}
	return std::nullopt;
}

std::optional<std::string> validateInternalSelfOptions(const CliOptions& opts) {
	if (opts.command == Command::SelfHelp) {
		return "internal options are not valid with 'self' help";
	}
	if (opts.checkOnly) {
		return "internal options cannot be used together with '--check'";
	}
	if (opts.internalElevatedWorker && opts.internalUninstallHelper) {
		return "options '--internal-elevated-worker' and '--internal-uninstall-helper' cannot be combined";
	}
	if (opts.internalStatusPipe.has_value() && !opts.internalElevatedWorker) {
		return "option '--internal-status-pipe' requires '--internal-elevated-worker'";
	}
	if (opts.internalTargetExe.has_value() && !opts.internalUninstallHelper) {
		return "option '--internal-target-exe' requires '--internal-uninstall-helper'";
	}
	if (opts.internalStage1Pid.has_value() && !opts.internalUninstallHelper) {
		return "option '--internal-stage1-pid' requires '--internal-uninstall-helper'";
	}
	if (opts.internalParentPid.has_value() && !opts.internalElevatedWorker && !opts.internalUninstallHelper) {
		return "option '--internal-parent-pid' requires an internal worker or helper mode";
	}
	if (opts.internalElevatedWorker) {
		return validateWorkerOptions(opts);
	}
	if (opts.internalUninstallHelper) {
		return validateHelperOptions(opts);
	}
	return std::nullopt;
}

std::optional<std::string> validateSelfOptions(const CliOptions& opts) {
	if (opts.configPath.has_value()) {
		return "option '--config' is not valid with 'self' commands";
	}
	if (opts.allowShallow) {
		return "option '--allow-shallow' is not valid with 'self' commands";
	}
	if (opts.dryRun) {
		return "option '--dry-run' is not valid with 'self' commands (use '--check' with 'self update')";
	}
	if (opts.hasPathSeparator) {
		return "path separator '--' is not valid with 'self' commands";
	}
	if (opts.checkOnly && opts.command != Command::SelfUpdate) {
		return "option '--check' is only valid with 'self update'";
	}
	if (opts.checkOnly && opts.targetVersion.has_value()) {
		return "option '--check' cannot be used together with an explicit version";
	}
	if (opts.assumeYes && opts.command != Command::SelfUninstall) {
		return "option '--yes' is only valid with 'self uninstall'";
	}
	if (!hasAnyInternalOption(opts)) {
		return std::nullopt;
	}
	return validateInternalSelfOptions(opts);
}

std::optional<std::string> validateRepoOptions(const CliOptions& opts) {
	if (hasAnyInternalOption(opts)) {
		return "internal options are only valid with 'self' commands";
	}
	if (opts.dryRun && opts.command != Command::Fix) {
		return "option '--dry-run' is only valid with the 'fix' subcommand";
	}
	if (opts.checkOnly) {
		return "option '--check' is only valid with 'self update'";
	}
	if (opts.assumeYes) {
		return "option '--yes' is only valid with 'self uninstall'";
	}
	return std::nullopt;
}

std::optional<std::string> validateOptions(const ParseState& state) {
	if (!state.hasCommand) {
		return "missing subcommand (expected 'check', 'fix', or 'self')";
	}
	if (state.sawQuiet && state.sawVerbose) {
		return "options '--quiet' and '--verbose' cannot be used together";
	}

	const CliOptions& opts = state.options;
	const bool isSelf = opts.command == Command::SelfHelp || opts.command == Command::SelfUpdate ||
	    opts.command == Command::SelfUninstall;
	return isSelf ? validateSelfOptions(opts) : validateRepoOptions(opts);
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

	if (auto validationErr = validateOptions(state); validationErr.has_value()) {
		return util::Result<CliOptions, std::string>::err(std::move(*validationErr));
	}

	return util::Result<CliOptions, std::string>::ok(std::move(state.options));
}

std::string usageText() {
	return "Usage: rightstamp <command> [options] [-- <paths>...]\n"
	       "\n"
	       "Commands:\n"
	       "  check              Verify copyright headers without modifying files\n"
	       "  fix                Insert or update copyright headers in place\n"
	       "  self               Manage a standalone Rightstamp installation\n"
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

std::string selfUsageText() {
	return "Usage: rightstamp self <subcommand> [options]\n"
	       "\n"
	       "Subcommands:\n"
	       "  update [version]   Update a standalone installation to the latest stable\n"
	       "                     release (or a specific X.Y.Z version)\n"
	       "  uninstall          Remove a standalone Rightstamp installation\n"
	       "\n"
	       "Options:\n"
	       "      --check        Check for a newer stable release without updating (update only)\n"
	       "  -y, --yes          Skip confirmation prompts (uninstall only)\n"
	       "  -q, --quiet        Suppress normal output (errors still print to stderr)\n"
	       "  -v, --verbose      Show detailed diagnostic output\n"
	       "  -h, --help         Show this help message\n";
}

} // namespace rightstamp::cli
