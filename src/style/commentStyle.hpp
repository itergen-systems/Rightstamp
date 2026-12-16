#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rightstamp::style {

struct CommentStyle {
	std::string name;
	std::string open;
	std::string line;
	std::string close;

	[[nodiscard]] bool isBlock() const noexcept {
		return !open.empty() && !close.empty();
	}

	/// Formats plain header text into this comment style using the given line ending.
	/// Block styles always render multi-line. Blank content lines omit trailing spaces.
	[[nodiscard]] std::string format(std::string_view headerText, std::string_view lineEnding = "\n") const;
};

struct ExtractedComment {
	std::string styleName;
	std::size_t startOffset = 0;
	std::size_t endOffset = 0;
	std::string rawText;
	std::string strippedText;
};

/// Attempts to extract a standalone leading comment block beginning at startOffset
/// using any of the accepted comment styles (longer block openers are tried first).
[[nodiscard]] std::optional<ExtractedComment> extractLeadingComment(std::string_view text, std::size_t startOffset,
                                                                    std::span<const CommentStyle> acceptedStyles);

} // namespace rightstamp::style
