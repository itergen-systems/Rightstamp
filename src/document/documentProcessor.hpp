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

#include "document/preamble.hpp"
#include "style/styleRegistry.hpp"
#include "util/regexPattern.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rightstamp::document {

enum class DocumentStatus : std::uint8_t {
	Unchanged,
	Updated,
	SkippedBinary,
	SkippedLfsPointer,
	SkippedEmpty,
	SkippedUnsupported,
	SkippedForeignLicense,
};

struct ProcessRequest {
	std::string_view content;
	std::optional<style::ResolvedStyle> resolvedStyle;
	std::string_view renderedHeader;
	std::span<const util::RegexPattern> replaces;
	PreambleOptions preambleOptions = {};
};

struct DocumentResult {
	DocumentStatus status = DocumentStatus::Unchanged;
	std::string content;
};

/// Extracts the comment-stripped text of the leading comment block (after BOM and
/// preambles) matching any style in acceptedStyles, or std::nullopt if none exists
/// (or if the content is binary or whitespace-only).
[[nodiscard]] std::optional<std::string> extractOriginalComment(std::string_view content,
    std::span<const style::CommentStyle> acceptedStyles, PreambleOptions preambleOptions = {});

/// Processes a single file's in-memory text: preserves BOM/line endings and preambles,
/// detects and replaces outdated/legacy headers, leaves third-party licences untouched,
/// and inserts headers above ordinary comments or code.
[[nodiscard]] DocumentResult processDocument(const ProcessRequest& request);

} // namespace rightstamp::document
