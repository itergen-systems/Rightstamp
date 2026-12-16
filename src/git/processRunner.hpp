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
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rightstamp::git {

struct ProcessOutput {
	int exitCode = -1;
	std::string stdoutData;
	std::string stderrData;
};

struct ProcessRequest {
	std::vector<std::string> args;
	std::filesystem::path workingDirectory;
	std::vector<std::pair<std::string, std::string>> envOverrides;
};

/// Executes a process directly (without invoking a shell), capturing stdout, stderr,
/// and exit code. Returns an error only if the process could not be spawned.
[[nodiscard]] util::Result<ProcessOutput, std::string> runProcess(const ProcessRequest& request);

} // namespace rightstamp::git
