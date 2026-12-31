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

#include "templating/templateEngine.hpp"

#include "templating/templateValue.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <re2/re2.h>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace rightstamp::templating {

namespace {

struct SourceLoc {
	std::size_t line = 1;
	std::size_t column = 1;
};

TemplateError makeError(SourceLoc loc, std::string message) {
	return TemplateError{.line = loc.line, .column = loc.column, .message = std::move(message)};
}

TemplateError makeDepthError(SourceLoc loc, std::string_view kind, std::size_t limit) {
	return makeError(loc, std::string{kind} + " depth exceeds maximum of " + std::to_string(limit));
}

TemplateError makeSizeError(SourceLoc loc, std::string_view kind, std::size_t limit) {
	return makeError(loc, std::string{kind} + " exceeds maximum size of " + std::to_string(limit) + " bytes");
}

bool canFitBytes(std::size_t current, std::size_t additional, std::size_t limit) noexcept {
	return additional <= limit && current <= limit - additional;
}

std::size_t saturatingAdd(std::size_t lhs, std::size_t rhs) noexcept {
	constexpr std::size_t maxVal = std::numeric_limits<std::size_t>::max();
	return (lhs > maxVal - rhs) ? maxVal : (lhs + rhs);
}

class DepthScope {
  public:
	explicit DepthScope(std::size_t* depthCounter) noexcept : counter(depthCounter) {
		++(*counter);
	}

	~DepthScope() {
		--(*counter);
	}

	DepthScope(const DepthScope&) = delete;
	DepthScope& operator=(const DepthScope&) = delete;
	DepthScope(DepthScope&&) = delete;
	DepthScope& operator=(DepthScope&&) = delete;

  private:
	std::size_t* counter = nullptr;
};

std::optional<std::int64_t> parseSignedInt64(std::string_view text) {
	if (text.empty()) {
		return std::nullopt;
	}
	bool negative = false;
	std::size_t pos = 0;
	if (text[0] == '-') {
		negative = true;
		pos = 1;
	} else if (text[0] == '+') {
		pos = 1;
	}
	if (pos >= text.size()) {
		return std::nullopt;
	}

	constexpr auto maxUnsigned = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
	const std::uint64_t limit = negative ? (maxUnsigned + 1) : maxUnsigned;
	std::uint64_t acc = 0;

	for (; pos < text.size(); ++pos) {
		const char ch = text[pos];
		if (std::isdigit(static_cast<unsigned char>(ch)) == 0) {
			return std::nullopt;
		}
		const auto digit = static_cast<std::uint64_t>(ch - '0');
		if (acc > (limit - digit) / 10) {
			return std::nullopt;
		}
		acc = (acc * 10) + digit;
	}

	if (negative) {
		if (acc == maxUnsigned + 1) {
			return std::numeric_limits<std::int64_t>::min();
		}
		return -static_cast<std::int64_t>(acc);
	}
	return static_cast<std::int64_t>(acc);
}

// ============================================================================
// AST Definitions
// ============================================================================

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct LiteralExpr {
	TemplateValue value;
};

struct VariableExpr {
	std::vector<std::string> path;
};

struct ListExpr {
	std::vector<ExprPtr> elements;
};

struct UnaryNotExpr {
	ExprPtr operand;
};

struct UnaryNegExpr {
	ExprPtr operand;
};

enum class BinaryOp : std::uint8_t {
	Fallback,
	Or,
	And,
	Equal,
	NotEqual,
	Less,
	LessEqual,
	Greater,
	GreaterEqual,
	In,
	NotIn,
	Matches,
};

struct BinaryExpr {
	BinaryOp op = BinaryOp::Equal;
	ExprPtr lhs;
	ExprPtr rhs;
};

struct FilterExpr {
	ExprPtr input;
	std::string filterName;
	std::vector<ExprPtr> args;
};

struct Expr {
	SourceLoc loc;
	std::size_t depth = 1U;
	std::variant<LiteralExpr, VariableExpr, ListExpr, UnaryNotExpr, UnaryNegExpr, BinaryExpr, FilterExpr> node;
};

struct Node;
using NodePtr = std::unique_ptr<Node>;

struct TextNode {
	std::string text;
};

struct OutputNode {
	ExprPtr expr;
};

struct IfBranch {
	ExprPtr condition;
	std::vector<NodePtr> body;
};

struct IfNode {
	std::vector<IfBranch> branches;
	std::vector<NodePtr> elseBody;
};

struct ForNode {
	std::string itemName;
	ExprPtr iterable;
	std::vector<NodePtr> body;
};

struct SetNode {
	std::string varName;
	ExprPtr value;
};

struct Node {
	SourceLoc loc;
	std::variant<TextNode, OutputNode, IfNode, ForNode, SetNode> kind;
};

} // namespace

struct CompiledProgram {
	std::vector<NodePtr> nodes;
};

