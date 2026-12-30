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

#include <cstddef>
#include <string_view>

namespace rightstamp::document {

struct PreambleSpan {
	std::size_t startOffset = 0;
	std::size_t endOffset = 0;
	bool hasPhpOpenTag = false;
	bool hasXmlDeclaration = false;

	[[nodiscard]] bool hasPreamble() const noexcept {
		return endOffset > startOffset;
	}
};

struct PreambleOptions {
	bool dockerDirectives = false;
};

/// Returns true if repoRelativePath is named like a Dockerfile or Containerfile
/// (`Dockerfile`, `Containerfile`, `*.dockerfile`, `*.containerfile`, `Dockerfile.*`, `Containerfile.*`).
[[nodiscard]] bool isDockerfilePath(std::string_view repoRelativePath) noexcept;

/// Scans consecutive leading file preambles starting at startOffset (typically 0, or 3
/// after a UTF-8 BOM). Supports shebangs (`#!`), `<?php`, `<?xml ... ?>`, `<!DOCTYPE ...>`,
/// PEP 263 Python encoding comments, Go `//go:build` / `// +build` constraints, and
/// (when `options.dockerDirectives` is true) leading BuildKit Docker parser directives.
/// Returns endOffset pointing immediately after the last byte of the last preamble line
/// (excluding its trailing newline).
[[nodiscard]] PreambleSpan scanPreamble(
    std::string_view text, std::size_t startOffset = 0, PreambleOptions options = {});

} // namespace rightstamp::document
