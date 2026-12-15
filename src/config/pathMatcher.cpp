#include "config/pathMatcher.hpp"

#include <re2/re2.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace rightstamp::config {

namespace {

constexpr std::string_view kRegexPrefix = "regex:";

void appendRegexLiteral(std::string& out, char ch) {
	switch (ch) {
		case '\\':
		case '.':
		case '+':
		case '*':
		case '?':
		case '^':
		case '$':
		case '(':
		case ')':
		case '[':
		case ']':
		case '{':
		case '}':
		case '|':
			out.push_back('\\');
			out.push_back(ch);
			break;
		default:
			out.push_back(ch);
			break;
	}
}

void appendCharClassLiteral(std::string& out, char ch) {
	switch (ch) {
		case '\\':
		case ']':
		case '-':
		case '^':
			out.push_back('\\');
			out.push_back(ch);
			break;
		default:
			out.push_back(ch);
			break;
	}
}

void appendPositiveRange(std::string& out, char start, char end) {
	if (start == '/' && end == '/') {
		return;
	}
	if (start <= '/' && '/' <= end) {
		if (start < '/') {
			appendCharClassLiteral(out, start);
			out.push_back('-');
			appendCharClassLiteral(out, static_cast<char>('/' - 1));
		}
		if ('/' < end) {
			appendCharClassLiteral(out, static_cast<char>('/' + 1));
			out.push_back('-');
			appendCharClassLiteral(out, end);
		}
		return;
	}
	appendCharClassLiteral(out, start);
	out.push_back('-');
	appendCharClassLiteral(out, end);
}

util::Result<std::string, std::string> parseCharClass(std::string_view pattern, std::size_t& index) {
	// pattern[index] is '['
	++index;
	if (index >= pattern.size()) {
		return util::Result<std::string, std::string>::err("unclosed character class '[' in glob pattern");
	}

	bool negated = false;
	if (pattern[index] == '!' || pattern[index] == '^') {
		negated = true;
		++index;
	}

	std::string body;
	bool closed = false;
	bool firstInClass = true;

	while (index < pattern.size()) {
		if (pattern[index] == ']' && !firstInClass) {
			++index;
			closed = true;
			break;
		}
		firstInClass = false;

		char current = pattern[index];
		if (current == '\\') {
			if (index + 1 >= pattern.size()) {
				return util::Result<std::string, std::string>::err("trailing backslash in glob character class");
			}
			current = pattern[index + 1];
			index += 2;
		} else {
			++index;
		}

		if (index + 1 < pattern.size() && pattern[index] == '-' && pattern[index + 1] != ']') {
			++index; // skip '-'
			char rangeEnd = pattern[index];
			if (rangeEnd == '\\') {
				if (index + 1 >= pattern.size()) {
					return util::Result<std::string, std::string>::err("trailing backslash in glob character class");
				}
				rangeEnd = pattern[index + 1];
				index += 2;
			} else {
				++index;
			}

			if (static_cast<unsigned char>(current) > static_cast<unsigned char>(rangeEnd)) {
				return util::Result<std::string, std::string>::err("invalid character range in glob pattern");
			}

			if (negated) {
				appendCharClassLiteral(body, current);
				body.push_back('-');
				appendCharClassLiteral(body, rangeEnd);
			} else {
				appendPositiveRange(body, current, rangeEnd);
			}
		} else {
			if (negated || current != '/') {
				appendCharClassLiteral(body, current);
			}
		}
	}

	if (!closed) {
		return util::Result<std::string, std::string>::err("unclosed character class '[' in glob pattern");
	}

	if (negated) {
		return util::Result<std::string, std::string>::ok("[^/" + body + "]");
	}

	if (body.empty()) {
		return util::Result<std::string, std::string>::err("character class in glob cannot match only '/'");
	}

	return util::Result<std::string, std::string>::ok("[" + body + "]");
}

bool isSegmentBoundaryBefore(std::string_view pattern, std::size_t index) {
	if (index == 0) {
		return true;
	}
	const char prev = pattern[index - 1];
	return prev == '/' || prev == '{' || prev == ',';
}

util::Result<std::string, std::string> translateGlobToRegex(std::string_view rawPattern) {
	while (rawPattern.starts_with("./")) {
		rawPattern.remove_prefix(2);
	}
	while (rawPattern.starts_with('/')) {
		rawPattern.remove_prefix(1);
	}

	if (rawPattern.empty()) {
		return util::Result<std::string, std::string>::err("glob pattern cannot be empty");
	}

	std::string out;
	out.reserve(rawPattern.size() * 2);

	std::size_t braceDepth = 0;
	std::size_t index = 0;

	while (index < rawPattern.size()) {
		const char ch = rawPattern[index];

		if (ch == '\\') {
			if (index + 1 >= rawPattern.size()) {
				return util::Result<std::string, std::string>::err("trailing backslash in glob pattern");
			}
			appendRegexLiteral(out, rawPattern[index + 1]);
			index += 2;
			continue;
		}

		if (ch == '*') {
			const std::size_t startIndex = index;
			while (index < rawPattern.size() && rawPattern[index] == '*') {
				++index;
			}
			const std::size_t starCount = index - startIndex;
			if (starCount == 1) {
				out += "[^/]*";
			} else {
				const bool atStart = isSegmentBoundaryBefore(rawPattern, startIndex);
				const bool followedBySlash = index < rawPattern.size() && rawPattern[index] == '/';
				if (atStart && followedBySlash) {
					out += "(?:.*/)?";
					++index; // consume '/'
				} else {
					out += ".*";
				}
			}
			continue;
		}

		if (ch == '?') {
			out += "[^/]";
			++index;
			continue;
		}

		if (ch == '[') {
			auto charClass = parseCharClass(rawPattern, index);
			if (!charClass) {
				return util::Result<std::string, std::string>::err(std::move(charClass).error());
			}
			out += charClass.value();
			continue;
		}

		if (ch == '{') {
			++braceDepth;
			out += "(?:";
			++index;
			continue;
		}

		if (ch == ',') {
			if (braceDepth > 0) {
				out.push_back('|');
			} else {
				out.push_back(',');
			}
			++index;
			continue;
		}

		if (ch == '}') {
			if (braceDepth == 0) {
				return util::Result<std::string, std::string>::err("unexpected '}' in glob pattern");
			}
			--braceDepth;
			out.push_back(')');
			++index;
			continue;
		}

		appendRegexLiteral(out, ch);
		++index;
	}

	if (braceDepth != 0) {
		return util::Result<std::string, std::string>::err("unclosed '{' in glob pattern");
	}

	return util::Result<std::string, std::string>::ok(std::move(out));
}

util::Result<std::shared_ptr<const re2::RE2>, std::string> compileRe2(std::string_view expression) {
	re2::RE2::Options options;
	options.set_log_errors(false);

	auto compiled = std::make_shared<re2::RE2>(expression, options);
	if (!compiled->ok()) {
		return util::Result<std::shared_ptr<const re2::RE2>, std::string>::err(compiled->error());
	}
	return util::Result<std::shared_ptr<const re2::RE2>, std::string>::ok(std::move(compiled));
}

} // namespace