namespace {

// ============================================================================
// Stage 1: Template Block Scanner & Whitespace Trimming
// ============================================================================

enum class ChunkKind : std::uint8_t {
	Text,
	Expression,
	Statement,
};

struct Chunk {
	ChunkKind kind = ChunkKind::Text;
	std::string content;
	SourceLoc loc;
	bool trimLeft = false;
	bool trimRight = false;
};

void advanceLoc(char ch, std::size_t& line, std::size_t& col) {
	if (ch == '\n') {
		++line;
		col = 1;
	} else {
		++col;
	}
}

std::optional<std::size_t> findTagEnd(std::string_view source, std::size_t startPos, std::string_view closeDelim) {
	bool inString = false;
	char quoteChar = '\0';

	for (std::size_t i = startPos; i < source.size(); ++i) {
		const char ch = source[i];
		if (inString) {
			if (ch == '\\' && i + 1 < source.size()) {
				++i;
				continue;
			}
			if (ch == quoteChar) {
				inString = false;
			}
			continue;
		}

		if (ch == '"' || ch == '\'') {
			inString = true;
			quoteChar = ch;
			continue;
		}

		if (source.substr(i).starts_with(closeDelim)) {
			return i;
		}
	}

	return std::nullopt;
}

bool isEscapedDelimiter(std::string_view rest) {
	return rest.starts_with(R"(\{\{)") || rest.starts_with(R"(\}\})") || rest.starts_with(R"(\{\%)") ||
	    rest.starts_with(R"(\%\})");
}

util::Result<Chunk, TemplateError> scanTagChunk(
    std::string_view source, std::size_t& pos, std::size_t& line, std::size_t& col) {
	const bool isExpr = source[pos + 1] == '{';
	const std::string_view closeDelim = isExpr ? "}}" : "%}";
	const SourceLoc tagLoc{.line = line, .column = col};

	advanceLoc(source[pos], line, col);
	++pos;
	advanceLoc(source[pos], line, col);
	++pos;

	bool trimLeft = false;
	if (pos < source.size() && source[pos] == '-') {
		trimLeft = true;
		advanceLoc(source[pos], line, col);
		++pos;
	}

	const auto closePos = findTagEnd(source, pos, closeDelim);
	if (!closePos.has_value()) {
		return util::Result<Chunk, TemplateError>::err(
		    makeError(tagLoc, isExpr ? "unclosed '{{' expression tag" : "unclosed '{%' statement tag"));
	}

	std::size_t innerEnd = *closePos;
	bool trimRight = false;
	if (innerEnd > pos && source[innerEnd - 1] == '-') {
		trimRight = true;
		--innerEnd;
	}

	const SourceLoc innerLoc{.line = line, .column = col};
	std::string inner{source.substr(pos, innerEnd - pos)};

	const std::size_t afterClose = *closePos + closeDelim.size();
	while (pos < afterClose) {
		advanceLoc(source[pos], line, col);
		++pos;
	}

	return util::Result<Chunk, TemplateError>::ok(Chunk{
	    .kind = isExpr ? ChunkKind::Expression : ChunkKind::Statement,
	    .content = std::move(inner),
	    .loc = innerLoc,
	    .trimLeft = trimLeft,
	    .trimRight = trimRight,
	});
}

util::Result<std::vector<Chunk>, TemplateError> scanChunks(std::string_view source) {
	std::vector<Chunk> chunks;
	std::string textBuffer;
	SourceLoc textStartLoc{.line = 1, .column = 1};
	std::size_t line = 1;
	std::size_t col = 1;
	std::size_t pos = 0;

	const auto flushText = [&]() {
		if (!textBuffer.empty()) {
			chunks.push_back(Chunk{.kind = ChunkKind::Text,
			    .content = std::move(textBuffer),
			    .loc = textStartLoc,
			    .trimLeft = false,
			    .trimRight = false});
			textBuffer.clear();
		}
	};

	while (pos < source.size()) {
		const std::string_view rest = source.substr(pos);

		if (isEscapedDelimiter(rest)) {
			if (textBuffer.empty()) {
				textStartLoc = SourceLoc{.line = line, .column = col};
			}
			textBuffer.push_back(rest[1]);
			textBuffer.push_back(rest[3]);
			for (std::size_t k = 0; k < 4; ++k) {
				advanceLoc(source[pos], line, col);
				++pos;
			}
			continue;
		}

		if (rest.starts_with("{{") || rest.starts_with("{%")) {
			flushText();
			auto tag = scanTagChunk(source, pos, line, col);
			if (!tag) {
				return util::Result<std::vector<Chunk>, TemplateError>::err(std::move(tag).error());
			}
			chunks.push_back(std::move(tag).value());
			continue;
		}

		if (textBuffer.empty()) {
			textStartLoc = SourceLoc{.line = line, .column = col};
		}
		textBuffer.push_back(source[pos]);
		advanceLoc(source[pos], line, col);
		++pos;
	}

	flushText();
	return util::Result<std::vector<Chunk>, TemplateError>::ok(std::move(chunks));
}

bool isHorizontalSpace(char ch) {
	return ch == ' ' || ch == '\t';
}

bool isWhitespaceChar(char ch) {
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

std::optional<std::size_t> findStandaloneLeftCut(
    const std::vector<Chunk>& chunks, const std::vector<bool>& startsAtLineStart, std::size_t stmtIndex) {
	if (stmtIndex == 0) {
		return std::size_t{0};
	}
	if (chunks[stmtIndex - 1].kind != ChunkKind::Text) {
		return std::nullopt;
	}
	const std::string& prev = chunks[stmtIndex - 1].content;
	const std::size_t lastLf = prev.rfind('\n');
	if (lastLf == std::string::npos && !startsAtLineStart[stmtIndex - 1]) {
		return std::nullopt;
	}
	const std::size_t checkStart = (lastLf == std::string::npos) ? 0 : (lastLf + 1);
	if (!std::ranges::all_of(std::string_view{prev}.substr(checkStart), isHorizontalSpace)) {
		return std::nullopt;
	}
	return checkStart;
}

std::optional<std::size_t> findStandaloneRightSkip(const std::vector<Chunk>& chunks, std::size_t stmtIndex) {
	if (stmtIndex + 1 == chunks.size()) {
		return std::size_t{0};
	}
	if (chunks[stmtIndex + 1].kind != ChunkKind::Text) {
		return std::nullopt;
	}
	const std::string& next = chunks[stmtIndex + 1].content;
	std::size_t k = 0;
	while (k < next.size() && isHorizontalSpace(next[k])) {
		++k;
	}
	if (k < next.size() && next[k] == '\r' && k + 1 < next.size() && next[k + 1] == '\n') {
		return k + 2;
	}
	if (k < next.size() && next[k] == '\n') {
		return k + 1;
	}
	if (k == next.size() && stmtIndex + 1 == chunks.size() - 1) {
		return k;
	}
	return std::nullopt;
}

void trimTrailingWhitespace(std::string& text) {
	while (!text.empty() && isWhitespaceChar(text.back())) {
		text.pop_back();
	}
}

void trimLeadingWhitespace(std::string& text) {
	std::size_t k = 0;
	while (k < text.size() && isWhitespaceChar(text[k])) {
		++k;
	}
	text.erase(0, k);
}

void stripStandaloneStatementLines(std::vector<Chunk>& chunks) {
	std::vector<bool> startsAtLineStart(chunks.size(), false);
	if (!chunks.empty()) {
		startsAtLineStart[0] = true;
	}

	for (std::size_t i = 0; i < chunks.size(); ++i) {
		if (chunks[i].kind != ChunkKind::Statement) {
			continue;
		}
		const auto leftCut = findStandaloneLeftCut(chunks, startsAtLineStart, i);
		const auto rightSkip = findStandaloneRightSkip(chunks, i);
		if (!leftCut.has_value() || !rightSkip.has_value()) {
			continue;
		}
		if (i > 0 && chunks[i - 1].kind == ChunkKind::Text) {
			chunks[i - 1].content.erase(*leftCut);
		}
		if (i + 1 < chunks.size() && chunks[i + 1].kind == ChunkKind::Text) {
			chunks[i + 1].content.erase(0, *rightSkip);
			startsAtLineStart[i + 1] = true;
		}
	}
}

void applyExplicitTrimMarkers(std::vector<Chunk>& chunks) {
	for (std::size_t i = 0; i < chunks.size(); ++i) {
		if (chunks[i].kind == ChunkKind::Text) {
			continue;
		}
		if (chunks[i].trimLeft && i > 0 && chunks[i - 1].kind == ChunkKind::Text) {
			trimTrailingWhitespace(chunks[i - 1].content);
		}
		if (chunks[i].trimRight && i + 1 < chunks.size() && chunks[i + 1].kind == ChunkKind::Text) {
			trimLeadingWhitespace(chunks[i + 1].content);
		}
	}
}

void applyWhitespaceTrimming(std::vector<Chunk>& chunks) {
	stripStandaloneStatementLines(chunks);
	applyExplicitTrimMarkers(chunks);
}

// ============================================================================
// Stage 2: Expression Lexer & Recursive-Descent Parser
// ============================================================================

enum class TokenKind : std::uint8_t {
	End,
	Ident,
	String,
	Integer,
	KwTrue,
	KwFalse,
	KwIf,
	KwElif,
	KwElse,
	KwEndif,
	KwFor,
	KwIn,
	KwEndfor,
	KwSet,
	KwAnd,
	KwOr,
	KwNot,
	KwMatches,
	Dot,
	Comma,
	LParen,
	RParen,
	LBracket,
	RBracket,
	Pipe,
	Minus,
	Equal,
	QuestionQuestion,
	EqualEqual,
	BangEqual,
	Less,
	LessEqual,
	Greater,
	GreaterEqual,
};

struct Token {
	TokenKind kind = TokenKind::End;
	std::string text;
	std::int64_t intVal = 0;
	SourceLoc loc;
};

void appendStringEscape(char esc, std::string& value) {
	switch (esc) {
		case 'n':
			value.push_back('\n');
			break;
		case 'r':
			value.push_back('\r');
			break;
		case 't':
			value.push_back('\t');
			break;
		case '\\':
			value.push_back('\\');
			break;
		case '\'':
			value.push_back('\'');
			break;
		case '"':
			value.push_back('"');
			break;
		default:
			value.push_back('\\');
			value.push_back(esc);
			break;
	}
}

util::Result<Token, TemplateError> lexStringLiteral(
    std::string_view input, std::size_t& pos, std::size_t& line, std::size_t& col, SourceLoc tokLoc) {
	const char quote = input[pos];
	advanceLoc(quote, line, col);
	++pos;

	std::string value;
	while (pos < input.size()) {
		const char cur = input[pos];
		if (cur == '\\') {
			advanceLoc(cur, line, col);
			++pos;
			if (pos >= input.size()) {
				return util::Result<Token, TemplateError>::err(
				    makeError(tokLoc, "unterminated escape in string literal"));
			}
			appendStringEscape(input[pos], value);
			advanceLoc(input[pos], line, col);
			++pos;
			continue;
		}
		if (cur == quote) {
			advanceLoc(cur, line, col);
			++pos;
			return util::Result<Token, TemplateError>::ok(
			    Token{.kind = TokenKind::String, .text = std::move(value), .intVal = 0, .loc = tokLoc});
		}
		value.push_back(cur);
		advanceLoc(cur, line, col);
		++pos;
	}

	return util::Result<Token, TemplateError>::err(makeError(tokLoc, "unterminated string literal"));
}

util::Result<Token, TemplateError> lexNumberLiteral(
    std::string_view input, std::size_t& pos, std::size_t& line, std::size_t& col, SourceLoc tokLoc) {
	const std::size_t start = pos;
	while (pos < input.size() && std::isdigit(static_cast<unsigned char>(input[pos])) != 0) {
		advanceLoc(input[pos], line, col);
		++pos;
	}
	const std::string_view slice = input.substr(start, pos - start);
	const auto parsed = parseSignedInt64(slice);
	if (!parsed.has_value()) {
		return util::Result<Token, TemplateError>::err(makeError(tokLoc, "integer literal out of range"));
	}
	return util::Result<Token, TemplateError>::ok(
	    Token{.kind = TokenKind::Integer, .text = std::string{slice}, .intVal = *parsed, .loc = tokLoc});
}

TokenKind classifyKeyword(std::string_view word) {
	if (word == "true") {
		return TokenKind::KwTrue;
	}
	if (word == "false") {
		return TokenKind::KwFalse;
	}
	if (word == "if") {
		return TokenKind::KwIf;
	}
	if (word == "elif") {
		return TokenKind::KwElif;
	}
	if (word == "else") {
		return TokenKind::KwElse;
	}
	if (word == "endif") {
		return TokenKind::KwEndif;
	}
	if (word == "for") {
		return TokenKind::KwFor;
	}
	if (word == "in") {
		return TokenKind::KwIn;
	}
	if (word == "endfor") {
		return TokenKind::KwEndfor;
	}
	if (word == "set") {
		return TokenKind::KwSet;
	}
	if (word == "and") {
		return TokenKind::KwAnd;
	}
	if (word == "or") {
		return TokenKind::KwOr;
	}
	if (word == "not") {
		return TokenKind::KwNot;
	}
	if (word == "matches") {
		return TokenKind::KwMatches;
	}
	return TokenKind::Ident;
}

std::optional<TokenKind> matchTwoCharOperator(std::string_view rest) {
	if (rest.starts_with("??")) {
		return TokenKind::QuestionQuestion;
	}
	if (rest.starts_with("==")) {
		return TokenKind::EqualEqual;
	}
	if (rest.starts_with("!=")) {
		return TokenKind::BangEqual;
	}
	if (rest.starts_with("<=")) {
		return TokenKind::LessEqual;
	}
	if (rest.starts_with(">=")) {
		return TokenKind::GreaterEqual;
	}
	return std::nullopt;
}

std::optional<TokenKind> matchSingleCharToken(char ch) {
	switch (ch) {
		case '.':
			return TokenKind::Dot;
		case ',':
			return TokenKind::Comma;
		case '(':
			return TokenKind::LParen;
		case ')':
			return TokenKind::RParen;
		case '[':
			return TokenKind::LBracket;
		case ']':
			return TokenKind::RBracket;
		case '|':
			return TokenKind::Pipe;
		case '-':
			return TokenKind::Minus;
		case '=':
			return TokenKind::Equal;
		case '<':
			return TokenKind::Less;
		case '>':
			return TokenKind::Greater;
		default:
			return std::nullopt;
	}
}

Token lexIdentifierOrKeyword(
    std::string_view input, std::size_t& pos, std::size_t& line, std::size_t& col, SourceLoc tokLoc) {
	const std::size_t start = pos;
	while (pos < input.size() && (std::isalnum(static_cast<unsigned char>(input[pos])) != 0 || input[pos] == '_')) {
		advanceLoc(input[pos], line, col);
		++pos;
	}
	const std::string_view word = input.substr(start, pos - start);
	return Token{.kind = classifyKeyword(word), .text = std::string{word}, .intVal = 0, .loc = tokLoc};
}

util::Result<Token, TemplateError> lexOperatorOrPunctuation(
    std::string_view input, std::size_t& pos, std::size_t& line, std::size_t& col, SourceLoc tokLoc) {
	const std::string_view rest = input.substr(pos);
	if (const auto twoOp = matchTwoCharOperator(rest); twoOp.has_value()) {
		advanceLoc(input[pos], line, col);
		++pos;
		advanceLoc(input[pos], line, col);
		++pos;
		return util::Result<Token, TemplateError>::ok(
		    Token{.kind = *twoOp, .text = std::string{rest.substr(0, 2)}, .intVal = 0, .loc = tokLoc});
	}

	const char ch = input[pos];
	const auto singleKind = matchSingleCharToken(ch);
	if (!singleKind.has_value()) {
		return util::Result<Token, TemplateError>::err(
		    makeError(tokLoc, std::string{"unexpected character '"} + ch + "'"));
	}
	advanceLoc(ch, line, col);
	++pos;
	return util::Result<Token, TemplateError>::ok(
	    Token{.kind = *singleKind, .text = std::string{1, ch}, .intVal = 0, .loc = tokLoc});
}

util::Result<std::vector<Token>, TemplateError> lexExpression(std::string_view input, SourceLoc baseLoc) {
	std::vector<Token> tokens;
	std::size_t line = baseLoc.line;
	std::size_t col = baseLoc.column;
	std::size_t pos = 0;

	while (pos < input.size()) {
		const char ch = input[pos];
		if (isWhitespaceChar(ch)) {
			advanceLoc(ch, line, col);
			++pos;
			continue;
		}

		const SourceLoc tokLoc{.line = line, .column = col};

		if (ch == '"' || ch == '\'') {
			auto strTok = lexStringLiteral(input, pos, line, col, tokLoc);
			if (!strTok) {
				return util::Result<std::vector<Token>, TemplateError>::err(std::move(strTok).error());
			}
			tokens.push_back(std::move(strTok).value());
			continue;
		}

		if (std::isdigit(static_cast<unsigned char>(ch)) != 0) {
			auto numTok = lexNumberLiteral(input, pos, line, col, tokLoc);
			if (!numTok) {
				return util::Result<std::vector<Token>, TemplateError>::err(std::move(numTok).error());
			}
			tokens.push_back(std::move(numTok).value());
			continue;
		}

		if (std::isalpha(static_cast<unsigned char>(ch)) != 0 || ch == '_') {
			tokens.push_back(lexIdentifierOrKeyword(input, pos, line, col, tokLoc));
			continue;
		}

		auto opTok = lexOperatorOrPunctuation(input, pos, line, col, tokLoc);
		if (!opTok) {
			return util::Result<std::vector<Token>, TemplateError>::err(std::move(opTok).error());
		}
		tokens.push_back(std::move(opTok).value());
	}

	tokens.push_back(
	    Token{.kind = TokenKind::End, .text = "", .intVal = 0, .loc = SourceLoc{.line = line, .column = col}});
	return util::Result<std::vector<Token>, TemplateError>::ok(std::move(tokens));
}

class ExprParser {
  public:
	ExprParser(std::span<const Token> tokenSpan, std::size_t maxDepth) : tokens(tokenSpan), maxExprDepth(maxDepth) {}

	[[nodiscard]] const Token& peek(std::size_t offset = 0) const {
		const std::size_t idx = std::min(pos + offset, tokens.size() - 1);
		return tokens[idx];
	}

	const Token& advance() {
		const Token& tok = peek();
		if (pos + 1 < tokens.size()) {
			++pos;
		}
		return tok;
	}

	bool match(TokenKind kind) {
		if (peek().kind == kind) {
			advance();
			return true;
		}
		return false;
	}

	[[nodiscard]] bool atEnd() const {
		return peek().kind == TokenKind::End;
	}

	util::Result<ExprPtr, TemplateError> parseExpr() {
		return parseFallback();
	}

  private:
	[[nodiscard]] std::optional<TemplateError> checkNestingLimit(SourceLoc loc) const {
		if (parseDepth >= maxExprDepth) {
			return makeDepthError(loc, "expression nesting", maxExprDepth);
		}
		return std::nullopt;
	}

	[[nodiscard]] std::optional<TemplateError> checkExprDepth(std::size_t depth, SourceLoc loc) const {
		if (depth > maxExprDepth) {
			return makeDepthError(loc, "expression", maxExprDepth);
		}
		return std::nullopt;
	}

	[[nodiscard]] util::Result<ExprPtr, TemplateError> makeBinaryNode(
	    BinaryOp op, SourceLoc opLoc, ExprPtr lhs, ExprPtr rhs) const {
		const std::size_t newDepth = 1U + std::max(lhs->depth, rhs->depth);
		if (auto err = checkExprDepth(newDepth, opLoc); err.has_value()) {
			return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
		}
		auto combined = std::make_unique<Expr>();
		combined->loc = opLoc;
		combined->depth = newDepth;
		combined->node = BinaryExpr{.op = op, .lhs = std::move(lhs), .rhs = std::move(rhs)};
		return util::Result<ExprPtr, TemplateError>::ok(std::move(combined));
	}

	util::Result<ExprPtr, TemplateError> parseFallback() {
		auto left = parseOr();
		if (!left) {
			return left;
		}
		while (peek().kind == TokenKind::QuestionQuestion) {
			const SourceLoc opLoc = advance().loc;
			auto right = parseOr();
			if (!right) {
				return right;
			}
			left = makeBinaryNode(BinaryOp::Fallback, opLoc, std::move(left).value(), std::move(right).value());
			if (!left) {
				return left;
			}
		}
		return left;
	}

	util::Result<ExprPtr, TemplateError> parseOr() {
		auto left = parseAnd();
		if (!left) {
			return left;
		}
		while (peek().kind == TokenKind::KwOr) {
			const SourceLoc opLoc = advance().loc;
			auto right = parseAnd();
			if (!right) {
				return right;
			}
			left = makeBinaryNode(BinaryOp::Or, opLoc, std::move(left).value(), std::move(right).value());
			if (!left) {
				return left;
			}
		}
		return left;
	}

	util::Result<ExprPtr, TemplateError> parseAnd() {
		auto left = parseNot();
		if (!left) {
			return left;
		}
		while (peek().kind == TokenKind::KwAnd) {
			const SourceLoc opLoc = advance().loc;
			auto right = parseNot();
			if (!right) {
				return right;
			}
			left = makeBinaryNode(BinaryOp::And, opLoc, std::move(left).value(), std::move(right).value());
			if (!left) {
				return left;
			}
		}
		return left;
	}

	util::Result<ExprPtr, TemplateError> parseNot() {
		if (peek().kind == TokenKind::KwNot) {
			const SourceLoc opLoc = advance().loc;
			if (auto err = checkNestingLimit(opLoc); err.has_value()) {
				return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
			}
			util::Result<ExprPtr, TemplateError> operand =
			    util::Result<ExprPtr, TemplateError>::err(makeError(opLoc, ""));
			{
				const DepthScope depthGuard{&parseDepth};
				operand = parseNot();
			}
			if (!operand) {
				return operand;
			}
			const std::size_t newDepth = 1U + operand.value()->depth;
			if (auto err = checkExprDepth(newDepth, opLoc); err.has_value()) {
				return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
			}
			auto node = std::make_unique<Expr>();
			node->loc = opLoc;
			node->depth = newDepth;
			node->node = UnaryNotExpr{.operand = std::move(operand).value()};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}
		return parseComparison();
	}

	std::optional<BinaryOp> consumeComparisonOp() {
		switch (peek().kind) {
			case TokenKind::EqualEqual:
				advance();
				return BinaryOp::Equal;
			case TokenKind::BangEqual:
				advance();
				return BinaryOp::NotEqual;
			case TokenKind::Less:
				advance();
				return BinaryOp::Less;
			case TokenKind::LessEqual:
				advance();
				return BinaryOp::LessEqual;
			case TokenKind::Greater:
				advance();
				return BinaryOp::Greater;
			case TokenKind::GreaterEqual:
				advance();
				return BinaryOp::GreaterEqual;
			case TokenKind::KwIn:
				advance();
				return BinaryOp::In;
			case TokenKind::KwMatches:
				advance();
				return BinaryOp::Matches;
			case TokenKind::KwNot:
				if (peek(1).kind == TokenKind::KwIn) {
					advance();
					advance();
					return BinaryOp::NotIn;
				}
				return std::nullopt;
			default:
				return std::nullopt;
		}
	}

	util::Result<ExprPtr, TemplateError> parseComparison() {
		auto left = parseFilter();
		if (!left) {
			return left;
		}

		const SourceLoc opLoc = peek().loc;
		const auto op = consumeComparisonOp();
		if (!op.has_value()) {
			return left;
		}

		auto right = parseFilter();
		if (!right) {
			return right;
		}
		return makeBinaryNode(*op, opLoc, std::move(left).value(), std::move(right).value());
	}

	util::Result<std::vector<ExprPtr>, TemplateError> parseFilterArgs(SourceLoc openLoc) {
		if (auto err = checkNestingLimit(openLoc); err.has_value()) {
			return util::Result<std::vector<ExprPtr>, TemplateError>::err(std::move(*err));
		}
		const DepthScope depthGuard{&parseDepth};
		std::vector<ExprPtr> args;
		if (peek().kind != TokenKind::RParen) {
			while (true) {
				auto arg = parseExpr();
				if (!arg) {
					return util::Result<std::vector<ExprPtr>, TemplateError>::err(std::move(arg).error());
				}
				args.push_back(std::move(arg).value());
				if (!match(TokenKind::Comma)) {
					break;
				}
			}
		}
		if (!match(TokenKind::RParen)) {
			return util::Result<std::vector<ExprPtr>, TemplateError>::err(
			    makeError(peek().loc, "expected ')' after filter arguments"));
		}
		return util::Result<std::vector<ExprPtr>, TemplateError>::ok(std::move(args));
	}

	util::Result<ExprPtr, TemplateError> parseFilter() {
		auto expr = parseUnary();
		if (!expr) {
			return expr;
		}

		while (peek().kind == TokenKind::Pipe) {
			advance();
			const Token& nameTok = peek();
			if (nameTok.kind != TokenKind::Ident) {
				return util::Result<ExprPtr, TemplateError>::err(
				    makeError(nameTok.loc, "expected filter name after '|'"));
			}
			std::string filterName = advance().text;

			std::vector<ExprPtr> args;
			if (peek().kind == TokenKind::LParen) {
				const SourceLoc openLoc = advance().loc;
				auto parsedArgs = parseFilterArgs(openLoc);
				if (!parsedArgs) {
					return util::Result<ExprPtr, TemplateError>::err(std::move(parsedArgs).error());
				}
				args = std::move(parsedArgs).value();
			}

			std::size_t maxChildDepth = expr.value()->depth;
			for (const ExprPtr& arg : args) {
				maxChildDepth = std::max(maxChildDepth, arg->depth);
			}
			const std::size_t newDepth = 1U + maxChildDepth;
			if (auto err = checkExprDepth(newDepth, nameTok.loc); err.has_value()) {
				return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
			}

			auto node = std::make_unique<Expr>();
			node->loc = nameTok.loc;
			node->depth = newDepth;
			node->node = FilterExpr{
			    .input = std::move(expr).value(), .filterName = std::move(filterName), .args = std::move(args)};
			expr = util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		return expr;
	}

	util::Result<ExprPtr, TemplateError> parseUnary() {
		if (peek().kind == TokenKind::Minus) {
			const SourceLoc loc = advance().loc;
			if (auto err = checkNestingLimit(loc); err.has_value()) {
				return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
			}
			util::Result<ExprPtr, TemplateError> operand =
			    util::Result<ExprPtr, TemplateError>::err(makeError(loc, ""));
			{
				const DepthScope depthGuard{&parseDepth};
				operand = parsePrimary();
			}
			if (!operand) {
				return operand;
			}
			const std::size_t newDepth = 1U + operand.value()->depth;
			if (auto err = checkExprDepth(newDepth, loc); err.has_value()) {
				return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
			}
			auto node = std::make_unique<Expr>();
			node->loc = loc;
			node->depth = newDepth;
			node->node = UnaryNegExpr{.operand = std::move(operand).value()};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}
		return parsePrimary();
	}

	util::Result<ExprPtr, TemplateError> parseListLiteral(SourceLoc openLoc) {
		if (auto err = checkNestingLimit(openLoc); err.has_value()) {
			return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
		}
		const DepthScope depthGuard{&parseDepth};
		advance(); // consume '['
		std::vector<ExprPtr> elements;
		std::size_t maxElemDepth = 0U;
		if (peek().kind != TokenKind::RBracket) {
			while (true) {
				auto elem = parseExpr();
				if (!elem) {
					return elem;
				}
				maxElemDepth = std::max(maxElemDepth, elem.value()->depth);
				elements.push_back(std::move(elem).value());
				if (!match(TokenKind::Comma)) {
					break;
				}
			}
		}
		if (!match(TokenKind::RBracket)) {
			return util::Result<ExprPtr, TemplateError>::err(
			    makeError(peek().loc, "expected ']' to close list literal"));
		}
		const std::size_t newDepth = 1U + maxElemDepth;
		if (auto err = checkExprDepth(newDepth, openLoc); err.has_value()) {
			return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
		}
		auto node = std::make_unique<Expr>();
		node->loc = openLoc;
		node->depth = newDepth;
		node->node = ListExpr{.elements = std::move(elements)};
		return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
	}

	util::Result<ExprPtr, TemplateError> parseVariablePath(SourceLoc startLoc) {
		std::vector<std::string> path;
		path.push_back(advance().text);
		while (match(TokenKind::Dot)) {
			const Token& member = peek();
			if (member.kind != TokenKind::Ident) {
				return util::Result<ExprPtr, TemplateError>::err(
				    makeError(member.loc, "expected property name after '.'"));
			}
			path.push_back(advance().text);
		}
		if (auto err = checkExprDepth(1U, startLoc); err.has_value()) {
			return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
		}
		auto node = std::make_unique<Expr>();
		node->loc = startLoc;
		node->depth = 1U;
		node->node = VariableExpr{.path = std::move(path)};
		return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
	}

	util::Result<ExprPtr, TemplateError> parsePrimary() {
		const Token& tok = peek();

		if (tok.kind == TokenKind::String || tok.kind == TokenKind::Integer || tok.kind == TokenKind::KwTrue ||
		    tok.kind == TokenKind::KwFalse) {
			advance();
			if (auto err = checkExprDepth(1U, tok.loc); err.has_value()) {
				return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
			}
			auto node = std::make_unique<Expr>();
			node->loc = tok.loc;
			node->depth = 1U;
			if (tok.kind == TokenKind::String) {
				node->node = LiteralExpr{.value = TemplateValue{tok.text}};
			} else if (tok.kind == TokenKind::Integer) {
				node->node = LiteralExpr{.value = TemplateValue{tok.intVal}};
			} else {
				node->node = LiteralExpr{.value = TemplateValue{tok.kind == TokenKind::KwTrue}};
			}
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		if (tok.kind == TokenKind::LBracket) {
			return parseListLiteral(tok.loc);
		}

		if (tok.kind == TokenKind::LParen) {
			const SourceLoc openLoc = advance().loc;
			if (auto err = checkNestingLimit(openLoc); err.has_value()) {
				return util::Result<ExprPtr, TemplateError>::err(std::move(*err));
			}
			util::Result<ExprPtr, TemplateError> inner =
			    util::Result<ExprPtr, TemplateError>::err(makeError(openLoc, ""));
			{
				const DepthScope depthGuard{&parseDepth};
				inner = parseExpr();
			}
			if (!inner) {
				return inner;
			}
			if (!match(TokenKind::RParen)) {
				return util::Result<ExprPtr, TemplateError>::err(
				    makeError(peek().loc, "expected ')' to close parenthesised expression"));
			}
			return inner;
		}

		if (tok.kind == TokenKind::Ident) {
			return parseVariablePath(tok.loc);
		}

		return util::Result<ExprPtr, TemplateError>::err(makeError(tok.loc, "expected expression"));
	}

	std::span<const Token> tokens;
	std::size_t pos = 0U;
	std::size_t parseDepth = 0U;
	std::size_t maxExprDepth = 0U;
};

// ============================================================================
// Stage 3: Statement / Block Parser
// ============================================================================

enum class StopReason : std::uint8_t {
	EndOfInput,
	Elif,
	Else,
	Endif,
	Endfor,
};

struct BlockParseResult {
	std::vector<NodePtr> nodes;
	StopReason stop = StopReason::EndOfInput;
	std::vector<Token> stopTokens;
	SourceLoc stopLoc;
};

StopReason ifCloserStopReason(TokenKind head) {
	if (head == TokenKind::KwElif) {
		return StopReason::Elif;
	}
	if (head == TokenKind::KwElse) {
		return StopReason::Else;
	}
	return StopReason::Endif;
}

util::Result<BlockParseResult, TemplateError> parseBlock(const std::vector<Chunk>& chunks, std::size_t& index,
    bool allowIfClosers, bool allowForCloser, std::size_t blockDepth, const TemplateLimits& limits);

util::Result<NodePtr, TemplateError> parseExpressionNode(const Chunk& chunk, const TemplateLimits& limits) {
	auto lexed = lexExpression(chunk.content, chunk.loc);
	if (!lexed) {
		return util::Result<NodePtr, TemplateError>::err(std::move(lexed).error());
	}
	ExprParser parser{lexed.value(), limits.maxExprDepth};
	auto expr = parser.parseExpr();
	if (!expr) {
		return util::Result<NodePtr, TemplateError>::err(std::move(expr).error());
	}
	if (!parser.atEnd()) {
		const Token& extra = parser.peek();
		return util::Result<NodePtr, TemplateError>::err(
		    makeError(extra.loc, "unexpected token '" + extra.text + "' in expression"));
	}

	auto node = std::make_unique<Node>();
	node->loc = chunk.loc;
	node->kind = OutputNode{.expr = std::move(expr).value()};
	return util::Result<NodePtr, TemplateError>::ok(std::move(node));
}

util::Result<ExprPtr, TemplateError> parseConditionTokens(
    std::span<const Token> tokens, std::string_view stmtName, const TemplateLimits& limits) {
	ExprParser condParser{tokens, limits.maxExprDepth};
	condParser.advance(); // consume 'if' or 'elif'
	auto cond = condParser.parseExpr();
	if (!cond) {
		return cond;
	}
	if (!condParser.atEnd()) {
		const Token& extra = condParser.peek();
		return util::Result<ExprPtr, TemplateError>::err(
		    makeError(extra.loc, "unexpected token '" + extra.text + "' in '" + std::string{stmtName} + "' condition"));
	}
	return cond;
}

std::optional<TemplateError> handleIfStopBranch(
    BlockParseResult& parsedBranch, ExprPtr& currentCond, bool& inElse, bool& finished, const TemplateLimits& limits) {
	if (parsedBranch.stop == StopReason::Endif) {
		if (parsedBranch.stopTokens.size() > 2) {
			return makeError(parsedBranch.stopTokens[1].loc, "unexpected token after 'endif'");
		}
		finished = true;
		return std::nullopt;
	}

	if (parsedBranch.stop == StopReason::Elif) {
		if (inElse) {
			return makeError(parsedBranch.stopLoc, "'elif' cannot appear after 'else'");
		}
		auto elifCond = parseConditionTokens(parsedBranch.stopTokens, "elif", limits);
		if (!elifCond) {
			return std::move(elifCond).error();
		}
		currentCond = std::move(elifCond).value();
		return std::nullopt;
	}

	if (inElse) {
		return makeError(parsedBranch.stopLoc, "duplicate 'else' in 'if' block");
	}
	if (parsedBranch.stopTokens.size() > 2) {
		return makeError(parsedBranch.stopTokens[1].loc, "unexpected token after 'else'");
	}
	inElse = true;
	return std::nullopt;
}

util::Result<NodePtr, TemplateError> parseIfStatement(const std::vector<Chunk>& chunks, std::size_t& index,
    const std::vector<Token>& headerTokens, SourceLoc ifLoc, std::size_t blockDepth, const TemplateLimits& limits) {
	if (blockDepth >= limits.maxBlockDepth) {
		return util::Result<NodePtr, TemplateError>::err(
		    makeDepthError(ifLoc, "template block nesting", limits.maxBlockDepth));
	}
	auto firstCond = parseConditionTokens(headerTokens, "if", limits);
	if (!firstCond) {
		return util::Result<NodePtr, TemplateError>::err(std::move(firstCond).error());
	}

	++index;
	IfNode ifNode;
	ExprPtr currentCond = std::move(firstCond).value();
	bool inElse = false;
	bool finished = false;

	while (!finished) {
		auto branch = parseBlock(chunks, index, true, false, blockDepth + 1U, limits);
		if (!branch) {
			return util::Result<NodePtr, TemplateError>::err(std::move(branch).error());
		}
		BlockParseResult parsedBranch = std::move(branch).value();

		if (inElse) {
			ifNode.elseBody = std::move(parsedBranch.nodes);
		} else {
			ifNode.branches.push_back(
			    IfBranch{.condition = std::move(currentCond), .body = std::move(parsedBranch.nodes)});
		}

		if (parsedBranch.stop == StopReason::EndOfInput) {
			return util::Result<NodePtr, TemplateError>::err(
			    makeError(ifLoc, "unclosed 'if' block (missing '{% endif %}')"));
		}

		if (auto err = handleIfStopBranch(parsedBranch, currentCond, inElse, finished, limits); err.has_value()) {
			return util::Result<NodePtr, TemplateError>::err(std::move(*err));
		}
	}

	auto node = std::make_unique<Node>();
	node->loc = ifLoc;
	node->kind = std::move(ifNode);
	return util::Result<NodePtr, TemplateError>::ok(std::move(node));
}

util::Result<NodePtr, TemplateError> parseForStatement(const std::vector<Chunk>& chunks, std::size_t& index,
    const std::vector<Token>& headerTokens, SourceLoc forLoc, std::size_t blockDepth, const TemplateLimits& limits) {
	if (blockDepth >= limits.maxBlockDepth) {
		return util::Result<NodePtr, TemplateError>::err(
		    makeDepthError(forLoc, "template block nesting", limits.maxBlockDepth));
	}
	ExprParser forParser{headerTokens, limits.maxExprDepth};
	forParser.advance(); // consume 'for'

	const Token& varTok = forParser.peek();
	if (varTok.kind != TokenKind::Ident) {
		return util::Result<NodePtr, TemplateError>::err(
		    makeError(varTok.loc, "expected loop variable name after 'for'"));
	}
	std::string itemName = forParser.advance().text;

	if (!forParser.match(TokenKind::KwIn)) {
		return util::Result<NodePtr, TemplateError>::err(
		    makeError(forParser.peek().loc, "expected 'in' after loop variable"));
	}

	auto iterable = forParser.parseExpr();
	if (!iterable) {
		return util::Result<NodePtr, TemplateError>::err(std::move(iterable).error());
	}
	if (!forParser.atEnd()) {
		const Token& extra = forParser.peek();
		return util::Result<NodePtr, TemplateError>::err(
		    makeError(extra.loc, "unexpected token '" + extra.text + "' in 'for' header"));
	}

	++index;
	auto body = parseBlock(chunks, index, false, true, blockDepth + 1U, limits);
	if (!body) {
		return util::Result<NodePtr, TemplateError>::err(std::move(body).error());
	}
	BlockParseResult parsedBody = std::move(body).value();
	if (parsedBody.stop != StopReason::Endfor) {
		return util::Result<NodePtr, TemplateError>::err(
		    makeError(forLoc, "unclosed 'for' block (missing '{% endfor %}')"));
	}

	auto node = std::make_unique<Node>();
	node->loc = forLoc;
	node->kind = ForNode{
	    .itemName = std::move(itemName), .iterable = std::move(iterable).value(), .body = std::move(parsedBody.nodes)};
	return util::Result<NodePtr, TemplateError>::ok(std::move(node));
}

util::Result<NodePtr, TemplateError> parseSetStatement(
    const std::vector<Token>& headerTokens, SourceLoc setLoc, const TemplateLimits& limits) {
	ExprParser setParser{headerTokens, limits.maxExprDepth};
	setParser.advance(); // consume 'set'

	const Token& varTok = setParser.peek();
	if (varTok.kind != TokenKind::Ident) {
		return util::Result<NodePtr, TemplateError>::err(makeError(varTok.loc, "expected variable name after 'set'"));
	}
	std::string varName = setParser.advance().text;

	if (!setParser.match(TokenKind::Equal)) {
		return util::Result<NodePtr, TemplateError>::err(
		    makeError(setParser.peek().loc, "expected '=' after variable name in 'set'"));
	}

	auto valueExpr = setParser.parseExpr();
	if (!valueExpr) {
		return util::Result<NodePtr, TemplateError>::err(std::move(valueExpr).error());
	}
	if (!setParser.atEnd()) {
		const Token& extra = setParser.peek();
		return util::Result<NodePtr, TemplateError>::err(
		    makeError(extra.loc, "unexpected token '" + extra.text + "' in 'set' statement"));
	}

	auto node = std::make_unique<Node>();
	node->loc = setLoc;
	node->kind = SetNode{.varName = std::move(varName), .value = std::move(valueExpr).value()};
	return util::Result<NodePtr, TemplateError>::ok(std::move(node));
}

bool isBlockCloserToken(TokenKind kind) {
	return kind == TokenKind::KwElif || kind == TokenKind::KwElse || kind == TokenKind::KwEndif ||
	    kind == TokenKind::KwEndfor;
}

void appendTextNodeIfNonEmpty(const Chunk& chunk, std::vector<NodePtr>& nodes) {
	if (chunk.content.empty()) {
		return;
	}
	auto node = std::make_unique<Node>();
	node->loc = chunk.loc;
	node->kind = TextNode{.text = chunk.content};
	nodes.push_back(std::move(node));
}

util::Result<BlockParseResult, TemplateError> finishBlockCloser(const std::vector<Token>& tokens, SourceLoc loc,
    bool allowIfClosers, bool allowForCloser, std::size_t& index, BlockParseResult& result) {
	const TokenKind head = tokens[0].kind;
	if (head == TokenKind::KwEndfor) {
		if (!allowForCloser) {
			return util::Result<BlockParseResult, TemplateError>::err(
			    makeError(loc, "unexpected 'endfor' without matching 'for'"));
		}
		if (tokens.size() > 2) {
			return util::Result<BlockParseResult, TemplateError>::err(
			    makeError(tokens[1].loc, "unexpected token after 'endfor'"));
		}
		result.stop = StopReason::Endfor;
	} else {
		if (!allowIfClosers) {
			return util::Result<BlockParseResult, TemplateError>::err(
			    makeError(loc, "unexpected '" + tokens[0].text + "' without matching 'if'"));
		}
		result.stop = ifCloserStopReason(head);
	}
	result.stopTokens = tokens;
	result.stopLoc = loc;
	++index;
	return util::Result<BlockParseResult, TemplateError>::ok(std::move(result));
}

util::Result<NodePtr, TemplateError> parseStatementNode(const std::vector<Chunk>& chunks, std::size_t& index,
    const std::vector<Token>& tokens, SourceLoc loc, std::size_t blockDepth, const TemplateLimits& limits) {
	const TokenKind head = tokens[0].kind;
	if (head == TokenKind::KwIf) {
		return parseIfStatement(chunks, index, tokens, loc, blockDepth, limits);
	}
	if (head == TokenKind::KwFor) {
		return parseForStatement(chunks, index, tokens, loc, blockDepth, limits);
	}
	if (head == TokenKind::KwSet) {
		auto node = parseSetStatement(tokens, loc, limits);
		if (node) {
			++index;
		}
		return node;
	}
	return util::Result<NodePtr, TemplateError>::err(makeError(loc, "unknown statement '" + tokens[0].text + "'"));
}

util::Result<BlockParseResult, TemplateError> parseBlock(const std::vector<Chunk>& chunks, std::size_t& index,
    bool allowIfClosers, bool allowForCloser, std::size_t blockDepth, const TemplateLimits& limits) {
	BlockParseResult result;

	while (index < chunks.size()) {
		const Chunk& chunk = chunks[index];

		if (chunk.kind == ChunkKind::Text) {
			appendTextNodeIfNonEmpty(chunk, result.nodes);
			++index;
			continue;
		}

		if (chunk.kind == ChunkKind::Expression) {
			auto exprNode = parseExpressionNode(chunk, limits);
			if (!exprNode) {
				return util::Result<BlockParseResult, TemplateError>::err(std::move(exprNode).error());
			}
			result.nodes.push_back(std::move(exprNode).value());
			++index;
			continue;
		}

		auto lexed = lexExpression(chunk.content, chunk.loc);
		if (!lexed) {
			return util::Result<BlockParseResult, TemplateError>::err(std::move(lexed).error());
		}
		const auto& tokens = lexed.value();
		if (tokens.empty() || tokens[0].kind == TokenKind::End) {
			return util::Result<BlockParseResult, TemplateError>::err(
			    makeError(chunk.loc, "empty '{% %}' statement tag"));
		}

		if (isBlockCloserToken(tokens[0].kind)) {
			return finishBlockCloser(tokens, chunk.loc, allowIfClosers, allowForCloser, index, result);
		}

		auto stmtNode = parseStatementNode(chunks, index, tokens, chunk.loc, blockDepth, limits);
		if (!stmtNode) {
			return util::Result<BlockParseResult, TemplateError>::err(std::move(stmtNode).error());
		}
		result.nodes.push_back(std::move(stmtNode).value());
	}

	return util::Result<BlockParseResult, TemplateError>::ok(std::move(result));
}

// ============================================================================
// Stage 4: Evaluator & Built-in Filters
// ============================================================================

bool isKnownFilterName(std::string_view name) {
	return name == "upper" || name == "lower" || name == "trim" || name == "title" || name == "replace" ||
	    name == "prefix" || name == "suffix" || name == "join" || name == "first" || name == "last" ||
	    name == "length" || name == "sort" || name == "unique" || name == "regexReplace" || name == "regexExtract" ||
	    name == "toInt" || name == "toString" || name == "min" || name == "max";
}

util::Result<std::optional<std::string>, TemplateError> boundedToString(
    const TemplateValue& value, std::size_t maxBytes, SourceLoc loc) {
	if (!value.isList()) {
		return util::Result<std::optional<std::string>, TemplateError>::ok(value.toString());
	}

	const std::vector<std::string>& list = value.asList();
	constexpr std::string_view sep = ", ";
	std::string joined;
	for (std::size_t i = 0U; i < list.size(); ++i) {
		if (i > 0U) {
			if (!canFitBytes(joined.size(), sep.size(), maxBytes)) {
				return util::Result<std::optional<std::string>, TemplateError>::err(
				    makeSizeError(loc, "template value", maxBytes));
			}
			joined.append(sep);
		}
		if (!canFitBytes(joined.size(), list[i].size(), maxBytes)) {
			return util::Result<std::optional<std::string>, TemplateError>::err(
			    makeSizeError(loc, "template value", maxBytes));
		}
		joined.append(list[i]);
	}
	return util::Result<std::optional<std::string>, TemplateError>::ok(std::move(joined));
}

util::Result<std::string, TemplateError> requireStringArg(const std::vector<TemplateValue>& args, std::size_t idx,
    const std::string& filterName, std::size_t maxValueBytes, SourceLoc loc) {
	auto strRes = boundedToString(args[idx], maxValueBytes, loc);
	if (!strRes) {
		return util::Result<std::string, TemplateError>::err(std::move(strRes).error());
	}
	auto& strOpt = strRes.value();
	if (!strOpt.has_value()) {
		return util::Result<std::string, TemplateError>::err(
		    makeError(loc, "filter '" + filterName + "' argument cannot be undefined"));
	}
	return util::Result<std::string, TemplateError>::ok(std::move(*strOpt));
}

std::optional<TemplateError> checkArgCount(
    const std::vector<TemplateValue>& args, std::size_t expected, const std::string& filterName, SourceLoc loc) {
	if (args.size() != expected) {
		return makeError(loc, "filter '" + filterName + "' requires " + std::to_string(expected) + " argument(s)");
	}
	return std::nullopt;
}

util::Result<TemplateValue, TemplateError> evalToIntFilter(
    const TemplateValue& input, const std::vector<TemplateValue>& args, SourceLoc loc) {
	if (auto err = checkArgCount(args, 0, "toInt", loc); err.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
	}
	if (input.isInt()) {
		return util::Result<TemplateValue, TemplateError>::ok(input);
	}
	if (!input.isString()) {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
	}
	std::string_view trimmed = input.asString();
	while (!trimmed.empty() && isWhitespaceChar(trimmed.front())) {
		trimmed.remove_prefix(1);
	}
	while (!trimmed.empty() && isWhitespaceChar(trimmed.back())) {
		trimmed.remove_suffix(1);
	}
	const auto parsed = parseSignedInt64(trimmed);
	return util::Result<TemplateValue, TemplateError>::ok(
	    parsed.has_value() ? TemplateValue{*parsed} : TemplateValue::undefined());
}

util::Result<TemplateValue, TemplateError> evalToStringFilter(
    const TemplateValue& input, const std::vector<TemplateValue>& args, std::size_t maxValueBytes, SourceLoc loc) {
	if (auto err = checkArgCount(args, 0, "toString", loc); err.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
	}
	auto strRes = boundedToString(input, maxValueBytes, loc);
	if (!strRes) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(strRes).error());
	}
	auto& strOpt = strRes.value();
	return util::Result<TemplateValue, TemplateError>::ok(
	    strOpt.has_value() ? TemplateValue{std::move(*strOpt)} : TemplateValue::undefined());
}

util::Result<TemplateValue, TemplateError> evalConversionOrOrderFilter(const std::string& name,
    const TemplateValue& input, const std::vector<TemplateValue>& args, std::size_t maxValueBytes, SourceLoc loc) {
	if (name == "toInt") {
		return evalToIntFilter(input, args, loc);
	}
	if (name == "toString") {
		return evalToStringFilter(input, args, maxValueBytes, loc);
	}

	// min / max
	if (auto err = checkArgCount(args, 1, name, loc); err.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
	}
	if (args[0].isUndefined()) {
		return util::Result<TemplateValue, TemplateError>::ok(input);
	}
	const auto cmp = input.compare(args[0]);
	if (!cmp.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(
		    makeError(loc, "incompatible operand types for '" + name + "'"));
	}
	const bool pickInput = (name == "min") ? (*cmp <= 0) : (*cmp >= 0);
	return util::Result<TemplateValue, TemplateError>::ok(pickInput ? input : args[0]);
}

std::string applyTitleCase(std::string str) {
	bool newWord = true;
	for (char& ch : str) {
		const auto uch = static_cast<unsigned char>(ch);
		if (std::isspace(uch) != 0) {
			newWord = true;
		} else if (newWord) {
			ch = static_cast<char>(std::toupper(uch));
			newWord = false;
		} else {
			ch = static_cast<char>(std::tolower(uch));
		}
	}
	return str;
}

std::string applyTrim(std::string_view inputStr) {
	std::size_t start = 0;
	while (start < inputStr.size() && isWhitespaceChar(inputStr[start])) {
		++start;
	}
	std::size_t end = inputStr.size();
	while (end > start && isWhitespaceChar(inputStr[end - 1])) {
		--end;
	}
	return std::string{inputStr.substr(start, end - start)};
}

util::Result<TemplateValue, TemplateError> evalReplaceFilter(
    const std::string& inputStr, const std::vector<TemplateValue>& args, std::size_t maxValueBytes, SourceLoc loc) {
	if (auto err = checkArgCount(args, 2, "replace", loc); err.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
	}
	auto from = requireStringArg(args, 0, "replace", maxValueBytes, loc);
	if (!from) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(from).error());
	}
	auto to = requireStringArg(args, 1, "replace", maxValueBytes, loc);
	if (!to) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(to).error());
	}
	const std::string_view needle = from.value();
	const std::string_view replacement = to.value();
	if (needle.empty()) {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{inputStr});
	}

	std::string out;
	std::size_t pos = 0U;
	while (pos < inputStr.size()) {
		const std::size_t found = inputStr.find(needle, pos);
		if (found == std::string::npos) {
			break;
		}
		const std::size_t sliceLen = found - pos;
		if (!canFitBytes(out.size(), sliceLen, maxValueBytes)) {
			return util::Result<TemplateValue, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
		}
		out.append(inputStr, pos, sliceLen);
		if (!canFitBytes(out.size(), replacement.size(), maxValueBytes)) {
			return util::Result<TemplateValue, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
		}
		out.append(replacement);
		pos = found + needle.size();
	}

	const std::size_t tailLen = inputStr.size() - pos;
	if (!canFitBytes(out.size(), tailLen, maxValueBytes)) {
		return util::Result<TemplateValue, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
	}
	out.append(inputStr, pos, tailLen);
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(out)});
}

