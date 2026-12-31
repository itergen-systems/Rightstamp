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

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rightstamp::util {

struct ProcessOutput {
	int exitCode = -1;
	std::string stdoutData;
	std::string stderrData;
};

struct ProcessRequest {
	std::vector<std::string> args;
	std::filesystem::path workingDirectory;
	std::vector<std::pair<std::string, std::string>> envOverrides;
	std::optional<std::string> stdinData = std::nullopt;
};

/// Executes a process directly (without invoking a shell), capturing stdout, stderr,
/// and exit code. When `request.stdinData` is set, its bytes are piped to the child's
/// stdin followed by EOF; otherwise stdin is redirected to the null device. Returns an
/// error only if the process could not be spawned.
[[nodiscard]] Result<ProcessOutput, std::string> runProcess(const ProcessRequest& request);

/// Executes a process directly, inheriting the parent's stdin/stdout/stderr (for interactive
/// prompts such as sudo). Returns the child exit code or an error if spawning failed.
[[nodiscard]] Result<int, std::string> runInteractiveProcess(const ProcessRequest& request);

/// Spawns a detached background process without waiting for it to exit.
[[nodiscard]] Result<void, std::string> spawnDetachedProcess(const ProcessRequest& request);

#ifdef _WIN32
/// Launches an executable elevated via Windows UAC (`runas`). When `waitForExit` is true,
/// waits for the elevated process to finish and returns its exit code; otherwise returns 0
/// as soon as elevation succeeds.
[[nodiscard]] Result<int, std::string> runElevatedWindowsProcess(
    const std::filesystem::path& executablePath, const std::vector<std::string>& args, bool waitForExit);
#endif

} // namespace rightstamp::util
