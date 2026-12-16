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

#include "util/regexPattern.hpp"

#include <memory>
#include <re2/re2.h>
#include <string>
#include <string_view>
#include <utility>

namespace rightstamp::util {

RegexPattern::RegexPattern(std::string rawPatternText, std::shared_ptr<const re2::RE2> compiledRegex)
    : raw(std::move(rawPatternText)), regex(std::move(compiledRegex)) {}

Result<RegexPattern, std::string> RegexPattern::compile(std::string_view pattern) {
	if (pattern.empty()) {
		return Result<RegexPattern, std::string>::err("regex pattern cannot be empty");
	}

	re2::RE2::Options options;
	options.set_log_errors(false);

	auto compiled = std::make_shared<re2::RE2>(pattern, options);
	if (!compiled->ok()) {
		return Result<RegexPattern, std::string>::err(
		    "invalid regex '" + std::string{pattern} + "': " + compiled->error());
	}

	return Result<RegexPattern, std::string>::ok(RegexPattern{std::string{pattern}, std::move(compiled)});
}

bool RegexPattern::matches(std::string_view text) const {
	return re2::RE2::PartialMatch(text, *regex);
}

} // namespace rightstamp::util