util::Result<TemplateValue, TemplateError> evalZeroArgStringFilter(
    const std::string& name, const std::string& inputStr, const std::vector<TemplateValue>& args, SourceLoc loc) {
	if (auto err = checkArgCount(args, 0, name, loc); err.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
	}
	if (name == "trim") {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{applyTrim(inputStr)});
	}
	if (name == "title") {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{applyTitleCase(inputStr)});
	}
	std::string str = inputStr;
	const bool toUpper = (name == "upper");
	for (char& ch : str) {
		const auto uch = static_cast<unsigned char>(ch);
		ch = static_cast<char>(toUpper ? std::toupper(uch) : std::tolower(uch));
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(str)});
}

util::Result<TemplateValue, TemplateError> evalStringFilter(const std::string& name, const std::string& inputStr,
    const std::vector<TemplateValue>& args, std::size_t maxValueBytes, SourceLoc loc) {
	if (name == "upper" || name == "lower" || name == "trim" || name == "title") {
		return evalZeroArgStringFilter(name, inputStr, args, loc);
	}
	if (name == "replace") {
		return evalReplaceFilter(inputStr, args, maxValueBytes, loc);
	}
	if (auto err = checkArgCount(args, 1, name, loc); err.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
	}
	auto affix = requireStringArg(args, 0, name, maxValueBytes, loc);
	if (!affix) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(affix).error());
	}
	if (!canFitBytes(inputStr.size(), affix.value().size(), maxValueBytes)) {
		return util::Result<TemplateValue, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
	}
	if (name == "prefix") {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{affix.value() + inputStr});
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{inputStr + affix.value()});
}

