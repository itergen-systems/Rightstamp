#include "templating/templateEngine.hpp"

#include "templating/templateValue.hpp"

#include <re2/re2.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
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

enum class BinaryOp {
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
	BinaryOp op;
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

enum class ChunkKind {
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

util::Result<std::vector<Chunk>, TemplateError> scanChunks(std::string_view source) {
	std::vector<Chunk> chunks;
	std::string textBuffer;
	SourceLoc textStartLoc{1, 1};
	std::size_t line = 1;
	std::size_t col = 1;
	std::size_t pos = 0;

	const auto flushText = [&]() {
		if (!textBuffer.empty()) {
			chunks.push_back(Chunk{ChunkKind::Text, std::move(textBuffer), textStartLoc, false, false});
			textBuffer.clear();
		}
	};

	while (pos < source.size()) {
		const std::string_view rest = source.substr(pos);

		// Literal delimiter escapes: \{\{, \}\}, \{\%, \%\}
		if (rest.starts_with(R"(\{\{)") || rest.starts_with(R"(\}\})") || rest.starts_with(R"(\{\%)") ||
			rest.starts_with(R"(\%\})")) {
			if (textBuffer.empty()) {
				textStartLoc = SourceLoc{line, col};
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
			const bool isExpr = rest[1] == '{';
			const std::string_view closeDelim = isExpr ? "}}" : "%}";
			const SourceLoc tagLoc{line, col};

			flushText();

			// Advance past opening `{{` or `{%`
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
				return util::Result<std::vector<Chunk>, TemplateError>::err(TemplateError{
					tagLoc.line, tagLoc.column, isExpr ? "unclosed '{{' expression tag" : "unclosed '{%' statement tag"});
			}

			std::size_t innerEnd = *closePos;
			bool trimRight = false;
			if (innerEnd > pos && source[innerEnd - 1] == '-') {
				trimRight = true;
				--innerEnd;
			}

			const SourceLoc innerLoc{line, col};
			std::string inner{source.substr(pos, innerEnd - pos)};

			// Advance line/col through closing delimiter
			const std::size_t afterClose = *closePos + closeDelim.size();
			while (pos < afterClose) {
				advanceLoc(source[pos], line, col);
				++pos;
			}

			chunks.push_back(Chunk{isExpr ? ChunkKind::Expression : ChunkKind::Statement,
								   std::move(inner),
								   innerLoc,
								   trimLeft,
								   trimRight});
			continue;
		}

		if (textBuffer.empty()) {
			textStartLoc = SourceLoc{line, col};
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

void applyWhitespaceTrimming(std::vector<Chunk>& chunks) {
	// Track whether a text chunk begins at column 0 of a line (chunk 0, or immediately after
	// a preceding standalone statement whose trailing newline was stripped).
	std::vector<bool> startsAtLineStart(chunks.size(), false);
	if (!chunks.empty()) {
		startsAtLineStart[0] = true;
	}

	// 1. Automatic standalone control-flow line stripping for `{% ... %}`
	for (std::size_t i = 0; i < chunks.size(); ++i) {
		if (chunks[i].kind != ChunkKind::Statement) {
			continue;
		}

		bool leftStandalone = false;
		std::size_t leftCutPos = 0;
		if (i == 0) {
			leftStandalone = true;
		} else if (chunks[i - 1].kind == ChunkKind::Text) {
			const std::string& prev = chunks[i - 1].content;
			const std::size_t lastLf = prev.rfind('\n');
			const std::size_t checkStart = (lastLf == std::string::npos) ? 0 : (lastLf + 1);
			if (lastLf != std::string::npos || startsAtLineStart[i - 1]) {
				leftStandalone = true;
				for (std::size_t k = checkStart; k < prev.size(); ++k) {
					if (!isHorizontalSpace(prev[k])) {
						leftStandalone = false;
						break;
					}
				}
				leftCutPos = checkStart;
			}
		}

		bool rightStandalone = false;
		std::size_t rightSkipCount = 0;
		if (i + 1 == chunks.size()) {
			rightStandalone = true;
		} else if (chunks[i + 1].kind == ChunkKind::Text) {
			const std::string& next = chunks[i + 1].content;
			std::size_t k = 0;
			while (k < next.size() && isHorizontalSpace(next[k])) {
				++k;
			}
			if (k < next.size() && next[k] == '\r' && k + 1 < next.size() && next[k + 1] == '\n') {
				rightStandalone = true;
				rightSkipCount = k + 2;
			} else if (k < next.size() && next[k] == '\n') {
				rightStandalone = true;
				rightSkipCount = k + 1;
			} else if (k == next.size() && i + 1 == chunks.size() - 1) {
				rightStandalone = true;
				rightSkipCount = k;
			}
		}

		if (leftStandalone && rightStandalone) {
			if (i > 0 && chunks[i - 1].kind == ChunkKind::Text) {
				chunks[i - 1].content.erase(leftCutPos);
			}
			if (i + 1 < chunks.size() && chunks[i + 1].kind == ChunkKind::Text) {
				chunks[i + 1].content.erase(0, rightSkipCount);
				startsAtLineStart[i + 1] = true;
			}
		}
	}

	// 2. Explicit `{{-` / `-}}` / `{%-` / `-%}` markers
	for (std::size_t i = 0; i < chunks.size(); ++i) {
		if (chunks[i].kind == ChunkKind::Text) {
			continue;
		}
		if (chunks[i].trimLeft && i > 0 && chunks[i - 1].kind == ChunkKind::Text) {
			std::string& prev = chunks[i - 1].content;
			while (!prev.empty() && isWhitespaceChar(prev.back())) {
				prev.pop_back();
			}
		}
		if (chunks[i].trimRight && i + 1 < chunks.size() && chunks[i + 1].kind == ChunkKind::Text) {
			std::string& next = chunks[i + 1].content;
			std::size_t k = 0;
			while (k < next.size() && isWhitespaceChar(next[k])) {
				++k;
			}
			next.erase(0, k);
		}
	}
}

// ============================================================================
// Stage 2: Expression Lexer & Recursive-Descent Parser
// ============================================================================

enum class TokenKind {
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

		const SourceLoc tokLoc{line, col};

		if (ch == '"' || ch == '\'') {
			const char quote = ch;
			advanceLoc(ch, line, col);
			++pos;

			std::string value;
			bool closed = false;
			while (pos < input.size()) {
				const char cur = input[pos];
				if (cur == '\\') {
					advanceLoc(cur, line, col);
					++pos;
					if (pos >= input.size()) {
						return util::Result<std::vector<Token>, TemplateError>::err(
							TemplateError{tokLoc.line, tokLoc.column, "unterminated escape in string literal"});
					}
					const char esc = input[pos];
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
							// Preserve unknown escapes (e.g. regex escapes like \d, \1, \s)
							value.push_back('\\');
							value.push_back(esc);
							break;
					}
					advanceLoc(esc, line, col);
					++pos;
					continue;
				}
				if (cur == quote) {
					advanceLoc(cur, line, col);
					++pos;
					closed = true;
					break;
				}
				value.push_back(cur);
				advanceLoc(cur, line, col);
				++pos;
			}

			if (!closed) {
				return util::Result<std::vector<Token>, TemplateError>::err(
					TemplateError{tokLoc.line, tokLoc.column, "unterminated string literal"});
			}
			tokens.push_back(Token{TokenKind::String, std::move(value), 0, tokLoc});
			continue;
		}

		if (std::isdigit(static_cast<unsigned char>(ch)) != 0) {
			const std::size_t start = pos;
			while (pos < input.size() && std::isdigit(static_cast<unsigned char>(input[pos])) != 0) {
				advanceLoc(input[pos], line, col);
				++pos;
			}
			const std::string_view slice = input.substr(start, pos - start);
			std::int64_t parsed = 0;
			const auto [ptr, ec] = std::from_chars(slice.data(), slice.data() + slice.size(), parsed);
			if (ec != std::errc{} || ptr != slice.data() + slice.size()) {
				return util::Result<std::vector<Token>, TemplateError>::err(
					TemplateError{tokLoc.line, tokLoc.column, "integer literal out of range"});
			}
			tokens.push_back(Token{TokenKind::Integer, std::string{slice}, parsed, tokLoc});
			continue;
		}

		if (std::isalpha(static_cast<unsigned char>(ch)) != 0 || ch == '_') {
			const std::size_t start = pos;
			while (pos < input.size() &&
				   (std::isalnum(static_cast<unsigned char>(input[pos])) != 0 || input[pos] == '_')) {
				advanceLoc(input[pos], line, col);
				++pos;
			}
			const std::string_view word = input.substr(start, pos - start);
			TokenKind kind = TokenKind::Ident;
			if (word == "true") {
				kind = TokenKind::KwTrue;
			} else if (word == "false") {
				kind = TokenKind::KwFalse;
			} else if (word == "if") {
				kind = TokenKind::KwIf;
			} else if (word == "elif") {
				kind = TokenKind::KwElif;
			} else if (word == "else") {
				kind = TokenKind::KwElse;
			} else if (word == "endif") {
				kind = TokenKind::KwEndif;
			} else if (word == "for") {
				kind = TokenKind::KwFor;
			} else if (word == "in") {
				kind = TokenKind::KwIn;
			} else if (word == "endfor") {
				kind = TokenKind::KwEndfor;
			} else if (word == "set") {
				kind = TokenKind::KwSet;
			} else if (word == "and") {
				kind = TokenKind::KwAnd;
			} else if (word == "or") {
				kind = TokenKind::KwOr;
			} else if (word == "not") {
				kind = TokenKind::KwNot;
			} else if (word == "matches") {
				kind = TokenKind::KwMatches;
			}
			tokens.push_back(Token{kind, std::string{word}, 0, tokLoc});
			continue;
		}

		const std::string_view rest = input.substr(pos);
		const auto emitTwoChar = [&](TokenKind kind) {
			tokens.push_back(Token{kind, std::string{rest.substr(0, 2)}, 0, tokLoc});
			advanceLoc(input[pos], line, col);
			++pos;
			advanceLoc(input[pos], line, col);
			++pos;
		};

		if (rest.starts_with("??")) {
			emitTwoChar(TokenKind::QuestionQuestion);
			continue;
		}
		if (rest.starts_with("==")) {
			emitTwoChar(TokenKind::EqualEqual);
			continue;
		}
		if (rest.starts_with("!=")) {
			emitTwoChar(TokenKind::BangEqual);
			continue;
		}
		if (rest.starts_with("<=")) {
			emitTwoChar(TokenKind::LessEqual);
			continue;
		}
		if (rest.starts_with(">=")) {
			emitTwoChar(TokenKind::GreaterEqual);
			continue;
		}

		TokenKind singleKind = TokenKind::End;
		switch (ch) {
			case '.':
				singleKind = TokenKind::Dot;
				break;
			case ',':
				singleKind = TokenKind::Comma;
				break;
			case '(':
				singleKind = TokenKind::LParen;
				break;
			case ')':
				singleKind = TokenKind::RParen;
				break;
			case '[':
				singleKind = TokenKind::LBracket;
				break;
			case ']':
				singleKind = TokenKind::RBracket;
				break;
			case '|':
				singleKind = TokenKind::Pipe;
				break;
			case '-':
				singleKind = TokenKind::Minus;
				break;
			case '=':
				singleKind = TokenKind::Equal;
				break;
			case '<':
				singleKind = TokenKind::Less;
				break;
			case '>':
				singleKind = TokenKind::Greater;
				break;
			default:
				return util::Result<std::vector<Token>, TemplateError>::err(
					TemplateError{tokLoc.line, tokLoc.column, std::string{"unexpected character '"} + ch + "'"});
		}

		tokens.push_back(Token{singleKind, std::string{1, ch}, 0, tokLoc});
		advanceLoc(ch, line, col);
		++pos;
	}

	tokens.push_back(Token{TokenKind::End, "", 0, SourceLoc{line, col}});
	return util::Result<std::vector<Token>, TemplateError>::ok(std::move(tokens));
}

class ExprParser {
public:
	explicit ExprParser(const std::vector<Token>& tokenList) : tokens(tokenList) {}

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
			auto combined = std::make_unique<Expr>();
			combined->loc = opLoc;
			combined->node = BinaryExpr{BinaryOp::Fallback, std::move(left).value(), std::move(right).value()};
			left = util::Result<ExprPtr, TemplateError>::ok(std::move(combined));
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
			auto combined = std::make_unique<Expr>();
			combined->loc = opLoc;
			combined->node = BinaryExpr{BinaryOp::Or, std::move(left).value(), std::move(right).value()};
			left = util::Result<ExprPtr, TemplateError>::ok(std::move(combined));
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
			auto combined = std::make_unique<Expr>();
			combined->loc = opLoc;
			combined->node = BinaryExpr{BinaryOp::And, std::move(left).value(), std::move(right).value()};
			left = util::Result<ExprPtr, TemplateError>::ok(std::move(combined));
		}
		return left;
	}

