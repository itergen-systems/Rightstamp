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
