#pragma once

#include <string>
#include <string_view>

namespace rightstamp::util {

/// Normalises a repository-relative path to POSIX '/' separators, strips leading
/// '/' or './', collapses redundant slashes, and preserves exact case.
[[nodiscard]] std::string normalizeRepoPath(std::string_view path);

} // namespace rightstamp::util
