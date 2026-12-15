#pragma once

#include "config/pathMatcher.hpp"
#include "util/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace re2 {
class RE2;
} // namespace re2

namespace rightstamp::config {

struct Diagnostic {
	std::string section;
	std::string key;
	std::optional<std::size_t> line;
	std::string message;

	[[nodiscard]] std::string format() const;
};

using PropertyValue = std::variant<std::string, bool, std::int64_t, std::vector<std::string>>;
using PropertyMap = std::map<std::string, PropertyValue, std::less<>>;

class RegexPattern {
public:
	[[nodiscard]] static util::Result<RegexPattern, std::string> compile(std::string_view pattern);

	[[nodiscard]] bool matches(std::string_view text) const;

	[[nodiscard]] std::string_view rawPattern() const noexcept {
		return raw;
	}

private:
	RegexPattern(std::string rawPatternText, std::shared_ptr<const re2::RE2> compiledRegex);

	std::string raw;
	std::shared_ptr<const re2::RE2> regex;
};

struct GitConfig {
	bool followRenames = true;
	bool respectGitignore = true;
};

struct CommentStyleDefinition {
	std::string name;
	std::string open;
	std::string line;
	std::string close;
};

struct StyleRule {
	std::vector<std::string> extensions;
	std::vector<std::string> filenames;
	std::string style;
	std::vector<std::string> accept;
};

struct LicenseRule {
	std::string name;
	std::vector<PathMatcher> includes;
	std::vector<PathMatcher> excludes;
	std::string text;
	std::optional<std::filesystem::path> sourceFile;
	std::vector<RegexPattern> replaces;
	PropertyMap props;
};

struct Config {
	std::optional<std::filesystem::path> configPath;
	std::filesystem::path baseDir;
	GitConfig git;
	PropertyMap props;
	std::vector<PathMatcher> excludes;
	std::vector<LicenseRule> licenses;
	std::vector<StyleRule> styles;
	std::map<std::string, CommentStyleDefinition, std::less<>> commentStyles;
};

} // namespace rightstamp::config