util::Result<TemplateValue, TemplateError> evalJoinFilter(const std::vector<std::string>& list,
    const std::vector<TemplateValue>& args, std::size_t maxValueBytes, SourceLoc loc) {
	if (args.size() > 1) {
		return util::Result<TemplateValue, TemplateError>::err(makeError(loc, "filter 'join' accepts 0 or 1 argument"));
	}
	std::string sep = ", ";
	if (args.size() == 1) {
		auto sepStr = requireStringArg(args, 0, "join", maxValueBytes, loc);
		if (!sepStr) {
			return util::Result<TemplateValue, TemplateError>::err(std::move(sepStr).error());
		}
		sep = std::move(sepStr).value();
	}
	std::string joined;
	for (std::size_t i = 0U; i < list.size(); ++i) {
		if (i > 0U) {
			if (!canFitBytes(joined.size(), sep.size(), maxValueBytes)) {
				return util::Result<TemplateValue, TemplateError>::err(
				    makeSizeError(loc, "template value", maxValueBytes));
			}
			joined.append(sep);
		}
		if (!canFitBytes(joined.size(), list[i].size(), maxValueBytes)) {
			return util::Result<TemplateValue, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
		}
		joined.append(list[i]);
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(joined)});
}

util::Result<TemplateValue, TemplateError> evalListFilter(const std::string& name, const TemplateValue& input,
    const std::vector<TemplateValue>& args, std::size_t maxValueBytes, SourceLoc loc) {
	if (!input.isList()) {
		return util::Result<TemplateValue, TemplateError>::err(
		    makeError(loc, "filter '" + name + "' requires a list input"));
	}

	if (name == "join") {
		return evalJoinFilter(input.asList(), args, maxValueBytes, loc);
	}

	if (auto err = checkArgCount(args, 0, name, loc); err.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
	}

	if (name == "length") {
		return util::Result<TemplateValue, TemplateError>::ok(
		    TemplateValue{static_cast<std::int64_t>(input.asList().size())});
	}
	if (name == "first") {
		return util::Result<TemplateValue, TemplateError>::ok(
		    input.asList().empty() ? TemplateValue::undefined() : TemplateValue{input.asList().front()});
	}
	if (name == "last") {
		return util::Result<TemplateValue, TemplateError>::ok(
		    input.asList().empty() ? TemplateValue::undefined() : TemplateValue{input.asList().back()});
	}
	if (name == "sort") {
		auto sorted = input.asList();
		std::ranges::sort(sorted);
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(sorted)});
	}

	std::vector<std::string> deduped;
	std::set<std::string_view> seen;
	for (const std::string& item : input.asList()) {
		if (seen.insert(item).second) {
			deduped.push_back(item);
		}
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(deduped)});
}

