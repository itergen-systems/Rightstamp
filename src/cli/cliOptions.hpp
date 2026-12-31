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
	SelfHelp,
	SelfUpdate,
	SelfUninstall,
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
	bool checkOnly = false;
	bool assumeYes = false;
	std::optional<std::string> targetVersion;
	Verbosity verbosity = Verbosity::Normal;
	bool hasPathSeparator = false;
	std::vector<std::string> paths;
	bool internalElevatedWorker = false;
	bool internalUninstallHelper = false;
	std::optional<std::uint32_t> internalParentPid;
	std::optional<std::uint32_t> internalStage1Pid;
	std::optional<std::string> internalStatusPipe;
	std::optional<std::filesystem::path> internalTargetExe;
};

} // namespace rightstamp::cli