	util::Result<ExprPtr, TemplateError> parseNot() {
		if (peek().kind == TokenKind::KwNot) {
			const SourceLoc opLoc = advance().loc;
			auto operand = parseNot();
			if (!operand) {
				return operand;
			}
			auto node = std::make_unique<Expr>();
			node->loc = opLoc;
			node->node = UnaryNotExpr{std::move(operand).value()};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}
		return parseComparison();
	}

	util::Result<ExprPtr, TemplateError> parseComparison() {
		auto left = parseFilter();
		if (!left) {
			return left;
		}

		std::optional<BinaryOp> op;
		SourceLoc opLoc = peek().loc;

		switch (peek().kind) {
			case TokenKind::EqualEqual:
				op = BinaryOp::Equal;
				advance();
				break;
			case TokenKind::BangEqual:
				op = BinaryOp::NotEqual;
				advance();
				break;
			case TokenKind::Less:
				op = BinaryOp::Less;
				advance();
				break;
			case TokenKind::LessEqual:
				op = BinaryOp::LessEqual;
				advance();
				break;
			case TokenKind::Greater:
				op = BinaryOp::Greater;
				advance();
				break;
			case TokenKind::GreaterEqual:
				op = BinaryOp::GreaterEqual;
				advance();
				break;
			case TokenKind::KwIn:
				op = BinaryOp::In;
				advance();
				break;
			case TokenKind::KwMatches:
				op = BinaryOp::Matches;
				advance();
				break;
			case TokenKind::KwNot:
				if (peek(1).kind == TokenKind::KwIn) {
					op = BinaryOp::NotIn;
					advance();
					advance();
				}
				break;
			default:
				break;
		}

		if (op.has_value()) {
			auto right = parseFilter();
			if (!right) {
				return right;
			}
			auto combined = std::make_unique<Expr>();
			combined->loc = opLoc;
			combined->node = BinaryExpr{*op, std::move(left).value(), std::move(right).value()};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(combined));
		}