std::size_t utf8CodePointLength(std::string_view text, std::size_t pos) noexcept {
	if (pos >= text.size()) {
		return 0U;
	}
	std::size_t len = 1U;
	while (pos + len < text.size() && (static_cast<unsigned char>(text[pos + len]) & 0xC0U) == 0x80U) {
		++len;
	}
	return len;
}

std::optional<std::size_t> computeRewriteOutputSize(
    std::string_view rewrite, std::span<const re2::StringPiece> submatches, std::size_t maxRemaining) noexcept {
	std::size_t total = 0U;
	for (std::size_t i = 0U; i < rewrite.size(); ++i) {
		std::size_t pieceLen = 1U;
		if (rewrite[i] == '\\' && i + 1U < rewrite.size()) {
			++i;
			if (rewrite[i] >= '0' && rewrite[i] <= '9') {
				const auto group = static_cast<std::size_t>(rewrite[i] - '0');
				pieceLen = (group < submatches.size()) ? submatches[group].size() : 0U;
			}
		}
		if (!canFitBytes(total, pieceLen, maxRemaining)) {
			return std::nullopt;
		}
		total += pieceLen;
	}
	return total;
}

util::Result<std::string, TemplateError> boundedGlobalRegexReplace(std::string_view inputStr, const re2::RE2& regex,
    std::string_view repStr, std::size_t maxValueBytes, SourceLoc loc) {
	std::string rewriteErr;
	if (!regex.CheckRewriteString(repStr, &rewriteErr)) {
		return util::Result<std::string, TemplateError>::err(
		    makeError(loc, "invalid replacement string in 'regexReplace': " + rewriteErr));
	}

	const int maxSubmatch = re2::RE2::MaxSubmatch(repStr);
	const std::size_t submatchCount = static_cast<std::size_t>(std::max(0, maxSubmatch)) + 1U;
	std::vector<re2::StringPiece> submatches(submatchCount);

	std::string out;
	std::size_t searchPos = 0U;
	std::size_t copyPos = 0U;
	std::optional<std::size_t> lastNonEmptyEnd;

	while (searchPos <= inputStr.size()) {
		if (!regex.Match(inputStr, searchPos, inputStr.size(), re2::RE2::UNANCHORED, submatches.data(),
		        static_cast<int>(submatches.size()))) {
			break;
		}

		const std::size_t matchStart = (submatches[0].data() == nullptr)
		    ? searchPos
		    : static_cast<std::size_t>(submatches[0].data() - inputStr.data());
		const std::size_t matchLen = submatches[0].size();
		const std::size_t matchEnd = matchStart + matchLen;

		if (matchLen == 0U && lastNonEmptyEnd.has_value() && matchStart == *lastNonEmptyEnd) {
			if (searchPos == inputStr.size()) {
				break;
			}
			searchPos += utf8CodePointLength(inputStr, searchPos);
			continue;
		}

		const std::size_t prefixLen = matchStart - copyPos;
		if (!canFitBytes(out.size(), prefixLen, maxValueBytes)) {
			return util::Result<std::string, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
		}
		out.append(inputStr.substr(copyPos, prefixLen));

		if (!computeRewriteOutputSize(repStr, submatches, maxValueBytes - out.size()).has_value()) {
			return util::Result<std::string, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
		}
		if (!regex.Rewrite(&out, repStr, submatches.data(), static_cast<int>(submatches.size()))) {
			return util::Result<std::string, TemplateError>::err(
			    makeError(loc, "failed to apply replacement string in 'regexReplace'"));
		}

		copyPos = matchEnd;
		if (matchLen > 0U) {
			lastNonEmptyEnd = matchEnd;
			searchPos = matchEnd;
			continue;
		}

		lastNonEmptyEnd.reset();
		if (matchEnd == inputStr.size()) {
			break;
		}
		const std::size_t step = utf8CodePointLength(inputStr, matchEnd);
		if (!canFitBytes(out.size(), step, maxValueBytes)) {
			return util::Result<std::string, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
		}
		out.append(inputStr.substr(matchEnd, step));
		searchPos = matchEnd + step;
		copyPos = searchPos;
	}

	const std::size_t tailLen = inputStr.size() - copyPos;
	if (!canFitBytes(out.size(), tailLen, maxValueBytes)) {
		return util::Result<std::string, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
	}
	out.append(inputStr.substr(copyPos, tailLen));
	return util::Result<std::string, TemplateError>::ok(std::move(out));
}

