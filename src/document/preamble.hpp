#pragma once

#include <cstddef>
#include <string_view>

namespace rightstamp::document {

struct PreambleSpan {
	std::size_t startOffset = 0;
	std::size_t endOffset = 0;

	[[nodiscard]] bool hasPreamble() const noexcept {
		return endOffset > startOffset;
	}
};

/// Scans consecutive leading file preambles starting at startOffset (typically 0, or 3
/// after a UTF-8 BOM). Supports shebangs (`#!`), `<?php`, `<?xml ... ?>`, `<!DOCTYPE ...>`,
/// PEP 263 Python encoding comments, and Go `//go:build` / `// +build` constraints.
/// Returns endOffset pointing immediately after the last byte of the last preamble line
/// (excluding its trailing newline).
[[nodiscard]] PreambleSpan scanPreamble(std::string_view text, std::size_t startOffset = 0);

} // namespace rightstamp::document
