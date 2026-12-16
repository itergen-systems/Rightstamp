#pragma once

#include "style/commentStyle.hpp"

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::style {

struct ResolvedStyle {
	CommentStyle primary;
	std::vector<CommentStyle> accept;
};

[[nodiscard]] const std::vector<CommentStyle>& builtinCommentStyles();
[[nodiscard]] bool isBuiltinCommentStyle(std::string_view name);

class StyleRegistry {
  public:
	/// Creates a registry populated with all built-in comment styles and default language mappings.
	[[nodiscard]] static StyleRegistry withDefaults();

	/// Registers or overrides a named comment style definition.
	void registerCustomStyle(CommentStyle style);

	/// Adds a user style mapping rule (first matching user rule wins per filename/extension).
	/// If acceptStyles is empty, defaults to {primaryStyle}. primaryStyle is always accepted.
	void addRule(std::span<const std::string> extensions, std::span<const std::string> filenames,
	             std::string primaryStyle, std::vector<std::string> acceptStyles = {});

	[[nodiscard]] std::optional<CommentStyle> findStyleDefinition(std::string_view name) const;

	/// Resolves the primary and accepted comment styles for a repository-relative path.
	/// Returns std::nullopt if no user rule or built-in default matches the file.
	[[nodiscard]] std::optional<ResolvedStyle> resolveForPath(std::string_view repoRelativePath) const;

  private:
	struct MappingEntry {
		std::string primaryName;
		std::vector<std::string> acceptNames;
	};

	[[nodiscard]] std::optional<ResolvedStyle> buildResolvedStyle(const MappingEntry& entry) const;

	std::map<std::string, CommentStyle, std::less<>> definitions;
	std::map<std::string, MappingEntry, std::less<>> userFilenames;
	std::map<std::string, MappingEntry, std::less<>> userExtensions;
	std::map<std::string, MappingEntry, std::less<>> builtinFilenames;
	std::map<std::string, MappingEntry, std::less<>> builtinExtensions;
};

} // namespace rightstamp::style