util::Result<TemplateValue, TemplateError> evalRegexFilter(const std::string& name, const std::string& inputStr,
    const std::vector<TemplateValue>& args, std::size_t maxValueBytes, SourceLoc loc) {
	if (name == "regexReplace") {
		if (auto err = checkArgCount(args, 2, name, loc); err.has_value()) {
			return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
		}
		auto patStr = requireStringArg(args, 0, name, maxValueBytes, loc);
		if (!patStr) {
			return util::Result<TemplateValue, TemplateError>::err(std::move(patStr).error());
		}
		auto repStr = requireStringArg(args, 1, name, maxValueBytes, loc);
		if (!repStr) {
			return util::Result<TemplateValue, TemplateError>::err(std::move(repStr).error());
		}

		re2::RE2::Options options;
		options.set_log_errors(false);
		const re2::RE2 regex{patStr.value(), options};
		if (!regex.ok()) {
			return util::Result<TemplateValue, TemplateError>::err(
			    makeError(loc, "invalid regex in 'regexReplace': " + regex.error()));
		}

		auto replaced = boundedGlobalRegexReplace(inputStr, regex, repStr.value(), maxValueBytes, loc);
		if (!replaced) {
			return util::Result<TemplateValue, TemplateError>::err(std::move(replaced).error());
		}
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(replaced).value()});
	}

	// regexExtract
	if (args.empty() || args.size() > 2) {
		return util::Result<TemplateValue, TemplateError>::err(
		    makeError(loc, "filter 'regexExtract' requires 1 or 2 arguments"));
	}
	auto patStr = requireStringArg(args, 0, name, maxValueBytes, loc);
	if (!patStr) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(patStr).error());
	}

	std::int64_t groupIndex = 0;
	if (args.size() == 2) {
		if (!args[1].isInt()) {
			return util::Result<TemplateValue, TemplateError>::err(
			    makeError(loc, "'regexExtract' group index must be an integer"));
		}
		groupIndex = args[1].asInt();
	}

	re2::RE2::Options options;
	options.set_log_errors(false);
	const re2::RE2 regex{patStr.value(), options};
	if (!regex.ok()) {
		return util::Result<TemplateValue, TemplateError>::err(
		    makeError(loc, "invalid regex in 'regexExtract': " + regex.error()));
	}

	const int numGroups = regex.NumberOfCapturingGroups();
	if (groupIndex < 0 || groupIndex > numGroups) {
		return util::Result<TemplateValue, TemplateError>::err(makeError(loc,
		    "capture group " + std::to_string(groupIndex) + " out of range (regex has " + std::to_string(numGroups) +
		        " capturing group(s))"));
	}

	std::vector<re2::StringPiece> submatches(static_cast<std::size_t>(numGroups) + 1);
	if (!regex.Match(inputStr, 0, inputStr.size(), re2::RE2::UNANCHORED, submatches.data(),
	        static_cast<int>(submatches.size()))) {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
	}

	const re2::StringPiece matched = submatches[static_cast<std::size_t>(groupIndex)];
	if (matched.data() == nullptr) {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
	}
	if (matched.size() > maxValueBytes) {
		return util::Result<TemplateValue, TemplateError>::err(makeSizeError(loc, "template value", maxValueBytes));
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::string{matched.data(), matched.size()}});
}