		return left;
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
					TemplateError{nameTok.loc.line, nameTok.loc.column, "expected filter name after '|'"});
			}
			std::string filterName = advance().text;

			std::vector<ExprPtr> args;
			if (match(TokenKind::LParen)) {
				if (peek().kind != TokenKind::RParen) {
					while (true) {
						auto arg = parseExpr();
						if (!arg) {
							return arg;
						}
						args.push_back(std::move(arg).value());
						if (!match(TokenKind::Comma)) {
							break;
						}
					}
				}
				if (!match(TokenKind::RParen)) {
					const Token& cur = peek();
					return util::Result<ExprPtr, TemplateError>::err(
						TemplateError{cur.loc.line, cur.loc.column, "expected ')' after filter arguments"});
				}
			}

			auto node = std::make_unique<Expr>();
			node->loc = nameTok.loc;
			node->node = FilterExpr{std::move(expr).value(), std::move(filterName), std::move(args)};
			expr = util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		return expr;
	}

	util::Result<ExprPtr, TemplateError> parseUnary() {
		if (peek().kind == TokenKind::Minus) {
			const SourceLoc loc = advance().loc;
			auto operand = parsePrimary();
			if (!operand) {
				return operand;
			}
			auto node = std::make_unique<Expr>();
			node->loc = loc;
			node->node = UnaryNegExpr{std::move(operand).value()};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}
		return parsePrimary();
	}

	util::Result<ExprPtr, TemplateError> parsePrimary() {
		const Token& tok = peek();

		if (tok.kind == TokenKind::String) {
			advance();
			auto node = std::make_unique<Expr>();
			node->loc = tok.loc;
			node->node = LiteralExpr{TemplateValue{tok.text}};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		if (tok.kind == TokenKind::Integer) {
			advance();
			auto node = std::make_unique<Expr>();
			node->loc = tok.loc;
			node->node = LiteralExpr{TemplateValue{tok.intVal}};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		if (tok.kind == TokenKind::KwTrue || tok.kind == TokenKind::KwFalse) {
			const bool val = (tok.kind == TokenKind::KwTrue);
			advance();
			auto node = std::make_unique<Expr>();
			node->loc = tok.loc;
			node->node = LiteralExpr{TemplateValue{val}};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		if (tok.kind == TokenKind::LBracket) {
			advance();
			std::vector<ExprPtr> elements;
			if (peek().kind != TokenKind::RBracket) {
				while (true) {
					auto elem = parseExpr();
					if (!elem) {
						return elem;
					}
					elements.push_back(std::move(elem).value());
					if (!match(TokenKind::Comma)) {
						break;
					}
				}
			}
			if (!match(TokenKind::RBracket)) {
				const Token& cur = peek();
				return util::Result<ExprPtr, TemplateError>::err(
					TemplateError{cur.loc.line, cur.loc.column, "expected ']' to close list literal"});
			}
			auto node = std::make_unique<Expr>();
			node->loc = tok.loc;
			node->node = ListExpr{std::move(elements)};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		if (tok.kind == TokenKind::LParen) {
			advance();
			auto inner = parseExpr();
			if (!inner) {
				return inner;
			}
			if (!match(TokenKind::RParen)) {
				const Token& cur = peek();
				return util::Result<ExprPtr, TemplateError>::err(
					TemplateError{cur.loc.line, cur.loc.column, "expected ')' to close parenthesised expression"});
			}
			return inner;
		}

		if (tok.kind == TokenKind::Ident) {
			std::vector<std::string> path;
			path.push_back(advance().text);
			while (match(TokenKind::Dot)) {
				const Token& member = peek();
				if (member.kind != TokenKind::Ident) {
					return util::Result<ExprPtr, TemplateError>::err(
						TemplateError{member.loc.line, member.loc.column, "expected property name after '.'"});
				}
				path.push_back(advance().text);
			}
			auto node = std::make_unique<Expr>();
			node->loc = tok.loc;
			node->node = VariableExpr{std::move(path)};
			return util::Result<ExprPtr, TemplateError>::ok(std::move(node));
		}

		return util::Result<ExprPtr, TemplateError>::err(
			TemplateError{tok.loc.line, tok.loc.column, "expected expression"});
	}

	const std::vector<Token>& tokens;
	std::size_t pos = 0;
};

// ============================================================================
// Stage 3: Statement / Block Parser
// ============================================================================

enum class StopReason {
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

util::Result<BlockParseResult, TemplateError> parseBlock(const std::vector<Chunk>& chunks,
														 std::size_t& index,
														 bool allowIfClosers,
														 bool allowForCloser) {
	BlockParseResult result;

	while (index < chunks.size()) {
		const Chunk& chunk = chunks[index];

		if (chunk.kind == ChunkKind::Text) {
			if (!chunk.content.empty()) {
				auto node = std::make_unique<Node>();
				node->loc = chunk.loc;
				node->kind = TextNode{chunk.content};
				result.nodes.push_back(std::move(node));
			}
			++index;
			continue;
		}

		if (chunk.kind == ChunkKind::Expression) {
			auto lexed = lexExpression(chunk.content, chunk.loc);
			if (!lexed) {
				return util::Result<BlockParseResult, TemplateError>::err(std::move(lexed).error());
			}
			ExprParser parser{lexed.value()};
			auto expr = parser.parseExpr();
			if (!expr) {
				return util::Result<BlockParseResult, TemplateError>::err(std::move(expr).error());
			}
			if (!parser.atEnd()) {
				const Token& extra = parser.peek();
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{extra.loc.line, extra.loc.column, "unexpected token '" + extra.text + "' in expression"});
			}

			auto node = std::make_unique<Node>();
			node->loc = chunk.loc;
			node->kind = OutputNode{std::move(expr).value()};
			result.nodes.push_back(std::move(node));
			++index;
			continue;
		}

		// Statement chunk: `{% ... %}`
		auto lexed = lexExpression(chunk.content, chunk.loc);
		if (!lexed) {
			return util::Result<BlockParseResult, TemplateError>::err(std::move(lexed).error());
		}

		const auto& tokens = lexed.value();
		if (tokens.empty() || tokens[0].kind == TokenKind::End) {
			return util::Result<BlockParseResult, TemplateError>::err(
				TemplateError{chunk.loc.line, chunk.loc.column, "empty '{% %}' statement tag"});
		}

		const TokenKind head = tokens[0].kind;
		if (head == TokenKind::KwElif || head == TokenKind::KwElse || head == TokenKind::KwEndif) {
			if (!allowIfClosers) {
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{chunk.loc.line, chunk.loc.column, "unexpected '" + tokens[0].text + "' without matching 'if'"});
			}
			result.stop = (head == TokenKind::KwElif)
							  ? StopReason::Elif
							  : (head == TokenKind::KwElse ? StopReason::Else : StopReason::Endif);
			result.stopTokens = tokens;
			result.stopLoc = chunk.loc;
			++index;
			return util::Result<BlockParseResult, TemplateError>::ok(std::move(result));
		}

		if (head == TokenKind::KwEndfor) {
			if (!allowForCloser) {
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{chunk.loc.line, chunk.loc.column, "unexpected 'endfor' without matching 'for'"});
			}
			if (tokens.size() > 2) {
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{tokens[1].loc.line, tokens[1].loc.column, "unexpected token after 'endfor'"});
			}
			result.stop = StopReason::Endfor;
			result.stopTokens = tokens;
			result.stopLoc = chunk.loc;
			++index;
			return util::Result<BlockParseResult, TemplateError>::ok(std::move(result));
		}

		if (head == TokenKind::KwIf) {
			const SourceLoc ifLoc = chunk.loc;
			ExprParser condParser{tokens};
			condParser.advance(); // consume 'if'
			auto firstCond = condParser.parseExpr();
			if (!firstCond) {
				return util::Result<BlockParseResult, TemplateError>::err(std::move(firstCond).error());
			}
			if (!condParser.atEnd()) {
				const Token& extra = condParser.peek();
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{extra.loc.line, extra.loc.column, "unexpected token '" + extra.text + "' in 'if' condition"});
			}

			++index;
			IfNode ifNode;
			ExprPtr currentCond = std::move(firstCond).value();
			bool inElse = false;

			while (true) {
				auto branch = parseBlock(chunks, index, true, false);
				if (!branch) {
					return branch;
				}
				BlockParseResult parsedBranch = std::move(branch).value();

				if (inElse) {
					ifNode.elseBody = std::move(parsedBranch.nodes);
				} else {
					ifNode.branches.push_back(IfBranch{std::move(currentCond), std::move(parsedBranch.nodes)});
				}

				if (parsedBranch.stop == StopReason::EndOfInput) {
					return util::Result<BlockParseResult, TemplateError>::err(
						TemplateError{ifLoc.line, ifLoc.column, "unclosed 'if' block (missing '{% endif %}')"});
				}

				if (parsedBranch.stop == StopReason::Endif) {
					if (parsedBranch.stopTokens.size() > 2) {
						const Token& extra = parsedBranch.stopTokens[1];
						return util::Result<BlockParseResult, TemplateError>::err(
							TemplateError{extra.loc.line, extra.loc.column, "unexpected token after 'endif'"});
					}
					break;
				}

				if (parsedBranch.stop == StopReason::Elif) {
					if (inElse) {
						return util::Result<BlockParseResult, TemplateError>::err(TemplateError{
							parsedBranch.stopLoc.line, parsedBranch.stopLoc.column, "'elif' cannot appear after 'else'"});
					}
					ExprParser elifParser{parsedBranch.stopTokens};
					elifParser.advance(); // consume 'elif'
					auto elifCond = elifParser.parseExpr();
					if (!elifCond) {
						return util::Result<BlockParseResult, TemplateError>::err(std::move(elifCond).error());
					}
					if (!elifParser.atEnd()) {
						const Token& extra = elifParser.peek();
						return util::Result<BlockParseResult, TemplateError>::err(TemplateError{
							extra.loc.line, extra.loc.column, "unexpected token '" + extra.text + "' in 'elif' condition"});
					}
					currentCond = std::move(elifCond).value();
					continue;
				}

				if (parsedBranch.stop == StopReason::Else) {
					if (inElse) {
						return util::Result<BlockParseResult, TemplateError>::err(TemplateError{
							parsedBranch.stopLoc.line, parsedBranch.stopLoc.column, "duplicate 'else' in 'if' block"});
					}
					if (parsedBranch.stopTokens.size() > 2) {
						const Token& extra = parsedBranch.stopTokens[1];
						return util::Result<BlockParseResult, TemplateError>::err(
							TemplateError{extra.loc.line, extra.loc.column, "unexpected token after 'else'"});
					}
					inElse = true;
					continue;
				}
			}

			auto node = std::make_unique<Node>();
			node->loc = ifLoc;
			node->kind = std::move(ifNode);
			result.nodes.push_back(std::move(node));
			continue;
		}

		if (head == TokenKind::KwFor) {
			const SourceLoc forLoc = chunk.loc;
			ExprParser forParser{tokens};
			forParser.advance(); // consume 'for'

			const Token& varTok = forParser.peek();
			if (varTok.kind != TokenKind::Ident) {
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{varTok.loc.line, varTok.loc.column, "expected loop variable name after 'for'"});
			}
			std::string itemName = forParser.advance().text;

			if (!forParser.match(TokenKind::KwIn)) {
				const Token& cur = forParser.peek();
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{cur.loc.line, cur.loc.column, "expected 'in' after loop variable"});
			}

			auto iterable = forParser.parseExpr();
			if (!iterable) {
				return util::Result<BlockParseResult, TemplateError>::err(std::move(iterable).error());
			}
			if (!forParser.atEnd()) {
				const Token& extra = forParser.peek();
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{extra.loc.line, extra.loc.column, "unexpected token '" + extra.text + "' in 'for' header"});
			}

			++index;
			auto body = parseBlock(chunks, index, false, true);
			if (!body) {
				return body;
			}
			BlockParseResult parsedBody = std::move(body).value();
			if (parsedBody.stop != StopReason::Endfor) {
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{forLoc.line, forLoc.column, "unclosed 'for' block (missing '{% endfor %}')"});
			}

			auto node = std::make_unique<Node>();
			node->loc = forLoc;
			node->kind = ForNode{std::move(itemName), std::move(iterable).value(), std::move(parsedBody.nodes)};
			result.nodes.push_back(std::move(node));
			continue;
		}

		if (head == TokenKind::KwSet) {
			const SourceLoc setLoc = chunk.loc;
			ExprParser setParser{tokens};
			setParser.advance(); // consume 'set'

			const Token& varTok = setParser.peek();
			if (varTok.kind != TokenKind::Ident) {
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{varTok.loc.line, varTok.loc.column, "expected variable name after 'set'"});
			}
			std::string varName = setParser.advance().text;

			if (!setParser.match(TokenKind::Equal)) {
				const Token& cur = setParser.peek();
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{cur.loc.line, cur.loc.column, "expected '=' after variable name in 'set'"});
			}

			auto valueExpr = setParser.parseExpr();
			if (!valueExpr) {
				return util::Result<BlockParseResult, TemplateError>::err(std::move(valueExpr).error());
			}
			if (!setParser.atEnd()) {
				const Token& extra = setParser.peek();
				return util::Result<BlockParseResult, TemplateError>::err(
					TemplateError{extra.loc.line, extra.loc.column, "unexpected token '" + extra.text + "' in 'set' statement"});
			}

			++index;
			auto node = std::make_unique<Node>();
			node->loc = setLoc;
			node->kind = SetNode{std::move(varName), std::move(valueExpr).value()};
			result.nodes.push_back(std::move(node));
			continue;
		}

		return util::Result<BlockParseResult, TemplateError>::err(
			TemplateError{chunk.loc.line, chunk.loc.column, "unknown statement '" + tokens[0].text + "'"});
	}

	return util::Result<BlockParseResult, TemplateError>::ok(std::move(result));
}

