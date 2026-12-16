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

#include "util/result.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace re2 {
class RE2;
} // namespace re2

namespace rightstamp::util {

class RegexPattern {
  public:
	[[nodiscard]] static Result<RegexPattern, std::string> compile(std::string_view pattern);

	[[nodiscard]] bool matches(std::string_view text) const;

	[[nodiscard]] std::string_view rawPattern() const noexcept {
		return raw;
	}

  private:
	RegexPattern(std::string rawPatternText, std::shared_ptr<const re2::RE2> compiledRegex);

	std::string raw;
	std::shared_ptr<const re2::RE2> regex;
};

} // namespace rightstamp::util
