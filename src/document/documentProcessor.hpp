#pragma once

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
	SkippedEmpty,
	SkippedUnsupported,
	SkippedForeignLicense,
};

struct ProcessRequest {
	std::string_view content;
	std::optional<style::ResolvedStyle> resolvedStyle;
	std::string_view renderedHeader;
	std::span<const util::RegexPattern> replaces;
};

struct DocumentResult {
	DocumentStatus status = DocumentStatus::Unchanged;
	std::string content;
};

/// Extracts the comment-stripped text of the leading comment block (after BOM and
/// preambles) matching any style in acceptedStyles, or std::nullopt if none exists
/// (or if the content is binary or whitespace-only).
[[nodiscard]] std::optional<std::string> extractOriginalComment(std::string_view content,
                                                                std::span<const style::CommentStyle> acceptedStyles);

/// Processes a single file's in-memory text: preserves BOM/line endings and preambles,
/// detects and replaces outdated/legacy headers, leaves third-party licences untouched,
/// and inserts headers above ordinary comments or code.
[[nodiscard]] DocumentResult processDocument(const ProcessRequest& request);

} // namespace rightstamp::document
