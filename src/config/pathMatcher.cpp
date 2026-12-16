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

#include "config/pathMatcher.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <re2/re2.h>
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

util::Result<char, std::string> readClassChar(std::string_view pattern, std::size_t& index) {
	const char ch = pattern[index];
	if (ch != '\\') {
		++index;
		return util::Result<char, std::string>::ok(ch);
	}
	if (index + 1 >= pattern.size()) {
		return util::Result<char, std::string>::err("trailing backslash in glob character class");
	}
	const char escaped = pattern[index + 1];
	index += 2;
	return util::Result<char, std::string>::ok(escaped);
}

std::optional<std::string> appendCharClassAtom(
    std::string_view pattern, std::size_t& index, bool negated, std::string& body) {
	auto startChar = readClassChar(pattern, index);
	if (!startChar) {
		return std::move(startChar).error();
	}

	const bool isRange = index + 1 < pattern.size() && pattern[index] == '-' && pattern[index + 1] != ']';
	if (!isRange) {
		if (negated || startChar.value() != '/') {
			appendCharClassLiteral(body, startChar.value());
		}
		return std::nullopt;
	}

	++index; // skip '-'
	auto endChar = readClassChar(pattern, index);
	if (!endChar) {
		return std::move(endChar).error();
	}

	if (static_cast<unsigned char>(startChar.value()) > static_cast<unsigned char>(endChar.value())) {
		return "invalid character range in glob pattern";
	}

	if (negated) {
		appendCharClassLiteral(body, startChar.value());
		body.push_back('-');
		appendCharClassLiteral(body, endChar.value());
	} else {
		appendPositiveRange(body, startChar.value(), endChar.value());
	}
	return std::nullopt;
}

util::Result<std::string, std::string> parseCharClass(std::string_view pattern, std::size_t& index) {
	++index; // consume '['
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
		if (auto err = appendCharClassAtom(pattern, index, negated, body); err.has_value()) {
			return util::Result<std::string, std::string>::err(std::move(*err));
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

void translateStars(std::string_view rawPattern, std::size_t& index, std::string& out) {
	const std::size_t startIndex = index;
	while (index < rawPattern.size() && rawPattern[index] == '*') {
		++index;
	}
	if (index - startIndex == 1) {
		out += "[^/]*";
		return;
	}

	const bool atStart = isSegmentBoundaryBefore(rawPattern, startIndex);
	const bool followedBySlash = index < rawPattern.size() && rawPattern[index] == '/';
	if (atStart && followedBySlash) {
		out += "(?:.*/)?";
		++index; // consume '/'
	} else {
		out += ".*";
	}
}

std::optional<std::string> translateGlobToken(
    std::string_view rawPattern, std::size_t& index, std::size_t& braceDepth, std::string& out) {
	const char ch = rawPattern[index];
	if (ch == '\\') {
		if (index + 1 >= rawPattern.size()) {
			return "trailing backslash in glob pattern";
		}
		appendRegexLiteral(out, rawPattern[index + 1]);
		index += 2;
		return std::nullopt;
	}
	if (ch == '*') {
		translateStars(rawPattern, index, out);
		return std::nullopt;
	}
	if (ch == '?') {
		out += "[^/]";
		++index;
		return std::nullopt;
	}
	if (ch == '[') {
		auto charClass = parseCharClass(rawPattern, index);
		if (!charClass) {
			return std::move(charClass).error();
		}
		out += charClass.value();
		return std::nullopt;
	}
	if (ch == '{') {
		++braceDepth;
		out += "(?:";
		++index;
		return std::nullopt;
	}
	if (ch == ',') {
		out.push_back(braceDepth > 0 ? '|' : ',');
		++index;
		return std::nullopt;
	}
	if (ch == '}') {
		if (braceDepth == 0) {
			return "unexpected '}' in glob pattern";
		}
		--braceDepth;
		out.push_back(')');
		++index;
		return std::nullopt;
	}

	appendRegexLiteral(out, ch);
	++index;
	return std::nullopt;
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
		if (auto err = translateGlobToken(rawPattern, index, braceDepth, out); err.has_value()) {
			return util::Result<std::string, std::string>::err(std::move(*err));
		}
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

PathMatcher::PathMatcher(
    std::string rawPatternText, PatternKind kindValue, std::shared_ptr<const re2::RE2> compiledRegex)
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
			return util::Result<PathMatcher, std::string>::err(
			    "invalid regex '" + std::string{expr} + "': " + compiled.error());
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
		return util::Result<PathMatcher, std::string>::err(
		    "failed to compile glob '" + std::string{pattern} + "': " + compiled.error());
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