// ============================================================================
// Stage 4: Evaluator & Built-in Filters
// ============================================================================

class Evaluator {
public:
	explicit Evaluator(const TemplateContext& ctx) : context(ctx) {}

	util::Result<std::string, TemplateError> renderNodes(const std::vector<NodePtr>& nodes) {
		std::string output;
		for (const NodePtr& node : nodes) {
			auto err = evalNode(*node, output);
			if (err.has_value()) {
				return util::Result<std::string, TemplateError>::err(std::move(*err));
			}
		}
		return util::Result<std::string, TemplateError>::ok(std::move(output));
	}

private:
	std::optional<TemplateError> evalNode(const Node& node, std::string& output) {
		if (const auto* textNode = std::get_if<TextNode>(&node.kind); textNode != nullptr) {
			output.append(textNode->text);
			return std::nullopt;
		}

		if (const auto* outNode = std::get_if<OutputNode>(&node.kind); outNode != nullptr) {
			auto val = evalExpr(*outNode->expr);
			if (!val) {
				return std::move(val).error();
			}
			auto str = val.value().toString();
			if (!str.has_value()) {
				return TemplateError{node.loc.line, node.loc.column, "expression evaluated to undefined value"};
			}
			output.append(*str);
			return std::nullopt;
		}

		if (const auto* ifNode = std::get_if<IfNode>(&node.kind); ifNode != nullptr) {
			for (const IfBranch& branch : ifNode->branches) {
				auto condVal = evalExpr(*branch.condition);
				if (!condVal) {
					return std::move(condVal).error();
				}
				if (condVal.value().isTruthy()) {
					for (const NodePtr& child : branch.body) {
						if (auto err = evalNode(*child, output); err.has_value()) {
							return err;
						}
					}
					return std::nullopt;
				}
			}
			for (const NodePtr& child : ifNode->elseBody) {
				if (auto err = evalNode(*child, output); err.has_value()) {
					return err;
				}
			}
			return std::nullopt;
		}

		if (const auto* setNode = std::get_if<SetNode>(&node.kind); setNode != nullptr) {
			auto val = evalExpr(*setNode->value);
			if (!val) {
				return std::move(val).error();
			}
			variables.insert_or_assign(setNode->varName, std::move(val).value());
			return std::nullopt;
		}

		const auto& forNode = std::get<ForNode>(node.kind);
		auto iterVal = evalExpr(*forNode.iterable);
		if (!iterVal) {
			return std::move(iterVal).error();
		}
		if (iterVal.value().isUndefined()) {
			return std::nullopt;
		}
		if (!iterVal.value().isList()) {
			return TemplateError{
				node.loc.line, node.loc.column, "'for' loop requires a list iterable"};
		}

		for (const std::string& item : iterVal.value().asList()) {
			loopLocals.emplace_back(forNode.itemName, TemplateValue{item});
			for (const NodePtr& child : forNode.body) {
				if (auto err = evalNode(*child, output); err.has_value()) {
					loopLocals.pop_back();
					return err;
				}
			}
			loopLocals.pop_back();
		}

		return std::nullopt;
	}

