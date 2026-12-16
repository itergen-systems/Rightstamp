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

#include "git/yearResolver.hpp"

#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <string>
#include <vector>

using rightstamp::git::FileHistory;
using rightstamp::git::resolveAuthors;
using rightstamp::git::resolveYears;
using rightstamp::git::YearMode;

TEST_CASE("resolveYears handles single years, ranges, dirty edits, CI stability, and migrations", "[git][years]") {
	SECTION("new untracked file gets current year for both start and end") {
		const FileHistory untracked{std::nullopt, std::nullopt, {}, true};
		const auto range = resolveYears(untracked, 2026, YearMode::CheckOrClean);
		REQUIRE(range.startYear == 2026);
		REQUIRE(range.endYear == 2026);
	}

	SECTION("tracked file edited and staged today gets first-current with no commit lag") {
		const FileHistory staged{2023, 2025, {"Alice"}, true};
		const auto range = resolveYears(staged, 2026, YearMode::CheckOrClean);
		REQUIRE(range.startYear == 2023);
		REQUIRE(range.endYear == 2026);
	}

	SECTION("clean tracked file in CI stays stable across future calendar years") {
		const FileHistory clean{2023, 2025, {"Alice"}, false};
		const auto in2026 = resolveYears(clean, 2026, YearMode::CheckOrClean);
		REQUIRE(in2026.startYear == 2023);
		REQUIRE(in2026.endYear == 2025);

		const auto in2028 = resolveYears(clean, 2028, YearMode::CheckOrClean);
		REQUIRE(in2028.startYear == 2023);
		REQUIRE(in2028.endYear == 2025);
	}

	SECTION("clean tracked file written during migration bumps endYear to currentYear") {
		const FileHistory clean{2023, 2024, {"Alice"}, false};
		const auto migrated = resolveYears(clean, 2026, YearMode::ForceCurrentOnWrite);
		REQUIRE(migrated.startYear == 2023);
		REQUIRE(migrated.endYear == 2026);
	}

	SECTION("same first and end year produces equal startYear and endYear") {
		const FileHistory sameYear{2026, 2026, {"Alice"}, false};
		const auto range = resolveYears(sameYear, 2026, YearMode::CheckOrClean);
		REQUIRE(range.startYear == 2026);
		REQUIRE(range.endYear == 2026);
	}

	SECTION("clamps endYear >= startYear if clock is behind backdated commit") {
		const FileHistory future{2027, 2027, {"Alice"}, true};
		const auto range = resolveYears(future, 2026, YearMode::CheckOrClean);
		REQUIRE(range.startYear == 2027);
		REQUIRE(range.endYear == 2027);
	}
}

TEST_CASE("resolveAuthors preserves chronological order, deduplicates, and includes current user on local edits",
    "[git][years]") {
	SECTION("clean tracked file keeps only committed authors") {
		const FileHistory clean{2023, 2025, {"Alice", "Bob", "Alice"}, false};
		REQUIRE(resolveAuthors(clean, std::string{"Charlie"}) == std::vector<std::string>{"Alice", "Bob"});
	}

	SECTION("dirty tracked file appends current user if not already present") {
		const FileHistory dirty{2023, 2025, {"Alice", "Bob"}, true};
		REQUIRE(resolveAuthors(dirty, std::string{"Charlie"}) == std::vector<std::string>{"Alice", "Bob", "Charlie"});
		REQUIRE(resolveAuthors(dirty, std::string{"Alice"}) == std::vector<std::string>{"Alice", "Bob"});
	}

	SECTION("untracked file includes current user") {
		const FileHistory untracked{std::nullopt, std::nullopt, {}, true};
		REQUIRE(resolveAuthors(untracked, std::string{"Sam"}) == std::vector<std::string>{"Sam"});
		REQUIRE(resolveAuthors(untracked, std::nullopt).empty());
	}
}
