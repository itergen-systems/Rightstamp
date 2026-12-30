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

#include "config/scopeResolver.hpp"

#include "config/configLoader.hpp"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>
#include <variant>

using rightstamp::config::loadConfigFromString;
using rightstamp::config::ScopeOutcome;
using rightstamp::config::ScopeResolver;

TEST_CASE("ScopeResolver applies implicit, global, and first-match-wins precedence", "[config][scopeResolver]") {
	constexpr std::string_view tomlText = R"toml(
excludes = ["vendor/**", "regex:\\.pb\\.cc$"]

[props]
owner = "Itergen Systems Ltd."
license_id = "Proprietary"

[[license]]
name = "oss-module"
includes = ["modules/oss/**"]
excludes = ["modules/oss/generated/**"]
text = "MIT"

[license.props]
license_id = "MIT"
extra = "bundled"

[[license]]
name = "proprietary"
includes = ["src/**/*.{cpp,hpp}", "modules/**"]
excludes = ["src/third_party/**"]
text = "Proprietary"
)toml";

	const auto loaded = loadConfigFromString(tomlText);
	REQUIRE(loaded.hasValue());

	const ScopeResolver resolver{loaded.value()};

	SECTION(".git paths are always excluded implicitly") {
		REQUIRE(resolver.resolve(".git").outcome == ScopeOutcome::ExcludedImplicit);
		REQUIRE(resolver.resolve(".git/config").outcome == ScopeOutcome::ExcludedImplicit);
		REQUIRE(resolver.resolve(".git\\hooks\\pre-commit").outcome == ScopeOutcome::ExcludedImplicit);
		REQUIRE(resolver.resolve("").outcome == ScopeOutcome::ExcludedImplicit);
	}

	SECTION("global excludes override every license block") {
		REQUIRE(resolver.resolve("vendor/foo/bar.cpp").outcome == ScopeOutcome::ExcludedGlobal);
		REQUIRE(resolver.resolve("modules/oss/schema.pb.cc").outcome == ScopeOutcome::ExcludedGlobal);
	}

	SECTION("first matching license block wins") {
		const auto ossMatch = resolver.resolve("modules/oss/lib.cpp");
		REQUIRE(ossMatch.isMatched());
		REQUIRE(ossMatch.license->name == "oss-module");
		REQUIRE(ossMatch.licenseIndex == 0);
	}

	SECTION("a file excluded by an earlier license can still match a later license") {
		const auto fallback = resolver.resolve("modules/oss/generated/table.cpp");
		REQUIRE(fallback.isMatched());
		REQUIRE(fallback.license->name == "proprietary");
		REQUIRE(fallback.licenseIndex == 1);
	}

	SECTION("normalises Windows separators and preserves case sensitivity") {
		const auto winMatch = resolver.resolve("src\\config\\loader.cpp");
		REQUIRE(winMatch.isMatched());
		REQUIRE(winMatch.license->name == "proprietary");

		REQUIRE(resolver.resolve("SRC/config/loader.cpp").outcome == ScopeOutcome::Unmatched);
	}

	SECTION("files not matching any rule or excluded by the only matching rule are unmatched") {
		REQUIRE(resolver.resolve("src/third_party/zlib.cpp").outcome == ScopeOutcome::Unmatched);
		REQUIRE(resolver.resolve("README.md").outcome == ScopeOutcome::Unmatched);
	}

	SECTION("effectiveProps merges license props over global props") {
		const auto ossMatch = resolver.resolve("modules/oss/lib.cpp");
		REQUIRE(ossMatch.isMatched());

		const auto merged = resolver.effectiveProps(*ossMatch.license);
		REQUIRE(std::get<std::string>(merged.at("owner")) == "Itergen Systems Ltd.");
		REQUIRE(std::get<std::string>(merged.at("license_id")) == "MIT");
		REQUIRE(std::get<std::string>(merged.at("extra")) == "bundled");
	}
}
