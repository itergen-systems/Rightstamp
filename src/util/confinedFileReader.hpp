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

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace rightstamp::util {

struct ConfinedFile {
	std::filesystem::path resolvedPath;
	std::string content;
};

/// Validates that relativePath is a safe relative path referring to a file confined under a base directory.
/// Redundant intra-directory ".." segments are permitted provided traversal never escapes depth 0.
/// Returns std::nullopt when valid, or a diagnostic message on failure.
[[nodiscard]] std::optional<std::string> validateConfinedRelativePath(std::string_view relativePath);

/// Opens and reads a regular text file strictly confined under baseDir without following symlinks
/// (or name-surrogate reparse points on Windows) in any traversed path component below baseDir.
/// Symlinks in ancestor directories above baseDir are permitted when canonicalising baseDir.
[[nodiscard]] Result<ConfinedFile, std::string> readConfinedTextFile(
    const std::filesystem::path& baseDir, std::string_view relativePath);

/// Opens and reads a regular file without blocking on FIFOs or non-disk device nodes.
/// When followSymlinks is false, symbolic links (and name-surrogate reparse points on Windows)
/// at the leaf path are rejected.
[[nodiscard]] Result<std::string, std::string> readRegularFile(const std::filesystem::path& path, bool followSymlinks);

} // namespace rightstamp::util
