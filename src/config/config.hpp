#pragma once

#include "config/pathMatcher.hpp"
#include "style/styleRegistry.hpp"
#include "util/propertyValue.hpp"
#include "util/regexPattern.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace rightstamp::config {

using util::PropertyMap;
using util::PropertyValue;
using util::RegexPattern;

struct Diagnostic {
	std::string section;
	std::string key;
	std::optional<std::size_t> line;
	std::string message;

	[[nodiscard]] std::string format() const;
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

/// Builds a StyleRegistry populated with built-in defaults plus all custom styles
/// and [[style]] rules from the loaded configuration.
[[nodiscard]] style::StyleRegistry buildStyleRegistry(const Config& config);

} // namespace rightstamp::config
