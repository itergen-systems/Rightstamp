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

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>
#include <vector>

using rightstamp::cli::Command;
using rightstamp::cli::parseCliArgs;
using rightstamp::cli::usageText;
using rightstamp::cli::Verbosity;

TEST_CASE("parseCliArgs parses commands, flags, and path separator", "[cli]") {
	SECTION("empty arguments return Help") {
		const auto res = parseCliArgs({});
		REQUIRE(res.hasValue());
		REQUIRE(res.value().command == Command::Help);
		REQUIRE_FALSE(usageText().empty());
	}

	SECTION("help and version flags short-circuit cleanly") {
		const std::array<std::string_view, 1> verArgs{"--version"};
		const auto ver = parseCliArgs(verArgs);
		REQUIRE(ver.hasValue());
		REQUIRE(ver.value().command == Command::Version);

		const std::array<std::string_view, 2> subHelp{"check", "--help"};
		const auto help = parseCliArgs(subHelp);
		REQUIRE(help.hasValue());
		REQUIRE(help.value().command == Command::Help);
	}

	SECTION("fix command with options and explicit -- path separator") {
		const std::array<std::string_view, 7> args{
		    "fix", "--config=custom.toml", "--dry-run", "--allow-shallow", "-v", "--", "-leading-dash.cpp"};
		const auto res = parseCliArgs(args);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().command == Command::Fix);
		REQUIRE(res.value().configPath == "custom.toml");
		REQUIRE(res.value().dryRun);
		REQUIRE(res.value().allowShallow);
		REQUIRE(res.value().verbosity == Verbosity::Verbose);
		REQUIRE(res.value().hasPathSeparator);
		REQUIRE(res.value().paths == std::vector<std::string>{"-leading-dash.cpp"});
	}

	SECTION("flags before subcommand and empty trailing -- are supported") {
		const std::array<std::string_view, 4> args{"-q", "-c", "my.toml", "check"};
		const auto res = parseCliArgs(args);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().command == Command::Check);
		REQUIRE(res.value().verbosity == Verbosity::Quiet);
		REQUIRE(res.value().configPath == "my.toml");
		REQUIRE_FALSE(res.value().hasPathSeparator);
		REQUIRE(res.value().paths.empty());

		const std::array<std::string_view, 2> emptySep{"fix", "--"};
		const auto sepRes = parseCliArgs(emptySep);
		REQUIRE(sepRes.hasValue());
		REQUIRE(sepRes.value().command == Command::Fix);
		REQUIRE(sepRes.value().hasPathSeparator);
		REQUIRE(sepRes.value().paths.empty());
	}
}

TEST_CASE("parseCliArgs rejects invalid options and conflicting flags", "[cli]") {
	SECTION("unknown option or command fails") {
		const std::array<std::string_view, 1> badOpt{"--nope"};
		REQUIRE_FALSE(parseCliArgs(badOpt).hasValue());

		const std::array<std::string_view, 1> badCmd{"format"};
		REQUIRE_FALSE(parseCliArgs(badCmd).hasValue());
	}

	SECTION("missing subcommand fails when only flags given") {
		const std::array<std::string_view, 1> onlyFlag{"--verbose"};
		REQUIRE_FALSE(parseCliArgs(onlyFlag).hasValue());
	}

	SECTION("conflicting --quiet and --verbose fails") {
		const std::array<std::string_view, 3> conflict{"check", "-q", "-v"};
		REQUIRE_FALSE(parseCliArgs(conflict).hasValue());
	}

	SECTION("--dry-run on check fails") {
		const std::array<std::string_view, 2> badDry{"check", "--dry-run"};
		REQUIRE_FALSE(parseCliArgs(badDry).hasValue());
	}

	SECTION("missing config value fails") {
		const std::array<std::string_view, 2> missingVal{"check", "-c"};
		REQUIRE_FALSE(parseCliArgs(missingVal).hasValue());

		const std::array<std::string_view, 2> emptyEq{"check", "--config="};
		REQUIRE_FALSE(parseCliArgs(emptyEq).hasValue());
	}
}