util::Result<TemplateValue, TemplateError> evalOrderingComparison(
    BinaryOp op, const TemplateValue& lhs, const TemplateValue& rhs, SourceLoc loc) {
	const auto cmp = lhs.compare(rhs);
	if (!cmp.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(
		    makeError(loc, "incompatible operand types for ordering comparison"));
	}
	bool res = false;
	if (op == BinaryOp::Less) {
		res = (*cmp < 0);
	} else if (op == BinaryOp::LessEqual) {
		res = (*cmp <= 0);
	} else if (op == BinaryOp::Greater) {
		res = (*cmp > 0);
	} else {
		res = (*cmp >= 0);
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{res});
}

std::size_t estimateValueBytes(const TemplateValue& val) noexcept {
	if (val.isString()) {
		return val.asString().size();
	}
	if (val.isList()) {
		std::size_t total = 0U;
		for (const std::string& item : val.asList()) {
			total = saturatingAdd(total, saturatingAdd(sizeof(std::string), item.size()));
		}
		return total;
	}
	return 0U;
}

util::Result<TemplateValue, TemplateError> evalMembershipOp(
    BinaryOp op, const TemplateValue& lhs, const TemplateValue& rhs, std::size_t maxValueBytes, SourceLoc loc) {
	bool contained = false;
	auto needleRes = boundedToString(lhs, maxValueBytes, loc);
	if (!needleRes) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(needleRes).error());
	}
	if (const auto& needle = needleRes.value(); needle.has_value()) {
		if (rhs.isList()) {
			contained = std::ranges::find(rhs.asList(), *needle) != rhs.asList().end();
		} else if (rhs.isString()) {
			contained = rhs.asString().find(*needle) != std::string::npos;
		}
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{op == BinaryOp::In ? contained : !contained});
}

util::Result<TemplateValue, TemplateError> evalMatchesOp(
    const TemplateValue& lhs, const TemplateValue& rhs, std::size_t maxValueBytes, SourceLoc loc) {
	auto patternRes = boundedToString(rhs, maxValueBytes, loc);
	if (!patternRes) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(patternRes).error());
	}
	const auto& patternStr = patternRes.value();
	if (!patternStr.has_value()) {
		return util::Result<TemplateValue, TemplateError>::err(
		    makeError(loc, "'matches' regex pattern cannot be undefined"));
	}
	re2::RE2::Options options;
	options.set_log_errors(false);
	const re2::RE2 regex{*patternStr, options};
	if (!regex.ok()) {
		return util::Result<TemplateValue, TemplateError>::err(
		    makeError(loc, "invalid regex in 'matches': " + regex.error()));
	}
	auto subjectRes = boundedToString(lhs, maxValueBytes, loc);
	if (!subjectRes) {
		return util::Result<TemplateValue, TemplateError>::err(std::move(subjectRes).error());
	}
	const auto& subject = subjectRes.value();
	if (!subject.has_value()) {
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{false});
	}
	return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{re2::RE2::PartialMatch(*subject, regex)});
}

class Evaluator {
  public:
	Evaluator(const TemplateContext& ctx, const TemplateLimits& tplLimits) : context(&ctx), limits(&tplLimits) {}

	util::Result<std::string, TemplateError> renderNodes(const std::vector<NodePtr>& nodes) {
		std::string output;
		for (const NodePtr& node : nodes) {
			if (auto err = evalNode(*node, output); err.has_value()) {
				return util::Result<std::string, TemplateError>::err(std::move(*err));
			}
		}
		return util::Result<std::string, TemplateError>::ok(std::move(output));
	}

  private:
	std::optional<TemplateError> consumeEvalStep(SourceLoc loc) {
		if (evalSteps >= limits->maxEvalSteps) {
			return makeError(
			    loc, "template evaluation exceeded maximum of " + std::to_string(limits->maxEvalSteps) + " steps");
		}
		++evalSteps;
		return std::nullopt;
	}

	std::optional<TemplateError> appendOutput(std::string& output, std::string_view chunk, SourceLoc loc) const {
		if (!canFitBytes(output.size(), chunk.size(), limits->maxOutputBytes)) {
			return makeSizeError(loc, "template output", limits->maxOutputBytes);
		}
		output.append(chunk);
		return std::nullopt;
	}

	std::optional<TemplateError> storeVariable(const std::string& name, TemplateValue val, SourceLoc loc) {
		std::size_t oldBytes = 0U;
		if (const auto it = variables.find(name); it != variables.end()) {
			oldBytes = estimateValueBytes(it->second);
		}
		const std::size_t newBytes = estimateValueBytes(val);
		const std::size_t baseBytes = (oldBytes <= totalVariableBytes) ? (totalVariableBytes - oldBytes) : 0U;
		if (!canFitBytes(baseBytes, newBytes, limits->maxTotalVariableBytes)) {
			return makeSizeError(loc, "template variables", limits->maxTotalVariableBytes);
		}
		variables.insert_or_assign(name, std::move(val));
		totalVariableBytes = baseBytes + newBytes;
		return std::nullopt;
	}

	std::optional<TemplateError> evalNodeList(const std::vector<NodePtr>& nodes, std::string& output) {
		for (const NodePtr& child : nodes) {
			if (auto err = evalNode(*child, output); err.has_value()) {
				return err;
			}
		}
		return std::nullopt;
	}

	std::optional<TemplateError> evalIfNode(const IfNode& ifNode, SourceLoc loc, std::string& output) {
		for (const IfBranch& branch : ifNode.branches) {
			auto condVal = evalExpr(*branch.condition);
			if (!condVal) {
				return std::move(condVal).error();
			}
			if (condVal.value().isTruthy()) {
				if (blockDepth >= limits->maxBlockDepth) {
					return makeDepthError(loc, "template block nesting", limits->maxBlockDepth);
				}
				const DepthScope depthGuard{&blockDepth};
				return evalNodeList(branch.body, output);
			}
		}
		if (blockDepth >= limits->maxBlockDepth) {
			return makeDepthError(loc, "template block nesting", limits->maxBlockDepth);
		}
		const DepthScope depthGuard{&blockDepth};
		return evalNodeList(ifNode.elseBody, output);
	}

	std::optional<TemplateError> evalForNode(const ForNode& forNode, SourceLoc loc, std::string& output) {
		auto iterVal = evalExpr(*forNode.iterable);
		if (!iterVal) {
			return std::move(iterVal).error();
		}
		if (iterVal.value().isUndefined()) {
			return std::nullopt;
		}
		if (!iterVal.value().isList()) {
			return makeError(loc, "'for' loop requires a list iterable");
		}
		if (blockDepth >= limits->maxBlockDepth) {
			return makeDepthError(loc, "template block nesting", limits->maxBlockDepth);
		}
		const DepthScope depthGuard{&blockDepth};

		for (const std::string& item : iterVal.value().asList()) {
			if (auto stepErr = consumeEvalStep(loc); stepErr.has_value()) {
				return stepErr;
			}
			loopLocals.emplace_back(forNode.itemName, TemplateValue{item});
			auto err = evalNodeList(forNode.body, output);
			loopLocals.pop_back();
			if (err.has_value()) {
				return err;
			}
		}
		return std::nullopt;
	}

	std::optional<TemplateError> evalNode(const Node& node, std::string& output) {
		if (auto stepErr = consumeEvalStep(node.loc); stepErr.has_value()) {
			return stepErr;
		}
		if (const auto* textNode = std::get_if<TextNode>(&node.kind); textNode != nullptr) {
			return appendOutput(output, textNode->text, node.loc);
		}
		if (const auto* outNode = std::get_if<OutputNode>(&node.kind); outNode != nullptr) {
			auto val = evalExpr(*outNode->expr);
			if (!val) {
				return std::move(val).error();
			}
			auto strRes = boundedToString(val.value(), limits->maxValueBytes, node.loc);
			if (!strRes) {
				return std::move(strRes).error();
			}
			const auto& strOpt = strRes.value();
			if (!strOpt.has_value()) {
				return makeError(node.loc, "expression evaluated to undefined value");
			}
			return appendOutput(output, *strOpt, node.loc);
		}
		if (const auto* ifNode = std::get_if<IfNode>(&node.kind); ifNode != nullptr) {
			return evalIfNode(*ifNode, node.loc, output);
		}
		if (const auto* setNode = std::get_if<SetNode>(&node.kind); setNode != nullptr) {
			auto val = evalExpr(*setNode->value);
			if (!val) {
				return std::move(val).error();
			}
			return storeVariable(setNode->varName, std::move(val).value(), node.loc);
		}
		return evalForNode(std::get<ForNode>(node.kind), node.loc, output);
	}