	TemplateValue lookupVariable(const std::vector<std::string>& path) const {
		if (path.empty()) {
			return TemplateValue::undefined();
		}

		if (path.size() == 1) {
			const std::string_view name = path[0];
			for (auto it = loopLocals.rbegin(); it != loopLocals.rend(); ++it) {
				if (it->first == name) {
					return it->second;
				}
			}
			if (const auto it = variables.find(name); it != variables.end()) {
				return it->second;
			}
			return context.lookupTopLevel(name);
		}

		if (path.size() == 2 && path[0] == "props") {
			return context.lookupProp(path[1]);
		}

		return TemplateValue::undefined();
	}

	util::Result<TemplateValue, TemplateError> evalFilter(const FilterExpr& filter, SourceLoc loc) {
		auto inputRes = evalExpr(*filter.input);
		if (!inputRes) {
			return inputRes;
		}
		const TemplateValue input = std::move(inputRes).value();

		// `default(fallback)` evaluates lazily and handles undefined/empty
		if (filter.filterName == "default") {
			if (filter.args.size() != 1) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'default' requires exactly 1 argument"});
			}
			if (input.isEmptyOrUndefined()) {
				return evalExpr(*filter.args[0]);
			}
			return util::Result<TemplateValue, TemplateError>::ok(input);
		}

