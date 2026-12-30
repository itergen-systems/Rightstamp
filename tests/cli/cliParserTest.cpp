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
using rightstamp::cli::selfUsageText;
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

TEST_CASE("parseCliArgs parses self update and self uninstall commands", "[cli]") {
	SECTION("bare self and self --help return SelfHelp") {
		const std::array<std::string_view, 1> bare{"self"};
		const auto bareRes = parseCliArgs(bare);
		REQUIRE(bareRes.hasValue());
		REQUIRE(bareRes.value().command == Command::SelfHelp);
		REQUIRE_FALSE(selfUsageText().empty());

		const std::array<std::string_view, 2> helpArgs{"self", "--help"};
		const auto helpRes = parseCliArgs(helpArgs);
		REQUIRE(helpRes.hasValue());
		REQUIRE(helpRes.value().command == Command::SelfHelp);

		const std::array<std::string_view, 3> subHelp{"self", "update", "-h"};
		const auto subHelpRes = parseCliArgs(subHelp);
		REQUIRE(subHelpRes.hasValue());
		REQUIRE(subHelpRes.value().command == Command::SelfHelp);
	}

	SECTION("self update with default, positional version, and --check") {
		const std::array<std::string_view, 2> basic{"self", "update"};
		const auto basicRes = parseCliArgs(basic);
		REQUIRE(basicRes.hasValue());
		REQUIRE(basicRes.value().command == Command::SelfUpdate);
		REQUIRE_FALSE(basicRes.value().checkOnly);
		REQUIRE_FALSE(basicRes.value().targetVersion.has_value());

		const std::array<std::string_view, 4> pinned{"self", "update", "0.2.0", "-v"};
		const auto pinnedRes = parseCliArgs(pinned);
		REQUIRE(pinnedRes.hasValue());
		REQUIRE(pinnedRes.value().command == Command::SelfUpdate);
		REQUIRE(pinnedRes.value().targetVersion == "0.2.0");
		REQUIRE(pinnedRes.value().verbosity == Verbosity::Verbose);

		const std::array<std::string_view, 4> checkArgs{"self", "update", "--check", "-q"};
		const auto checkRes = parseCliArgs(checkArgs);
		REQUIRE(checkRes.hasValue());
		REQUIRE(checkRes.value().command == Command::SelfUpdate);
		REQUIRE(checkRes.value().checkOnly);
		REQUIRE(checkRes.value().verbosity == Verbosity::Quiet);
	}

	SECTION("self uninstall with and without --yes") {
		const std::array<std::string_view, 2> basic{"self", "uninstall"};
		const auto basicRes = parseCliArgs(basic);
		REQUIRE(basicRes.hasValue());
		REQUIRE(basicRes.value().command == Command::SelfUninstall);
		REQUIRE_FALSE(basicRes.value().assumeYes);

		const std::array<std::string_view, 3> yesArgs{"self", "uninstall", "-y"};
		const auto yesRes = parseCliArgs(yesArgs);
		REQUIRE(yesRes.hasValue());
		REQUIRE(yesRes.value().command == Command::SelfUninstall);
		REQUIRE(yesRes.value().assumeYes);
	}

	SECTION("invalid self subcommands and flag combinations fail") {
		const std::array<std::string_view, 2> unknownSub{"self", "doctor"};
		REQUIRE_FALSE(parseCliArgs(unknownSub).hasValue());

		const std::array<std::string_view, 4> checkWithVersion{"self", "update", "--check", "0.2.0"};
		REQUIRE_FALSE(parseCliArgs(checkWithVersion).hasValue());

		const std::array<std::string_view, 4> extraArg{"self", "update", "0.2.0", "0.3.0"};
		REQUIRE_FALSE(parseCliArgs(extraArg).hasValue());

		const std::array<std::string_view, 3> uninstallExtraArg{"self", "uninstall", "0.2.0"};
		REQUIRE_FALSE(parseCliArgs(uninstallExtraArg).hasValue());

		const std::array<std::string_view, 3> yesOnUpdate{"self", "update", "--yes"};
		REQUIRE_FALSE(parseCliArgs(yesOnUpdate).hasValue());

		const std::array<std::string_view, 3> checkOnUninstall{"self", "uninstall", "--check"};
		REQUIRE_FALSE(parseCliArgs(checkOnUninstall).hasValue());

		const std::array<std::string_view, 4> configOnSelf{"self", "update", "-c", "rightstamp.toml"};
		REQUIRE_FALSE(parseCliArgs(configOnSelf).hasValue());

		const std::array<std::string_view, 3> dryRunOnSelf{"self", "update", "--dry-run"};
		REQUIRE_FALSE(parseCliArgs(dryRunOnSelf).hasValue());

		const std::array<std::string_view, 2> checkFlagOnCheck{"check", "--check"};
		REQUIRE_FALSE(parseCliArgs(checkFlagOnCheck).hasValue());

		const std::array<std::string_view, 2> yesOnFix{"fix", "--yes"};
		REQUIRE_FALSE(parseCliArgs(yesOnFix).hasValue());
	}
}
