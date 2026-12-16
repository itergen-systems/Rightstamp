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
	return std::any_of(matchers.begin(), matchers.end(), [normalizedPath](const PathMatcher& matcher) {
		return matcher.matchesNormalized(normalizedPath);
	});
}

} // namespace

ScopeMatch ScopeResolver::resolve(std::string_view repoRelativePath) const {
	const std::string normalized = normalizeRepoPath(repoRelativePath);
	if (isImplicitlyExcluded(normalized)) {
		return ScopeMatch{ScopeOutcome::ExcludedImplicit, nullptr, 0};
	}

	if (anyMatches(config->excludes, normalized)) {
		return ScopeMatch{ScopeOutcome::ExcludedGlobal, nullptr, 0};
	}

	for (std::size_t i = 0; i < config->licenses.size(); ++i) {
		const LicenseRule& rule = config->licenses[i];
		if (anyMatches(rule.includes, normalized) && !anyMatches(rule.excludes, normalized)) {
			return ScopeMatch{ScopeOutcome::Matched, &rule, i};
		}
	}

	return ScopeMatch{ScopeOutcome::Unmatched, nullptr, 0};
}

PropertyMap ScopeResolver::effectiveProps(const LicenseRule& license) const {
	PropertyMap merged = config->props;
	for (const auto& [key, val] : license.props) {
		merged.insert_or_assign(key, val);
	}
	return merged;
}

} // namespace rightstamp::config
