#pragma once

#include "util/result.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace rightstamp::engine {

/// Atomically writes content to targetPath via a same-directory temporary file
/// and atomic rename/replace, preserving file permissions where supported.
[[nodiscard]] util::Result<bool, std::string> atomicWriteFile(const std::filesystem::path& targetPath,
                                                              std::string_view content);

} // namespace rightstamp::engine
