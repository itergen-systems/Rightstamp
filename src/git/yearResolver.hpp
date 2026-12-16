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

#include "git/historyProvider.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rightstamp::git {

enum class YearMode : std::uint8_t {
	/// Clean tracked files use lastCommitYear so CI stays stable across calendar years.
	CheckOrClean,
	/// Clean tracked files use currentYear when fix mode actually modifies the file
	/// (e.g. initial migration), so committing the change matches CI immediately.
	ForceCurrentOnWrite,
};

struct YearRange {
	int startYear = 0;
	int endYear = 0;
};

/// Returns the current local calendar year from the system clock.
[[nodiscard]] int systemCurrentYear();

/// Computes the copyright startYear and endYear from file history, injected currentYear, and mode.
[[nodiscard]] YearRange resolveYears(
    const FileHistory& history, int currentYear, YearMode mode = YearMode::CheckOrClean);

/// Computes the effective deduplicated chronological author list, appending currentUserName
/// for untracked or locally modified files when not already present.
[[nodiscard]] std::vector<std::string> resolveAuthors(
    const FileHistory& history, const std::optional<std::string>& currentUserName);

} // namespace rightstamp::git