std::string normalizeRepoPath(std::string_view path) {
	std::string result;
	result.reserve(path.size());

	std::size_t index = 0;
	while (index < path.size()) {
		while (index < path.size() && (path[index] == '/' || path[index] == '\\')) {
			++index;
		}
		if (index >= path.size()) {
			break;
		}

		const std::size_t segStart = index;
		while (index < path.size() && path[index] != '/' && path[index] != '\\') {
			++index;
		}

		const std::string_view segment = path.substr(segStart, index - segStart);
		if (segment == ".") {
			continue;
		}

		if (!result.empty()) {
			result.push_back('/');
		}
		result.append(segment);
	}

	return result;
}

PathMatcher::PathMatcher(std::string rawPatternText, PatternKind kindValue, std::shared_ptr<const re2::RE2> compiledRegex)
	: raw(std::move(rawPatternText)), patternKind(kindValue), regex(std::move(compiledRegex)) {}

util::Result<PathMatcher, std::string> PathMatcher::compile(std::string_view pattern) {
	if (pattern.empty()) {
		return util::Result<PathMatcher, std::string>::err("pattern cannot be empty");
	}

	if (pattern.starts_with(kRegexPrefix)) {
		const std::string_view expr = pattern.substr(kRegexPrefix.size());
		if (expr.empty()) {
			return util::Result<PathMatcher, std::string>::err("regex pattern after 'regex:' cannot be empty");
		}
		auto compiled = compileRe2(expr);
		if (!compiled) {
			return util::Result<PathMatcher, std::string>::err("invalid regex '" + std::string{expr} +
															   "': " + compiled.error());
		}
		return util::Result<PathMatcher, std::string>::ok(
			PathMatcher{std::string{pattern}, PatternKind::Regex, std::move(compiled).value()});
	}

	auto regexText = translateGlobToRegex(pattern);
	if (!regexText) {
		return util::Result<PathMatcher, std::string>::err(std::move(regexText).error());
	}

	auto compiled = compileRe2(regexText.value());
	if (!compiled) {
		return util::Result<PathMatcher, std::string>::err("failed to compile glob '" + std::string{pattern} +
														   "': " + compiled.error());
	}

	return util::Result<PathMatcher, std::string>::ok(
		PathMatcher{std::string{pattern}, PatternKind::Glob, std::move(compiled).value()});
}

bool PathMatcher::matches(std::string_view path) const {
	return matchesNormalized(normalizeRepoPath(path));
}

bool PathMatcher::matchesNormalized(std::string_view normalizedPath) const {
	if (patternKind == PatternKind::Regex) {
		return re2::RE2::PartialMatch(normalizedPath, *regex);
	}
	return re2::RE2::FullMatch(normalizedPath, *regex);
}

} // namespace rightstamp::config