	[[nodiscard]] TemplateValue lookupVariable(const std::vector<std::string>& path) const {
		if (path.empty()) {
			return TemplateValue::undefined();
		}
		if (path.size() == 1) {
			const std::string_view name = path[0];
			for (const auto& [localName, localVal] : std::views::reverse(loopLocals)) {
				if (localName == name) {
					return localVal;
				}
			}
			if (const auto it = variables.find(name); it != variables.end()) {
				return it->second;
			}
			return context->lookupTopLevel(name);
		}
		if (path.size() == 2 && path[0] == "props") {
			return context->lookupProp(path[1]);
		}
		return TemplateValue::undefined();
	}

	util::Result<TemplateValue, TemplateError> evalFilter(const FilterExpr& filter, SourceLoc loc) {
		auto inputRes = evalExpr(*filter.input);
		if (!inputRes) {
			return inputRes;
		}
		const TemplateValue input = std::move(inputRes).value();

		if (filter.filterName == "default") {
			if (filter.args.size() != 1) {
				return util::Result<TemplateValue, TemplateError>::err(
				    makeError(loc, "filter 'default' requires exactly 1 argument"));
			}
			return input.isEmptyOrUndefined() ? evalExpr(*filter.args[0])
			                                  : util::Result<TemplateValue, TemplateError>::ok(input);
		}

		if (!isKnownFilterName(filter.filterName)) {
			return util::Result<TemplateValue, TemplateError>::err(
			    makeError(loc, "unknown filter '" + filter.filterName + "'"));
		}

		std::vector<TemplateValue> args;
		args.reserve(filter.args.size());
		for (const ExprPtr& argExpr : filter.args) {
			auto argVal = evalExpr(*argExpr);
			if (!argVal) {
				return argVal;
			}
			args.push_back(std::move(argVal).value());
		}

		if (input.isUndefined()) {
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
		}

		const std::string& name = filter.filterName;
		if (name == "toInt" || name == "toString" || name == "min" || name == "max") {
			return evalConversionOrOrderFilter(name, input, args, limits->maxValueBytes, loc);
		}
		if (name == "join" || name == "first" || name == "last" || name == "sort" || name == "unique" ||
		    (name == "length" && input.isList())) {
			return evalListFilter(name, input, args, limits->maxValueBytes, loc);
		}

		auto inputStrRes = boundedToString(input, limits->maxValueBytes, loc);
		if (!inputStrRes) {
			return util::Result<TemplateValue, TemplateError>::err(std::move(inputStrRes).error());
		}
		const auto& inputStrOpt = inputStrRes.value();
		if (!inputStrOpt.has_value()) {
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
		}

		if (name == "length") {
			if (auto err = checkArgCount(args, 0, name, loc); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			return util::Result<TemplateValue, TemplateError>::ok(
			    TemplateValue{static_cast<std::int64_t>(inputStrOpt->size())});
		}

		if (name == "upper" || name == "lower" || name == "trim" || name == "title" || name == "replace" ||
		    name == "prefix" || name == "suffix") {
			return evalStringFilter(name, *inputStrOpt, args, limits->maxValueBytes, loc);
		}
		return evalRegexFilter(name, *inputStrOpt, args, limits->maxValueBytes, loc);
	}

	util::Result<TemplateValue, TemplateError> evalListLiteral(const ListExpr& listExpr) {
		std::vector<std::string> items;
		const std::size_t maxReserve = (limits->maxValueBytes / sizeof(std::string)) + 1U;
		items.reserve(std::min(listExpr.elements.size(), maxReserve));
		std::size_t totalBytes = 0U;
		for (const ExprPtr& elem : listExpr.elements) {
			auto val = evalExpr(*elem);
			if (!val) {
				return val;
			}
			auto strRes = boundedToString(val.value(), limits->maxValueBytes, elem->loc);
			if (!strRes) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(strRes).error());
			}
			auto& strOpt = strRes.value();
			if (!strOpt.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(
				    makeError(elem->loc, "list element cannot be undefined"));
			}
			const std::size_t elemCost = saturatingAdd(sizeof(std::string), strOpt->size());
			if (!canFitBytes(totalBytes, elemCost, limits->maxValueBytes)) {
				return util::Result<TemplateValue, TemplateError>::err(
				    makeSizeError(elem->loc, "template value", limits->maxValueBytes));
			}
			totalBytes += elemCost;
			items.push_back(std::move(*strOpt));
		}
		return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(items)});
	}

	util::Result<TemplateValue, TemplateError> evalShortCircuitBinary(const BinaryExpr& bin) {
		auto lhs = evalExpr(*bin.lhs);
		if (!lhs) {
			return lhs;
		}
		if (bin.op == BinaryOp::Fallback) {
			return !lhs.value().isEmptyOrUndefined() ? lhs : evalExpr(*bin.rhs);
		}
		if (bin.op == BinaryOp::Or) {
			if (lhs.value().isTruthy()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{true});
			}
			auto rhs = evalExpr(*bin.rhs);
			return rhs ? util::Result<TemplateValue, TemplateError>::ok(TemplateValue{rhs.value().isTruthy()}) : rhs;
		}
		if (!lhs.value().isTruthy()) {
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{false});
		}
		auto rhs = evalExpr(*bin.rhs);
		return rhs ? util::Result<TemplateValue, TemplateError>::ok(TemplateValue{rhs.value().isTruthy()}) : rhs;
	}

	util::Result<TemplateValue, TemplateError> evalBinaryExpr(const BinaryExpr& bin, SourceLoc loc) {
		if (bin.op == BinaryOp::Fallback || bin.op == BinaryOp::Or || bin.op == BinaryOp::And) {
			return evalShortCircuitBinary(bin);
		}

		auto lhsRes = evalExpr(*bin.lhs);
		if (!lhsRes) {
			return lhsRes;
		}
		auto rhsRes = evalExpr(*bin.rhs);
		if (!rhsRes) {
			return rhsRes;
		}

		const TemplateValue& lhs = lhsRes.value();
		const TemplateValue& rhs = rhsRes.value();

		if (bin.op == BinaryOp::Equal) {
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{lhs.equals(rhs)});
		}
		if (bin.op == BinaryOp::NotEqual) {
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{!lhs.equals(rhs)});
		}
		if (bin.op == BinaryOp::Less || bin.op == BinaryOp::LessEqual || bin.op == BinaryOp::Greater ||
		    bin.op == BinaryOp::GreaterEqual) {
			return evalOrderingComparison(bin.op, lhs, rhs, loc);
		}
		if (bin.op == BinaryOp::In || bin.op == BinaryOp::NotIn) {
			return evalMembershipOp(bin.op, lhs, rhs, limits->maxValueBytes, loc);
		}
		if (bin.op == BinaryOp::Matches) {
			return evalMatchesOp(lhs, rhs, limits->maxValueBytes, loc);
		}
		return util::Result<TemplateValue, TemplateError>::err(makeError(loc, "unsupported binary operator"));
	}

	util::Result<TemplateValue, TemplateError> evalExpr(const Expr& expr) {
		if (exprDepth >= limits->maxExprDepth) {
			return util::Result<TemplateValue, TemplateError>::err(
			    makeDepthError(expr.loc, "expression", limits->maxExprDepth));
		}
		const DepthScope depthGuard{&exprDepth};
		if (auto stepErr = consumeEvalStep(expr.loc); stepErr.has_value()) {
			return util::Result<TemplateValue, TemplateError>::err(std::move(*stepErr));
		}
		if (const auto* lit = std::get_if<LiteralExpr>(&expr.node); lit != nullptr) {
			return util::Result<TemplateValue, TemplateError>::ok(lit->value);
		}
		if (const auto* var = std::get_if<VariableExpr>(&expr.node); var != nullptr) {
			return util::Result<TemplateValue, TemplateError>::ok(lookupVariable(var->path));
		}
		if (const auto* listExpr = std::get_if<ListExpr>(&expr.node); listExpr != nullptr) {
			return evalListLiteral(*listExpr);
		}
		if (const auto* notExpr = std::get_if<UnaryNotExpr>(&expr.node); notExpr != nullptr) {
			auto val = evalExpr(*notExpr->operand);
			return val ? util::Result<TemplateValue, TemplateError>::ok(TemplateValue{!val.value().isTruthy()}) : val;
		}
		if (const auto* negExpr = std::get_if<UnaryNegExpr>(&expr.node); negExpr != nullptr) {
			auto val = evalExpr(*negExpr->operand);
			if (!val) {
				return val;
			}
			if (!val.value().isInt()) {
				return util::Result<TemplateValue, TemplateError>::err(
				    makeError(expr.loc, "unary '-' requires an integer operand"));
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{-val.value().asInt()});
		}
		if (const auto* filter = std::get_if<FilterExpr>(&expr.node); filter != nullptr) {
			return evalFilter(*filter, expr.loc);
		}
		return evalBinaryExpr(std::get<BinaryExpr>(expr.node), expr.loc);
	}

	const TemplateContext* context = nullptr;
	const TemplateLimits* limits = nullptr;
	std::map<std::string, TemplateValue, std::less<>> variables;
	std::vector<std::pair<std::string, TemplateValue>> loopLocals;
	std::size_t totalVariableBytes = 0U;
	std::size_t evalSteps = 0U;
	std::size_t blockDepth = 0U;
	std::size_t exprDepth = 0U;
};

} // namespace

std::string TemplateError::format() const {
	std::ostringstream out;
	out << "line " << line << ", col " << column << ": " << message;
	return out.str();
}

Template::Template(std::shared_ptr<const CompiledProgram> compiledProgram) : program(std::move(compiledProgram)) {}

util::Result<Template, TemplateError> Template::parse(std::string_view source, const TemplateLimits& limits) {
	auto chunks = scanChunks(source);
	if (!chunks) {
		return util::Result<Template, TemplateError>::err(std::move(chunks).error());
	}

	applyWhitespaceTrimming(chunks.value());

	std::size_t index = 0;
	auto parsed = parseBlock(chunks.value(), index, false, false, 0U, limits);
	if (!parsed) {
		return util::Result<Template, TemplateError>::err(std::move(parsed).error());
	}

	auto compiled = std::make_shared<CompiledProgram>();
	compiled->nodes = std::move(parsed.value().nodes);
	return util::Result<Template, TemplateError>::ok(Template{std::move(compiled)});
}

util::Result<std::string, TemplateError> Template::render(
    const TemplateContext& context, const TemplateLimits& limits) const {
	Evaluator evaluator{context, limits};
	return evaluator.renderNodes(program->nodes);
}

} // namespace rightstamp::templating
