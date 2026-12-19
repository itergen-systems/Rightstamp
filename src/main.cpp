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

#include <cstddef>
#include <exception>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

#ifdef _WIN32
/// Paths are printed as UTF-8 (see res/rightstamp.manifest). A console shows them correctly only
/// if its output code page is UTF-8 too, so it is switched for the run and put back afterwards:
/// the setting belongs to the console, not to this process, and would otherwise outlive it.
class ConsoleUtf8Guard {
  public:
	ConsoleUtf8Guard() noexcept : previous(GetConsoleOutputCP()) {
		if (previous != 0 && previous != CP_UTF8) {
			changed = SetConsoleOutputCP(CP_UTF8) != 0;
		}
	}

	~ConsoleUtf8Guard() {
		if (changed) {
			SetConsoleOutputCP(previous);
		}
	}

	ConsoleUtf8Guard(const ConsoleUtf8Guard&) = delete;
	ConsoleUtf8Guard& operator=(const ConsoleUtf8Guard&) = delete;
	ConsoleUtf8Guard(ConsoleUtf8Guard&&) = delete;
	ConsoleUtf8Guard& operator=(ConsoleUtf8Guard&&) = delete;

  private:
	UINT previous = 0;
	bool changed = false;
};
#endif

int runMain(int argc, char** argv) {
	const std::size_t count = argc > 0 ? static_cast<std::size_t>(argc) : std::size_t{0};
	const std::span<char*> rawArgs(argv, count);

	std::vector<std::string_view> args;
	if (rawArgs.size() > 1) {
		args.reserve(rawArgs.size() - 1);
		for (const char* arg : rawArgs.subspan(1)) {
			args.emplace_back(arg);
		}
	}

	return static_cast<int>(rightstamp::run(args, std::cout, std::cerr));
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
	const ConsoleUtf8Guard consoleGuard;
#endif

	// Nothing may escape as an unhandled exception: that ends the process with a crash code and
	// no message, which a hook or CI step cannot tell apart from a broken installation.
	try {
		return runMain(argc, argv);
	} catch (const std::exception& ex) {
		std::cerr << "rightstamp: unexpected error: " << ex.what() << '\n';
	} catch (...) {
		std::cerr << "rightstamp: unexpected error\n";
	}
	return static_cast<int>(rightstamp::ExitCode::Error);
}
