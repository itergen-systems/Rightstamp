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
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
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
