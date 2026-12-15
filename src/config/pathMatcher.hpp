#pragma once

#include "util/result.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace re2 {
class RE2;
} // namespace re2

namespace rightstamp::config {

enum class PatternKind {
	Glob,
	Regex,
};

/// Normalises a repository-relative path to POSIX '/' separators, strips leading
/// '/' or './', collapses redundant slashes, and preserves exact case.
[[nodiscard]] std::string normalizeRepoPath(std::string_view path);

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
