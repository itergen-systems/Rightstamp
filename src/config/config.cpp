#include "config/config.hpp"

#include <re2/re2.h>

#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace rightstamp::config {

std::string Diagnostic::format() const {
	std::ostringstream out;
	if (line.has_value()) {
		out << "line " << *line << ": ";
	}
	if (!section.empty()) {
		out << "[" << section << "]";
		if (!key.empty()) {
			out << "." << key;
		}
		out << ": ";
	} else if (!key.empty()) {
		out << key << ": ";
	}
	out << message;
	return out.str();
}

RegexPattern::RegexPattern(std::string rawPatternText, std::shared_ptr<const re2::RE2> compiledRegex)
	: raw(std::move(rawPatternText)), regex(std::move(compiledRegex)) {}

util::Result<RegexPattern, std::string> RegexPattern::compile(std::string_view pattern) {
	if (pattern.empty()) {
		return util::Result<RegexPattern, std::string>::err("regex pattern cannot be empty");
	}

	re2::RE2::Options options;
	options.set_log_errors(false);

	auto compiled = std::make_shared<re2::RE2>(pattern, options);
	if (!compiled->ok()) {
		return util::Result<RegexPattern, std::string>::err("invalid regex '" + std::string{pattern} +
															"': " + compiled->error());
	}

	return util::Result<RegexPattern, std::string>::ok(RegexPattern{std::string{pattern}, std::move(compiled)});
}

bool RegexPattern::matches(std::string_view text) const {
	return re2::RE2::PartialMatch(text, *regex);
}

} // namespace rightstamp::config