		// Evaluate arguments eagerly for all other filters
		std::vector<TemplateValue> args;
		args.reserve(filter.args.size());
		for (const ExprPtr& argExpr : filter.args) {
			auto argVal = evalExpr(*argExpr);
			if (!argVal) {
				return argVal;
			}
			args.push_back(std::move(argVal).value());
		}

		const auto requireArgCount = [&](std::size_t expected) -> std::optional<TemplateError> {
			if (args.size() != expected) {
				return TemplateError{loc.line,
									 loc.column,
									 "filter '" + filter.filterName + "' requires " + std::to_string(expected) +
										 " argument(s)"};
			}
			return std::nullopt;
		};

		const auto requireStringArg = [&](std::size_t idx) -> util::Result<std::string, TemplateError> {
			auto str = args[idx].toString();
			if (!str.has_value()) {
				return util::Result<std::string, TemplateError>::err(TemplateError{
					loc.line, loc.column, "filter '" + filter.filterName + "' argument cannot be undefined"});
			}
			return util::Result<std::string, TemplateError>::ok(std::move(*str));
		};

		// Propagate Undefined cleanly through transformations so `expr | upper | default(...)` works.
		if (input.isUndefined()) {
			if (filter.filterName == "upper" || filter.filterName == "lower" || filter.filterName == "trim" ||
				filter.filterName == "title" || filter.filterName == "replace" || filter.filterName == "prefix" ||
				filter.filterName == "suffix" || filter.filterName == "join" || filter.filterName == "first" ||
				filter.filterName == "last" || filter.filterName == "length" || filter.filterName == "sort" ||
				filter.filterName == "unique" || filter.filterName == "regexReplace" ||
				filter.filterName == "regexExtract" || filter.filterName == "toInt" ||
				filter.filterName == "toString" || filter.filterName == "min" || filter.filterName == "max") {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
			}
			return util::Result<TemplateValue, TemplateError>::err(
				TemplateError{loc.line, loc.column, "unknown filter '" + filter.filterName + "'"});
		}

