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

#include "config/pathMatcher.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::config {

namespace {

bool isImplicitlyExcluded(std::string_view normalizedPath) {
	if (normalizedPath.empty()) {
		return true;
	}
	return normalizedPath == ".git" || normalizedPath.starts_with(".git/");
}

bool anyMatches(const std::vector<PathMatcher>& matchers, std::string_view normalizedPath) {
	return std::ranges::any_of(
	    matchers, [normalizedPath](const PathMatcher& matcher) { return matcher.matchesNormalized(normalizedPath); });
}

} // namespace

ScopeMatch ScopeResolver::resolve(std::string_view repoRelativePath) const {
	const std::string normalized = normalizeRepoPath(repoRelativePath);
	if (isImplicitlyExcluded(normalized)) {
		return ScopeMatch{.outcome = ScopeOutcome::ExcludedImplicit, .license = nullptr, .licenseIndex = 0};
	}

	if (anyMatches(config->excludes, normalized)) {
		return ScopeMatch{.outcome = ScopeOutcome::ExcludedGlobal, .license = nullptr, .licenseIndex = 0};
	}

	for (std::size_t i = 0; i < config->licenses.size(); ++i) {
		const LicenseRule& rule = config->licenses[i];
		if (anyMatches(rule.includes, normalized) && !anyMatches(rule.excludes, normalized)) {
			return ScopeMatch{.outcome = ScopeOutcome::Matched, .license = &rule, .licenseIndex = i};
		}
	}

	return ScopeMatch{.outcome = ScopeOutcome::Unmatched, .license = nullptr, .licenseIndex = 0};
}

PropertyMap ScopeResolver::effectiveProps(const LicenseRule& license) const {
	PropertyMap merged = config->props;
	for (const auto& [key, val] : license.props) {
		merged.insert_or_assign(key, val);
	}
	return merged;
}

} // namespace rightstamp::config
