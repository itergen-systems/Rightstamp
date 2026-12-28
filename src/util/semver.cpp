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

#include "util/semver.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace rightstamp::util {

namespace {

std::optional<int> parseStrictVersionComponent(std::string_view part) {
	if (part.empty()) {
		return std::nullopt;
	}
	if (part.size() > 1 && part[0] == '0') {
		return std::nullopt;
	}
	int value = 0;
	for (const char ch : part) {
		if (ch < '0' || ch > '9') {
			return std::nullopt;
		}
		if (value > 100000000) {
			return std::nullopt;
		}
		value = (value * 10) + static_cast<int>(ch - '0');
	}
	return value;
}

} // namespace

std::string SemVer::toString() const {
	return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

std::optional<SemVer> parseStrictSemVer(std::string_view raw) {
	const std::size_t firstDot = raw.find('.');
	if (firstDot == std::string_view::npos) {
		return std::nullopt;
	}
	const std::size_t secondDot = raw.find('.', firstDot + 1);
	if (secondDot == std::string_view::npos) {
		return std::nullopt;
	}
	if (raw.find('.', secondDot + 1) != std::string_view::npos) {
		return std::nullopt;
	}

	const auto major = parseStrictVersionComponent(raw.substr(0, firstDot));
	const auto minor = parseStrictVersionComponent(raw.substr(firstDot + 1, secondDot - firstDot - 1));
	const auto patch = parseStrictVersionComponent(raw.substr(secondDot + 1));
	if (!major.has_value() || !minor.has_value() || !patch.has_value()) {
		return std::nullopt;
	}
	return SemVer{.major = *major, .minor = *minor, .patch = *patch};
}

std::optional<SemVer> parseStableVersionArg(std::string_view raw) {
	if (raw.starts_with('v') || raw.starts_with('V')) {
		raw.remove_prefix(1);
	}
	return parseStrictSemVer(raw);
}

std::optional<SemVer> extractSemVerCore(std::string_view versionString) {
	std::string_view corePart = versionString;
	if (corePart.starts_with('v')) {
		corePart.remove_prefix(1);
	}
	const std::size_t suffixPos = corePart.find_first_of("-+");
	if (suffixPos != std::string_view::npos) {
		corePart = corePart.substr(0, suffixPos);
	}
	return parseStrictSemVer(corePart);
}

bool hasVersionSuffix(std::string_view versionString) {
	return versionString.find_first_of("-+") != std::string_view::npos;
}

} // namespace rightstamp::util
