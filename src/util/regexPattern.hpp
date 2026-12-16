#pragma once

#include "util/result.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace re2 {
class RE2;
} // namespace re2

namespace rightstamp::util {

class RegexPattern {
  public:
	[[nodiscard]] static Result<RegexPattern, std::string> compile(std::string_view pattern);

	[[nodiscard]] bool matches(std::string_view text) const;

	[[nodiscard]] std::string_view rawPattern() const noexcept {
		return raw;
	}

  private:
	RegexPattern(std::string rawPatternText, std::shared_ptr<const re2::RE2> compiledRegex);

	std::string raw;
	std::shared_ptr<const re2::RE2> regex;
};

} // namespace rightstamp::util
