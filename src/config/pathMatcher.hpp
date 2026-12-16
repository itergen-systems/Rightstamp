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

#include "util/pathUtil.hpp"
#include "util/result.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace re2 {
class RE2;
} // namespace re2

namespace rightstamp::config {

enum class PatternKind : std::uint8_t {
	Glob,
	Regex,
};

using util::normalizeRepoPath;

class PathMatcher {
  public:
	[[nodiscard]] static util::Result<PathMatcher, std::string> compile(std::string_view pattern);

	/// Matches against a path (normalises the input before matching).
	[[nodiscard]] bool matches(std::string_view path) const;

	/// Matches against a path that has already been normalised via normalizeRepoPath().
	[[nodiscard]] bool matchesNormalized(std::string_view normalizedPath) const;

	[[nodiscard]] std::string_view rawPattern() const noexcept {
		return raw;
	}

	[[nodiscard]] PatternKind kind() const noexcept {
		return patternKind;
	}

  private:
	PathMatcher(std::string rawPatternText, PatternKind kindValue, std::shared_ptr<const re2::RE2> compiledRegex);

	std::string raw;
	PatternKind patternKind = PatternKind::Glob;
	std::shared_ptr<const re2::RE2> regex;
};

} // namespace rightstamp::config
