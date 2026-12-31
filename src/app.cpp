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

#include "app.hpp"

#include "cli/cliOptions.hpp"
#include "cli/cliParser.hpp"
#include "config/configDiscovery.hpp"
#include "config/configLoader.hpp"
#include "engine/pipeline.hpp"
#include "git/gitCliHistoryProvider.hpp"
#include "self/selfManager.hpp"
#include "util/terminalSanitizer.hpp"

#include <filesystem>
#include <iostream>
#include <optional>
#include <ostream>
#include <string>
#include <system_error>
#include <vector>

namespace rightstamp {

namespace {

bool anyExplicitPathIsDirectory(const std::filesystem::path& workingDir, const std::vector<std::string>& paths) {
	for (const std::string& raw : paths) {
		std::filesystem::path candidate{raw};
		if (candidate.is_relative()) {
			candidate = workingDir / candidate;
		}
		std::error_code ec;
		if (std::filesystem::is_directory(candidate, ec) && !ec) {
			return true;
		}
	}
	return false;
}

void printReports(
    const engine::PipelineSummary& summary, cli::Verbosity verbosity, std::ostream& out, std::ostream& err) {
	for (const engine::FileReport& report : summary.reports) {
		const std::string displayPath = util::sanitizeForDisplay(report.repoRelativePath);
		switch (report.status) {
			case engine::FileStatus::Updated:
				if (verbosity != cli::Verbosity::Quiet) {
					out << "updated: " << displayPath << '\n';
				}
				break;
			case engine::FileStatus::NeedsUpdate:
				if (verbosity != cli::Verbosity::Quiet) {
					out << "needs update: " << displayPath << '\n';
				}
				break;
			case engine::FileStatus::Unchanged:
				if (verbosity == cli::Verbosity::Verbose) {
					out << "unchanged: " << displayPath << '\n';
				}
				break;
			case engine::FileStatus::SkippedExcluded:
			case engine::FileStatus::SkippedUnmatched:
			case engine::FileStatus::SkippedUnsupported:
			case engine::FileStatus::SkippedBinary:
			case engine::FileStatus::SkippedLfsPointer:
			case engine::FileStatus::SkippedEmpty:
			case engine::FileStatus::SkippedForeignLicense:
			case engine::FileStatus::SkippedSymlink:
				if (verbosity == cli::Verbosity::Verbose) {
					out << "skipped (" << engine::skipReasonLabel(report.status) << "): " << displayPath << '\n';
				}
				break;
			case engine::FileStatus::Error:
				err << "rightstamp: error (" << displayPath << "): " << util::sanitizeForDisplay(report.detail) << '\n';
				break;
		}
	}

	if (verbosity == cli::Verbosity::Verbose) {
		out << "summary: checked=" << summary.checked << " updated=" << summary.updated
		    << " needs_update=" << summary.needsUpdate << " unchanged=" << summary.unchanged
		    << " skipped=" << summary.skipped << " errors=" << summary.errors << '\n';
	}
}

std::optional<ExitCode> tryHandleImmediateCommand(const cli::CliOptions& opts, std::ostream& out, std::ostream& err) {
	switch (opts.command) {
		case cli::Command::Help:
			out << cli::usageText();
			return ExitCode::Ok;
		case cli::Command::Version:
			out << "rightstamp " << version() << '\n';
			return ExitCode::Ok;
		case cli::Command::SelfHelp:
			out << cli::selfUsageText();
			return ExitCode::Ok;
		case cli::Command::SelfUpdate: {
			const self::SelfUpdateOptions updateOpts{
			    .targetVersion = opts.targetVersion,
			    .checkOnly = opts.checkOnly,
			    .verbosity = opts.verbosity,
			    .internalElevatedWorker = opts.internalElevatedWorker,
			    .internalParentPid = opts.internalParentPid,
			    .internalStatusPipe = opts.internalStatusPipe,
			};
			const auto selfCode = self::runSelfUpdate(updateOpts, out, err);
			return selfCode == self::SelfExitCode::Ok ? ExitCode::Ok : ExitCode::Error;
		}
		case cli::Command::SelfUninstall: {
			const self::SelfUninstallOptions uninstallOpts{
			    .assumeYes = opts.assumeYes,
			    .verbosity = opts.verbosity,
			    .internalElevatedWorker = opts.internalElevatedWorker,
			    .internalUninstallHelper = opts.internalUninstallHelper,
			    .internalParentPid = opts.internalParentPid,
			    .internalStage1Pid = opts.internalStage1Pid,
			    .internalStatusPipe = opts.internalStatusPipe,
			    .internalTargetExe = opts.internalTargetExe,
			};
			const auto selfCode = self::runSelfUninstall(uninstallOpts, std::cin, out, err);
			return selfCode == self::SelfExitCode::Ok ? ExitCode::Ok : ExitCode::Error;
		}
		case cli::Command::Check:
		case cli::Command::Fix:
			return std::nullopt;
	}
	return std::nullopt;
}

} // namespace

ExitCode run(std::span<const std::string_view> args, std::ostream& out, std::ostream& err) {
	std::error_code ec;
	const std::filesystem::path cwd = std::filesystem::current_path(ec);
	if (ec) {
		err << "rightstamp: failed to determine current working directory: " << util::sanitizeForDisplay(ec.message())
		    << '\n';
		return ExitCode::Error;
	}
	return run(args, cwd, out, err, std::nullopt);
}

ExitCode run(std::span<const std::string_view> args, const std::filesystem::path& workingDir, std::ostream& out,
    std::ostream& err, std::optional<int> currentYearOverride) {
	auto parsed = cli::parseCliArgs(args);
	if (!parsed) {
		err << "rightstamp: " << util::sanitizeForDisplay(parsed.error()) << '\n';
		return ExitCode::Error;
	}

	const cli::CliOptions& opts = parsed.value();
	if (const auto immediate = tryHandleImmediateCommand(opts, out, err); immediate.has_value()) {
		return *immediate;
	}

	// Clean no-op for `rightstamp fix --` / `rightstamp check --` with zero explicit paths
	if (opts.hasPathSeparator && opts.paths.empty()) {
		return ExitCode::Ok;
	}

	auto discovered = config::discoverConfig(workingDir, opts.configPath);
	if (!discovered) {
		err << "rightstamp: " << util::sanitizeForDisplay(discovered.error()) << '\n';
		return ExitCode::Error;
	}

	auto loaded = config::loadConfigFromFile(discovered.value().configPath);
	if (!loaded) {
		err << "rightstamp: invalid configuration in '"
		    << util::sanitizeForDisplay(discovered.value().configPath.string()) << "':\n";
		for (const config::Diagnostic& diag : loaded.error()) {
			err << "  - " << util::sanitizeForDisplay(diag.format()) << '\n';
		}
		return ExitCode::Error;
	}

	const config::Config& cfg = loaded.value();
	const std::filesystem::path& repoRoot = discovered.value().rootDir;

	auto providerRes = git::GitCliHistoryProvider::create(repoRoot, cfg.git.followRenames);
	if (!providerRes) {
		err << "rightstamp: " << util::sanitizeForDisplay(providerRes.error()) << '\n';
		return ExitCode::Error;
	}
	auto& provider = *providerRes.value();

	// List repo files when running a full-repo scan or when directory expansion needs gitignore filtering.
	std::vector<std::string> repoFiles;
	const bool needsRepoFiles =
	    opts.paths.empty() || (cfg.git.respectGitignore && anyExplicitPathIsDirectory(workingDir, opts.paths));
	if (needsRepoFiles) {
		auto filesRes = provider.listRepositoryFiles(cfg.git.respectGitignore);
		if (!filesRes) {
			err << "rightstamp: " << util::sanitizeForDisplay(filesRes.error()) << '\n';
			return ExitCode::Error;
		}
		repoFiles = std::move(filesRes).value();
	}

	engine::PipelineOptions pipeOpts;
	pipeOpts.repoRoot = repoRoot;
	pipeOpts.workingDir = workingDir;
	if (opts.command == cli::Command::Check) {
		pipeOpts.mode = engine::RunMode::Check;
	} else {
		pipeOpts.mode = opts.dryRun ? engine::RunMode::FixDryRun : engine::RunMode::Fix;
	}
	pipeOpts.allowShallow = opts.allowShallow;
	pipeOpts.hasExplicitSeparator = opts.hasPathSeparator;
	pipeOpts.explicitPaths = opts.paths;
	pipeOpts.currentYearOverride = currentYearOverride;

	auto summaryRes = engine::runPipeline(cfg, provider, pipeOpts, repoFiles);
	if (!summaryRes) {
		err << "rightstamp: " << util::sanitizeForDisplay(summaryRes.error()) << '\n';
		return ExitCode::Error;
	}

	const engine::PipelineSummary& summary = summaryRes.value();
	printReports(summary, opts.verbosity, out, err);

	if (summary.errors > 0) {
		return ExitCode::Error;
	}
	if (summary.needsUpdate > 0) {
		return ExitCode::ChangesNeeded;
	}
	return ExitCode::Ok;
}

} // namespace rightstamp
