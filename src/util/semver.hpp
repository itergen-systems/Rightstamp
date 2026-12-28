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

#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace rightstamp::util {

struct SemVer {
	int major = 0;
	int minor = 0;
	int patch = 0;

	[[nodiscard]] constexpr auto operator<=>(const SemVer&) const noexcept = default;
	[[nodiscard]] std::string toString() const;
};

/// Parses a strict stable SemVer string in `X.Y.Z` format (no leading `v`, no suffix).
[[nodiscard]] std::optional<SemVer> parseStrictSemVer(std::string_view raw);

/// Parses a stable SemVer version argument, accepting an optional leading `v` (e.g. `0.2.0` or `v0.2.0`).
[[nodiscard]] std::optional<SemVer> parseStableVersionArg(std::string_view raw);

/// Extracts the `X.Y.Z` core from a running version string (allowing optional leading `v` and `-...` / `+...` suffix).
[[nodiscard]] std::optional<SemVer> extractSemVerCore(std::string_view versionString);

/// Returns true if the version string contains a prerelease (`-`) or build metadata (`+`) suffix.
[[nodiscard]] bool hasVersionSuffix(std::string_view versionString);

} // namespace rightstamp::util