		// Type conversion & comparison filters
		if (filter.filterName == "toInt") {
			if (auto err = requireArgCount(0); err.has_value()) {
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
			if (trimmed.empty()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
			}
			std::int64_t parsed = 0;
			const auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed);
			if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{parsed});
		}

		if (filter.filterName == "toString") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{*input.toString()});
		}

		if (filter.filterName == "min" || filter.filterName == "max") {
			if (auto err = requireArgCount(1); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			if (args[0].isUndefined()) {
				return util::Result<TemplateValue, TemplateError>::ok(input);
			}
			const auto cmp = input.compare(args[0]);
			if (!cmp.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "incompatible operand types for '" + filter.filterName + "'"});
			}
			const bool pickInput = (filter.filterName == "min") ? (*cmp <= 0) : (*cmp >= 0);
			return util::Result<TemplateValue, TemplateError>::ok(pickInput ? input : args[0]);
		}

		// String filters
		if (filter.filterName == "upper") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			std::string str = *input.toString();
			for (char& ch : str) {
				ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(str)});
		}

		if (filter.filterName == "lower") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			std::string str = *input.toString();
			for (char& ch : str) {
				ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(str)});
		}

		if (filter.filterName == "trim") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			std::string str = *input.toString();
			std::size_t start = 0;
			while (start < str.size() && isWhitespaceChar(str[start])) {
				++start;
			}
			std::size_t end = str.size();
			while (end > start && isWhitespaceChar(str[end - 1])) {
				--end;
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{str.substr(start, end - start)});
		}

		if (filter.filterName == "title") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			std::string str = *input.toString();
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
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(str)});
		}

		if (filter.filterName == "replace") {
			if (auto err = requireArgCount(2); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			auto from = requireStringArg(0);
			if (!from) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(from).error());
			}
			auto to = requireStringArg(1);
			if (!to) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(to).error());
			}
			std::string str = *input.toString();
			if (!from.value().empty()) {
				std::size_t pos = 0;
				while ((pos = str.find(from.value(), pos)) != std::string::npos) {
					str.replace(pos, from.value().size(), to.value());
					pos += to.value().size();
				}
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(str)});
		}

		if (filter.filterName == "prefix") {
			if (auto err = requireArgCount(1); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			auto pre = requireStringArg(0);
			if (!pre) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(pre).error());
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{pre.value() + *input.toString()});
		}

		if (filter.filterName == "suffix") {
			if (auto err = requireArgCount(1); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			auto suf = requireStringArg(0);
			if (!suf) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(suf).error());
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{*input.toString() + suf.value()});
		}

		// List & length filters
		if (filter.filterName == "join") {
			if (args.size() > 1) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'join' accepts 0 or 1 argument"});
			}
			std::string sep = ", ";
			if (args.size() == 1) {
				auto sepStr = requireStringArg(0);
				if (!sepStr) {
					return util::Result<TemplateValue, TemplateError>::err(std::move(sepStr).error());
				}
				sep = std::move(sepStr).value();
			}
			if (!input.isList()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'join' requires a list input"});
			}
			const auto& list = input.asList();
			std::string joined;
			for (std::size_t i = 0; i < list.size(); ++i) {
				if (i > 0) {
					joined.append(sep);
				}
				joined.append(list[i]);
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(joined)});
		}

		if (filter.filterName == "first") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			if (!input.isList()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'first' requires a list input"});
			}
			if (input.asList().empty()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{input.asList().front()});
		}

		if (filter.filterName == "last") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			if (!input.isList()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'last' requires a list input"});
			}
			if (input.asList().empty()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{input.asList().back()});
		}

		if (filter.filterName == "length") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			if (input.isList()) {
				return util::Result<TemplateValue, TemplateError>::ok(
					TemplateValue{static_cast<std::int64_t>(input.asList().size())});
			}
			return util::Result<TemplateValue, TemplateError>::ok(
				TemplateValue{static_cast<std::int64_t>(input.toString()->size())});
		}

		if (filter.filterName == "sort") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			if (!input.isList()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'sort' requires a list input"});
			}
			auto sorted = input.asList();
			std::sort(sorted.begin(), sorted.end());
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(sorted)});
		}

		if (filter.filterName == "unique") {
			if (auto err = requireArgCount(0); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			if (!input.isList()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'unique' requires a list input"});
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

		// RE2 Regex filters
		if (filter.filterName == "regexReplace") {
			if (auto err = requireArgCount(2); err.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(*err));
			}
			auto patStr = requireStringArg(0);
			if (!patStr) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(patStr).error());
			}
			auto repStr = requireStringArg(1);
			if (!repStr) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(repStr).error());
			}

			re2::RE2::Options options;
			options.set_log_errors(false);
			const re2::RE2 regex{patStr.value(), options};
			if (!regex.ok()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "invalid regex in 'regexReplace': " + regex.error()});
			}

			std::string str = *input.toString();
			re2::RE2::GlobalReplace(&str, regex, repStr.value());
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(str)});
		}

		if (filter.filterName == "regexExtract") {
			if (args.empty() || args.size() > 2) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "filter 'regexExtract' requires 1 or 2 arguments"});
			}
			auto patStr = requireStringArg(0);
			if (!patStr) {
				return util::Result<TemplateValue, TemplateError>::err(std::move(patStr).error());
			}
			std::int64_t groupIndex = 0;
			if (args.size() == 2) {
				if (!args[1].isInt()) {
					return util::Result<TemplateValue, TemplateError>::err(
						TemplateError{loc.line, loc.column, "'regexExtract' group index must be an integer"});
				}
				groupIndex = args[1].asInt();
			}

			re2::RE2::Options options;
			options.set_log_errors(false);
			const re2::RE2 regex{patStr.value(), options};
			if (!regex.ok()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line, loc.column, "invalid regex in 'regexExtract': " + regex.error()});
			}

			const int numGroups = regex.NumberOfCapturingGroups();
			if (groupIndex < 0 || groupIndex > numGroups) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{loc.line,
								  loc.column,
								  "capture group " + std::to_string(groupIndex) + " out of range (regex has " +
									  std::to_string(numGroups) + " capturing group(s))"});
			}

			const std::string str = *input.toString();
			std::vector<re2::StringPiece> submatches(static_cast<std::size_t>(numGroups) + 1);
			if (!regex.Match(str, 0, str.size(), re2::RE2::UNANCHORED, submatches.data(),
							 static_cast<int>(submatches.size()))) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
			}

			const re2::StringPiece matched = submatches[static_cast<std::size_t>(groupIndex)];
			if (matched.data() == nullptr) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue::undefined());
			}

			return util::Result<TemplateValue, TemplateError>::ok(
				TemplateValue{std::string{matched.data(), matched.size()}});
		}

		return util::Result<TemplateValue, TemplateError>::err(
			TemplateError{loc.line, loc.column, "unknown filter '" + filter.filterName + "'"});
	}

	util::Result<TemplateValue, TemplateError> evalExpr(const Expr& expr) {
		if (const auto* lit = std::get_if<LiteralExpr>(&expr.node); lit != nullptr) {
			return util::Result<TemplateValue, TemplateError>::ok(lit->value);
		}

		if (const auto* var = std::get_if<VariableExpr>(&expr.node); var != nullptr) {
			return util::Result<TemplateValue, TemplateError>::ok(lookupVariable(var->path));
		}

		if (const auto* listExpr = std::get_if<ListExpr>(&expr.node); listExpr != nullptr) {
			std::vector<std::string> items;
			items.reserve(listExpr->elements.size());
			for (const ExprPtr& elem : listExpr->elements) {
				auto val = evalExpr(*elem);
				if (!val) {
					return val;
				}
				auto str = val.value().toString();
				if (!str.has_value()) {
					return util::Result<TemplateValue, TemplateError>::err(
						TemplateError{elem->loc.line, elem->loc.column, "list element cannot be undefined"});
				}
				items.push_back(std::move(*str));
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{std::move(items)});
		}

		if (const auto* notExpr = std::get_if<UnaryNotExpr>(&expr.node); notExpr != nullptr) {
			auto val = evalExpr(*notExpr->operand);
			if (!val) {
				return val;
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{!val.value().isTruthy()});
		}

		if (const auto* negExpr = std::get_if<UnaryNegExpr>(&expr.node); negExpr != nullptr) {
			auto val = evalExpr(*negExpr->operand);
			if (!val) {
				return val;
			}
			if (!val.value().isInt()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{expr.loc.line, expr.loc.column, "unary '-' requires an integer operand"});
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{-val.value().asInt()});
		}

		if (const auto* filter = std::get_if<FilterExpr>(&expr.node); filter != nullptr) {
			return evalFilter(*filter, expr.loc);
		}

		const auto& bin = std::get<BinaryExpr>(expr.node);

		// Short-circuit operators
		if (bin.op == BinaryOp::Fallback) {
			auto lhs = evalExpr(*bin.lhs);
			if (!lhs) {
				return lhs;
			}
			if (!lhs.value().isEmptyOrUndefined()) {
				return lhs;
			}
			return evalExpr(*bin.rhs);
		}

		if (bin.op == BinaryOp::Or) {
			auto lhs = evalExpr(*bin.lhs);
			if (!lhs) {
				return lhs;
			}
			if (lhs.value().isTruthy()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{true});
			}
			auto rhs = evalExpr(*bin.rhs);
			if (!rhs) {
				return rhs;
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{rhs.value().isTruthy()});
		}

		if (bin.op == BinaryOp::And) {
			auto lhs = evalExpr(*bin.lhs);
			if (!lhs) {
				return lhs;
			}
			if (!lhs.value().isTruthy()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{false});
			}
			auto rhs = evalExpr(*bin.rhs);
			if (!rhs) {
				return rhs;
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{rhs.value().isTruthy()});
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
			const auto cmp = lhs.compare(rhs);
			if (!cmp.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{expr.loc.line, expr.loc.column, "incompatible operand types for ordering comparison"});
			}
			bool res = false;
			if (bin.op == BinaryOp::Less) {
				res = (*cmp < 0);
			} else if (bin.op == BinaryOp::LessEqual) {
				res = (*cmp <= 0);
			} else if (bin.op == BinaryOp::Greater) {
				res = (*cmp > 0);
			} else {
				res = (*cmp >= 0);
			}
			return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{res});
		}

		if (bin.op == BinaryOp::In || bin.op == BinaryOp::NotIn) {
			bool contained = false;
			const auto needle = lhs.toString();
			if (needle.has_value()) {
				if (rhs.isList()) {
					const auto& list = rhs.asList();
					contained = std::find(list.begin(), list.end(), *needle) != list.end();
				} else if (rhs.isString()) {
					contained = rhs.asString().find(*needle) != std::string::npos;
				}
			}
			return util::Result<TemplateValue, TemplateError>::ok(
				TemplateValue{bin.op == BinaryOp::In ? contained : !contained});
		}

		if (bin.op == BinaryOp::Matches) {
			const auto patternStr = rhs.toString();
			if (!patternStr.has_value()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{expr.loc.line, expr.loc.column, "'matches' regex pattern cannot be undefined"});
			}
			re2::RE2::Options options;
			options.set_log_errors(false);
			const re2::RE2 regex{*patternStr, options};
			if (!regex.ok()) {
				return util::Result<TemplateValue, TemplateError>::err(
					TemplateError{expr.loc.line, expr.loc.column, "invalid regex in 'matches': " + regex.error()});
			}
			const auto subject = lhs.toString();
			if (!subject.has_value()) {
				return util::Result<TemplateValue, TemplateError>::ok(TemplateValue{false});
			}
			return util::Result<TemplateValue, TemplateError>::ok(
				TemplateValue{re2::RE2::PartialMatch(*subject, regex)});
		}

		return util::Result<TemplateValue, TemplateError>::err(
			TemplateError{expr.loc.line, expr.loc.column, "unsupported binary operator"});
	}

	const TemplateContext& context;
	std::map<std::string, TemplateValue, std::less<>> variables;
	std::vector<std::pair<std::string, TemplateValue>> loopLocals;
};

} // namespace

std::string TemplateError::format() const {
	std::ostringstream out;
	out << "line " << line << ", col " << column << ": " << message;
	return out.str();
}

Template::Template(std::shared_ptr<const CompiledProgram> compiledProgram) : program(std::move(compiledProgram)) {}

util::Result<Template, TemplateError> Template::parse(std::string_view source) {
	auto chunks = scanChunks(source);
	if (!chunks) {
		return util::Result<Template, TemplateError>::err(std::move(chunks).error());
	}

	applyWhitespaceTrimming(chunks.value());

	std::size_t index = 0;
	auto parsed = parseBlock(chunks.value(), index, false, false);
	if (!parsed) {
		return util::Result<Template, TemplateError>::err(std::move(parsed).error());
	}

	auto compiled = std::make_shared<CompiledProgram>();
	compiled->nodes = std::move(parsed.value().nodes);
	return util::Result<Template, TemplateError>::ok(Template{std::move(compiled)});
}

util::Result<std::string, TemplateError> Template::render(const TemplateContext& context) const {
	Evaluator evaluator{context};
	return evaluator.renderNodes(program->nodes);
}

} // namespace rightstamp::templating
