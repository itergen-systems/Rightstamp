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

#include "templating/templateContext.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using rightstamp::templating::BuiltinVars;
using rightstamp::templating::Template;
using rightstamp::templating::TemplateContext;
using rightstamp::templating::TemplateLimits;
using rightstamp::util::PropertyMap;

namespace {

TemplateContext makeSampleContext() {
	BuiltinVars builtins;
	builtins.startYear = 2023;
	builtins.endYear = 2026;
	builtins.currentYear = 2026;
	builtins.firstCommitYear = 2023;
	builtins.lastCommitYear = 2025;
	builtins.originalComment = "NOTICE OF LICENCE AND COPYRIGHT\n"
	                           "Copyright (c) 2018-2023 Acme Technologies Ltd.\n"
	                           "Acme Holdings Ltd. (Est. 1998).";
	builtins.repoRelativePath = "src\\config\\configLoader.cpp";
	builtins.licenseName = "proprietary";
	builtins.repoName = "Rightstamp";
	builtins.authors = {"Alice", "Bob", "Alice"};

	PropertyMap props;
	props.insert_or_assign("owner", std::string{"Itergen Systems Ltd."});
	props.insert_or_assign("spdx", std::string{"MIT"});
	props.insert_or_assign("internal", true);
	props.insert_or_assign("yearFloor", std::int64_t{2020});
	props.insert_or_assign("tags", std::vector<std::string>{"core", "cpp"});
	// Intentionally collides with built-in `license` to test precedence vs `props.license`
	props.insert_or_assign("license", std::string{"CustomPropLicense"});

	return TemplateContext::build(builtins, props);
}

std::string repeatString(std::string_view unit, std::size_t count) {
	std::string out;
	out.reserve(unit.size() * count);
	for (std::size_t i = 0; i < count; ++i) {
		out.append(unit);
	}
	return out;
}

std::string renderOk(std::string_view src, const TemplateContext& ctx) {
	auto parsed = Template::parse(src);
	if (!parsed) {
		FAIL(parsed.error().format());
	}

	auto rendered = parsed.value().render(ctx);
	if (!rendered) {
		FAIL(rendered.error().format());
	}
	return rendered.value();
}

} // namespace

TEST_CASE("Template interpolates camelCase built-ins, props, and literal escapes", "[templating]") {
	const auto ctx = makeSampleContext();

	SECTION("built-in variables and props fallback lookup") {
		REQUIRE(renderOk("Copyright (c) {{ startYear }}-{{ endYear }} {{ props.owner }}", ctx) ==
		    "Copyright (c) 2023-2026 Itergen Systems Ltd.");
		REQUIRE(renderOk("Copyright (c) {{startYear}} {{owner}}", ctx) == "Copyright (c) 2023 Itergen Systems Ltd.");
		REQUIRE(renderOk("{{startYear}}-{{endYear}} ({{currentYear}}; git {{firstCommitYear}}-{{lastCommitYear}})",
		            ctx) == "2023-2026 (2026; git 2023-2025)");
		REQUIRE(renderOk("{{filepath}} | {{dir}} | {{filename}} | {{fileStem}} | {{fileExt}}", ctx) ==
		    "src/config/configLoader.cpp | src/config | configLoader.cpp | configLoader | cpp");
		REQUIRE(renderOk("{{project}} / {{license}} / {{props.license}}", ctx) ==
		    "Rightstamp / proprietary / CustomPropLicense");
		REQUIRE(renderOk("Authors: {{authors}}", ctx) == "Authors: Alice, Bob, Alice");
	}

	SECTION("props.project overrides repoName for project built-in") {
		BuiltinVars builtins;
		builtins.repoName = "repo-dir";
		PropertyMap props;
		props.insert_or_assign("project", std::string{"Custom Project Name"});
		const auto customCtx = TemplateContext::build(builtins, props);
		REQUIRE(renderOk("{{project}}", customCtx) == "Custom Project Name");
	}

	SECTION("escaped delimiters render literally while preserving other backslashes") {
		REQUIRE(renderOk(R"(Literal \{\{startYear\}\} and \{\% if \%\} and C:\foo\bar)", ctx) ==
		    R"(Literal {{startYear}} and {% if %} and C:\foo\bar)");
	}

	SECTION("preformatted years is not a built-in variable") {
		auto parsed = Template::parse("{{ years }}");
		REQUIRE(parsed.hasValue());
		REQUIRE_FALSE(parsed.value().render(ctx).hasValue());
	}
}

TEST_CASE("Template handles set, conditionals, loops, and whitespace stripping", "[templating]") {
	const auto ctx = makeSampleContext();

	SECTION("standalone control-flow and set lines leave no stray blank lines") {
		constexpr std::string_view tpl =
		    "{% set headerYear = originalComment | regexExtract('Copyright \\(c\\) (\\d{4})', 1) | toInt %}\n"
		    "{% set firstYear = headerYear ?? startYear %}\n"
		    "Copyright (c) {{ firstYear }}{% if endYear > firstYear %}-{{ endYear }}{% endif %} {{ props.owner }}\n"
		    "{% if props.spdx %}\n"
		    "SPDX-License-Identifier: {{ props.spdx }}\n"
		    "{% endif %}\n"
		    "{% if props.missing %}\n"
		    "Should not appear\n"
		    "{% endif %}\n";

		REQUIRE(renderOk(tpl, ctx) ==
		    "Copyright (c) 2018-2026 Itergen Systems Ltd.\n"
		    "SPDX-License-Identifier: MIT\n");
	}

	SECTION("set works inside if branches and shadows outer set values") {
		constexpr std::string_view tpl = "{% set label = 'initial' %}\n"
		                                 "{% if props.internal %}\n"
		                                 "{% set label = 'internal' %}\n"
		                                 "{% endif %}\n"
		                                 "{{ label }}";
		REQUIRE(renderOk(tpl, ctx) == "internal");
	}

	SECTION("if / elif / else and boolean operators") {
		constexpr std::string_view tpl =
		    "{% if startYear < 2020 %}old"
		    "{% elif startYear >= 2023 and props.internal and not props.missing %}modern-internal"
		    "{% else %}other{% endif %}";
		REQUIRE(renderOk(tpl, ctx) == "modern-internal");
	}

	SECTION("in, not in, and RE2 matches operators") {
		REQUIRE(renderOk("{% if 'cpp' in props.tags and 'rust' not in props.tags %}yes{% endif %}", ctx) == "yes");
		REQUIRE(renderOk("{% if 'config' in filepath and filepath matches '^src/.*\\.cpp$' %}matched{% endif %}",
		            ctx) == "matched");
	}

	SECTION("for loop over list and explicit trim markers") {
		constexpr std::string_view tpl = "Authors:\n"
		                                 "{% for a in authors | unique | sort %}\n"
		                                 "  - {{ a }}\n"
		                                 "{% endfor %}\n";
		REQUIRE(renderOk(tpl, ctx) ==
		    "Authors:\n"
		    "  - Alice\n"
		    "  - Bob\n");

		REQUIRE(renderOk("Hello   {{- ' ' -}}   World", ctx) == "Hello World");
	}
}

TEST_CASE(
    "Template supports camelCase filters, conversions, min/max, fallbacks, and RE2 regex operations", "[templating]") {
	const auto ctx = makeSampleContext();

	SECTION("string filters") {
		REQUIRE(renderOk("{{ '  hello world  ' | trim | title }}", ctx) == "Hello World");
		REQUIRE(renderOk("{{ 'Rightstamp' | upper }} / {{ 'Rightstamp' | lower }}", ctx) == "RIGHTSTAMP / rightstamp");
		REQUIRE(renderOk("{{ filename | replace('.cpp', '.hpp') | prefix('include/') | suffix('!') }}", ctx) ==
		    "include/configLoader.hpp!");
	}

	SECTION("list filters") {
		REQUIRE(renderOk("{{ authors | unique | sort | join(' & ') }}", ctx) == "Alice & Bob");
		REQUIRE(renderOk("{{ authors | first }} / {{ authors | last }} / {{ authors | length }}", ctx) ==
		    "Alice / Alice / 3");
		REQUIRE(renderOk("{{ 'abcde' | length }}", ctx) == "5");
	}

	SECTION("toInt, toString, min, and max filters") {
		REQUIRE(renderOk("{{ ' 2018 ' | toInt | min(startYear) }}", ctx) == "2018");
		REQUIRE(renderOk("{{ '2025' | toInt | min(startYear) }}", ctx) == "2023");
		REQUIRE(renderOk("{{ '2018' | toInt | max(endYear) }}", ctx) == "2026");
		REQUIRE(renderOk("{{ startYear | min(props.missing) }}", ctx) == "2023");
		REQUIRE(renderOk("{{ props.missing | min(startYear) | default(startYear) }}", ctx) == "2023");
		REQUIRE(renderOk("{{ 'not-a-number' | toInt | default(2026) }}", ctx) == "2026");
		REQUIRE(renderOk("{{ startYear | toString | prefix('Y') }}", ctx) == "Y2023");
	}

	SECTION("fallbacks via default filter and ?? operator") {
		REQUIRE(renderOk("{{ props.missing | default('Fallback') }}", ctx) == "Fallback");
		REQUIRE(renderOk("{{ '' | default('Fallback') }}", ctx) == "Fallback");
		REQUIRE(renderOk("{{ [] | default('EmptyList') }}", ctx) == "EmptyList");
		REQUIRE(renderOk("{{ props.missing ?? '' ?? props.owner }}", ctx) == "Itergen Systems Ltd.");
		REQUIRE(renderOk("{{ props.missing | upper | default('STILL_OK') }}", ctx) == "STILL_OK");
	}

	SECTION("RE2 regexReplace and regexExtract filters") {
		REQUIRE(renderOk(R"({{ filepath | regexReplace('^src/([^/]+)/(.+)\.cpp$', '\1::\2') }})", ctx) ==
		    "config::configLoader");
		REQUIRE(renderOk(R"({{ filepath | regexExtract('^src/([^/]+)/', 1) | upper }})", ctx) == "CONFIG");
		REQUIRE(renderOk(R"({{ filepath | regexExtract('^modules/([^/]+)/', 1) | default('core') }})", ctx) == "core");
	}
}

TEST_CASE("Template reports clear parse and render errors", "[templating]") {
	const auto ctx = makeSampleContext();

	SECTION("bare undefined variable fails strictly on render") {
		auto parsed = Template::parse("Copyright {{ yaers }}");
		REQUIRE(parsed.hasValue());
		auto rendered = parsed.value().render(ctx);
		REQUIRE_FALSE(rendered.hasValue());
		REQUIRE_FALSE(rendered.error().format().empty());
	}

	SECTION("syntax errors are rejected at parse time") {
		REQUIRE_FALSE(Template::parse("{{ unclosed").hasValue());
		REQUIRE_FALSE(Template::parse("{% if true %}no endif").hasValue());
		REQUIRE_FALSE(Template::parse("{% endif %}").hasValue());
		REQUIRE_FALSE(Template::parse("{% if true %}a{% else %}b{% else %}c{% endif %}").hasValue());
		REQUIRE_FALSE(Template::parse("{% if true %}a{% else %}b{% elif false %}c{% endif %}").hasValue());
		REQUIRE_FALSE(Template::parse("{% for x in authors %}no endfor").hasValue());
		REQUIRE_FALSE(Template::parse("{% set x 1 %}").hasValue());
		REQUIRE_FALSE(Template::parse("{% set 123 = 1 %}").hasValue());
		REQUIRE_FALSE(Template::parse("{{ props.owner | }}").hasValue());
	}

	SECTION("runtime filter and regex errors are reported cleanly") {
		auto badFilter = Template::parse("{{ owner | noSuchFilter }}");
		REQUIRE(badFilter.hasValue());
		REQUIRE_FALSE(badFilter.value().render(ctx).hasValue());

		auto badMin = Template::parse("{{ startYear | min('2020') }}");
		REQUIRE(badMin.hasValue());
		REQUIRE_FALSE(badMin.value().render(ctx).hasValue());

		auto badRegex = Template::parse("{{ filepath | regexReplace('[invalid', 'x') }}");
		REQUIRE(badRegex.hasValue());
		REQUIRE_FALSE(badRegex.value().render(ctx).hasValue());

		auto badGroup = Template::parse("{{ filepath | regexExtract('(src)', 3) }}");
		REQUIRE(badGroup.hasValue());
		REQUIRE_FALSE(badGroup.value().render(ctx).hasValue());
	}
}

TEST_CASE("Template enforces depth limits without crashing", "[templating]") {
	const auto ctx = makeSampleContext();

	SECTION("exact expression and block depth boundaries") {
		TemplateLimits small;
		small.maxExprDepth = 4;
		small.maxBlockDepth = 3;

		const std::string okParens = "{{ " + repeatString("(", 4) + "1" + repeatString(")", 4) + " }}";
		const std::string badParens = "{{ " + repeatString("(", 5) + "1" + repeatString(")", 5) + " }}";
		REQUIRE(Template::parse(okParens, small).hasValue());
		REQUIRE_FALSE(Template::parse(badParens, small).hasValue());

		const std::string okDefaultParens = "{{ " + repeatString("(", 64) + "1" + repeatString(")", 64) + " }}";
		const std::string badDefaultParens = "{{ " + repeatString("(", 65) + "1" + repeatString(")", 65) + " }}";
		REQUIRE(Template::parse(okDefaultParens).hasValue());
		REQUIRE_FALSE(Template::parse(badDefaultParens).hasValue());

		const std::string okBlocks = repeatString("{% if true %}", 3) + "x" + repeatString("{% endif %}", 3);
		const std::string badBlocks = repeatString("{% if true %}", 4) + "x" + repeatString("{% endif %}", 4);
		REQUIRE(Template::parse(okBlocks, small).hasValue());
		REQUIRE_FALSE(Template::parse(badBlocks, small).hasValue());

		const std::string okDefaultBlocks = repeatString("{% if true %}", 64) + "x" + repeatString("{% endif %}", 64);
		const std::string badDefaultBlocks = repeatString("{% if true %}", 65) + "x" + repeatString("{% endif %}", 65);
		REQUIRE(Template::parse(okDefaultBlocks).hasValue());
		REQUIRE_FALSE(Template::parse(badDefaultBlocks).hasValue());
	}

	SECTION("deep nesting and long left-associative chains fail cleanly at parse time") {
		const std::string parens = "{{ " + repeatString("(", 1000) + "1" + repeatString(")", 1000) + " }}";
		REQUIRE_FALSE(Template::parse(parens).hasValue());

		const std::string lists = "{{ " + repeatString("[", 1000) + "'a'" + repeatString("]", 1000) + " }}";
		REQUIRE_FALSE(Template::parse(lists).hasValue());

		const std::string nots = "{{ " + repeatString("not ", 6000) + "true }}";
		REQUIRE_FALSE(Template::parse(nots).hasValue());

		const std::string filterArgs =
		    "{{ " + repeatString("'a' | default(", 500) + "'b'" + repeatString(")", 500) + " }}";
		REQUIRE_FALSE(Template::parse(filterArgs).hasValue());

		const std::string ifs = repeatString("{% if true %}", 1500) + "x" + repeatString("{% endif %}", 1500);
		REQUIRE_FALSE(Template::parse(ifs).hasValue());

		const std::string fors = repeatString("{% for x in ['a'] %}", 1500) + "x" + repeatString("{% endfor %}", 1500);
		REQUIRE_FALSE(Template::parse(fors).hasValue());

		const std::string pipes = "{{ 'a'" + repeatString(" | upper", 5000) + " }}";
		REQUIRE_FALSE(Template::parse(pipes).hasValue());

		const std::string ors = "{{ false" + repeatString(" or false", 5000) + " }}";
		REQUIRE_FALSE(Template::parse(ors).hasValue());

		const std::string ands = "{{ true" + repeatString(" and true", 5000) + " }}";
		REQUIRE_FALSE(Template::parse(ands).hasValue());

		const std::string fallbacks = "{{ ''" + repeatString(" ?? ''", 5000) + " }}";
		REQUIRE_FALSE(Template::parse(fallbacks).hasValue());
	}

	SECTION("flat elif chain stays at block depth 1 and succeeds") {
		std::string tpl = "{% if false %}0";
		for (int i = 0; i < 80; ++i) {
			tpl += "{% elif false %}x";
		}
		tpl += "{% else %}ok{% endif %}";
		REQUIRE(renderOk(tpl, ctx) == "ok");
	}

	SECTION("64 nested if blocks with 64 nested parens at the innermost level succeeds") {
		const std::string tpl = repeatString("{% if true %}", 64) + "{{ " + repeatString("(", 64) + "'ok'" +
		    repeatString(")", 64) + " }}" + repeatString("{% endif %}", 64);
		REQUIRE(renderOk(tpl, ctx) == "ok");
	}

	SECTION("stricter render-time limits are enforced by evaluator") {
		auto nestedIfs = Template::parse("{% if true %}{% if true %}{% if true %}x{% endif %}{% endif %}{% endif %}");
		REQUIRE(nestedIfs.hasValue());
		TemplateLimits stricter;
		stricter.maxBlockDepth = 2;
		REQUIRE_FALSE(nestedIfs.value().render(ctx, stricter).hasValue());

		auto chainedNot = Template::parse("{{ not not not true }}");
		REQUIRE(chainedNot.hasValue());
		stricter.maxExprDepth = 2;
		REQUIRE_FALSE(chainedNot.value().render(ctx, stricter).hasValue());
	}
}

TEST_CASE("Template enforces output, value, variable storage, and step limits", "[templating]") {
	const auto ctx = makeSampleContext();

	SECTION("exact output byte limit via text and output expressions") {
		TemplateLimits limits;
		limits.maxOutputBytes = 8;

		auto okText = Template::parse("12345678");
		REQUIRE(okText.hasValue());
		REQUIRE(okText.value().render(ctx, limits).value() == "12345678");

		auto badText = Template::parse("123456789");
		REQUIRE(badText.hasValue());
		REQUIRE_FALSE(badText.value().render(ctx, limits).hasValue());

		auto okExpr = Template::parse("{{ '1234' }}{{ '5678' }}");
		REQUIRE(okExpr.hasValue());
		REQUIRE(okExpr.value().render(ctx, limits).value() == "12345678");

		auto badExpr = Template::parse("{{ '1234' }}{{ '56789' }}");
		REQUIRE(badExpr.hasValue());
		REQUIRE_FALSE(badExpr.value().render(ctx, limits).hasValue());
	}

	SECTION("suffix and prefix doubling bombs fail cleanly") {
		std::string suffixBomb = "{% set s = 'aaaaaaaaaaaaaaaa' %}\n";
		for (int i = 0; i < 34; ++i) {
			suffixBomb += "{% set s = s | suffix(s) %}\n";
		}
		suffixBomb += "{{ s }}";
		auto parsedSuffix = Template::parse(suffixBomb);
		REQUIRE(parsedSuffix.hasValue());
		REQUIRE_FALSE(parsedSuffix.value().render(ctx).hasValue());

		std::string prefixBomb = "{% set s = 'aaaaaaaaaaaaaaaa' %}\n";
		for (int i = 0; i < 34; ++i) {
			prefixBomb += "{% set s = s | prefix(s) %}\n";
		}
		prefixBomb += "{{ s }}";
		auto parsedPrefix = Template::parse(prefixBomb);
		REQUIRE(parsedPrefix.hasValue());
		REQUIRE_FALSE(parsedPrefix.value().render(ctx).hasValue());
	}

	SECTION("replace squaring and single-call expansion fail cleanly") {
		std::string sqBomb = "{% set s = 'aa' %}\n";
		for (int i = 0; i < 10; ++i) {
			sqBomb += "{% set s = s | replace('a', s) %}\n";
		}
		sqBomb += "{{ s }}";
		auto parsedSq = Template::parse(sqBomb);
		REQUIRE(parsedSq.hasValue());
		REQUIRE_FALSE(parsedSq.value().render(ctx).hasValue());

		const std::string singleCall =
		    "{{ '" + repeatString("a", 1000) + "' | replace('a', '" + repeatString("b", 2000) + "') }}";
		auto parsedSingle = Template::parse(singleCall);
		REQUIRE(parsedSingle.hasValue());
		REQUIRE_FALSE(parsedSingle.value().render(ctx).hasValue());
	}

	SECTION("regexReplace bounds expansion, validates rewrites, and matches RE2 behavior") {
		std::string reBomb = "{% set s = 'aaaaaaaaaaaaaaaa' %}\n";
		for (int i = 0; i < 20; ++i) {
			reBomb += "{% set s = s | regexReplace('(.*)', '\\\\1\\\\1') %}\n";
		}
		reBomb += "{{ s }}";
		auto parsedBomb = Template::parse(reBomb);
		REQUIRE(parsedBomb.hasValue());
		REQUIRE_FALSE(parsedBomb.value().render(ctx).hasValue());

		const std::string singleExpand =
		    "{{ '" + repeatString("a", 1000) + "' | regexReplace('a', '" + repeatString("b", 2000) + "') }}";
		auto parsedSingleExpand = Template::parse(singleExpand);
		REQUIRE(parsedSingleExpand.hasValue());
		REQUIRE_FALSE(parsedSingleExpand.value().render(ctx).hasValue());

		const std::string backrefBlowup =
		    "{{ '" + repeatString("a", 10000) + "' | regexReplace('(.*)', '" + repeatString("\\\\1", 200) + "') }}";
		auto parsedBackref = Template::parse(backrefBlowup);
		REQUIRE(parsedBackref.hasValue());
		REQUIRE_FALSE(parsedBackref.value().render(ctx).hasValue());

		const std::string emptyPatBlowup =
		    "{{ '" + repeatString("a", 1000) + "' | regexReplace('', '" + repeatString("b", 2000) + "') }}";
		auto parsedEmptyPat = Template::parse(emptyPatBlowup);
		REQUIRE(parsedEmptyPat.hasValue());
		REQUIRE_FALSE(parsedEmptyPat.value().render(ctx).hasValue());

		auto badRewrite = Template::parse(R"({{ 'abc' | regexReplace('(a)', '\9') }})");
		REQUIRE(badRewrite.hasValue());
		REQUIRE_FALSE(badRewrite.value().render(ctx).hasValue());

		REQUIRE(renderOk("{{ 'ab' | regexReplace('', 'X') }}", ctx) == "XaXbX");
		REQUIRE(renderOk("{{ 'ab' | regexReplace('a*', 'X') }}", ctx) == "XbX");
		REQUIRE(renderOk("{{ 'aa' | regexReplace('a*', 'X') }}", ctx) == "X");
		REQUIRE(renderOk("{{ 'a\xC3\xA9"
		                 "b' | regexReplace('', 'X') }}",
		            ctx) == "XaX\xC3\xA9XbX");
		REQUIRE(renderOk(R"({{ filepath | regexReplace('^src/([^/]+)/(.+)\.cpp$', '\1::\2') }})", ctx) ==
		    "config::configLoader");
	}

	SECTION("join, list literal, and list toString respect maxValueBytes") {
		TemplateLimits limits;
		limits.maxValueBytes = 64;

		auto joinTpl = Template::parse("{{ ['abcdefghij', 'abcdefghij', 'abcdefghij', 'abcdefghij'] | join('---') }}");
		REQUIRE(joinTpl.hasValue());
		REQUIRE_FALSE(joinTpl.value().render(ctx, limits).hasValue());

		auto listOutTpl = Template::parse("{{ ['abcdefghij', 'abcdefghij', 'abcdefghij', 'abcdefghij'] }}");
		REQUIRE(listOutTpl.hasValue());
		REQUIRE_FALSE(listOutTpl.value().render(ctx, limits).hasValue());

		auto listToStrTpl =
		    Template::parse("{{ ['abcdefghij', 'abcdefghij', 'abcdefghij', 'abcdefghij'] | toString }}");
		REQUIRE(listToStrTpl.hasValue());
		REQUIRE_FALSE(listToStrTpl.value().render(ctx, limits).hasValue());

		auto listLitTpl = Template::parse("{% set xs = ['12345678901234567890', '12345678901234567890'] %}{{ xs }}");
		REQUIRE(listLitTpl.hasValue());
		REQUIRE_FALSE(listLitTpl.value().render(ctx, limits).hasValue());
	}

	SECTION("variable storage cap rejects accumulation but reclaims overwritten variables") {
		TemplateLimits limits;
		limits.maxValueBytes = 100;
		limits.maxTotalVariableBytes = 60;

		const std::string forty(40, 'a');
		const std::string accumulateTpl = "{% set a = '" + forty + "' %}{% set b = '" + forty + "' %}{{ a }}";
		auto parsedAccum = Template::parse(accumulateTpl);
		REQUIRE(parsedAccum.hasValue());
		REQUIRE_FALSE(parsedAccum.value().render(ctx, limits).hasValue());

		const std::string overwriteTpl = "{% set a = '" + forty + "' %}{% set a = '" + forty + "' %}{{ a }}";
		auto parsedOverwrite = Template::parse(overwriteTpl);
		REQUIRE(parsedOverwrite.hasValue());
		auto renderedOverwrite = parsedOverwrite.value().render(ctx, limits);
		REQUIRE(renderedOverwrite.hasValue());
		REQUIRE(renderedOverwrite.value() == forty);
	}

	SECTION("nested for loop output and zero-output CPU bombs fail cleanly") {
		const std::string listDef = "{% set xs = ['0','1','2','3','4','5','6','7','8','9'] %}\n";
		std::string outputBomb = listDef;
		for (int i = 0; i < 10; ++i) {
			outputBomb += "{% for i" + std::to_string(i) + " in xs %}";
		}
		outputBomb += "abcdefghij";
		for (int i = 0; i < 10; ++i) {
			outputBomb += "{% endfor %}";
		}
		auto parsedOutBomb = Template::parse(outputBomb);
		REQUIRE(parsedOutBomb.hasValue());
		REQUIRE_FALSE(parsedOutBomb.value().render(ctx).hasValue());

		std::string setCpuBomb = listDef;
		for (int i = 0; i < 10; ++i) {
			setCpuBomb += "{% for i" + std::to_string(i) + " in xs %}";
		}
		setCpuBomb += "{% set x = i0 %}";
		for (int i = 0; i < 10; ++i) {
			setCpuBomb += "{% endfor %}";
		}
		auto parsedSetCpu = Template::parse(setCpuBomb);
		REQUIRE(parsedSetCpu.hasValue());
		REQUIRE_FALSE(parsedSetCpu.value().render(ctx).hasValue());

		std::string emptyCpuBomb = listDef;
		for (int i = 0; i < 10; ++i) {
			emptyCpuBomb += "{% for i" + std::to_string(i) + " in xs %}";
		}
		for (int i = 0; i < 10; ++i) {
			emptyCpuBomb += "{% endfor %}";
		}
		auto parsedEmptyCpu = Template::parse(emptyCpuBomb);
		REQUIRE(parsedEmptyCpu.hasValue());
		REQUIRE_FALSE(parsedEmptyCpu.value().render(ctx).hasValue());
	}

	SECTION("large context originalComment can still be queried with regexExtract") {
		BuiltinVars builtins;
		builtins.originalComment = "Copyright (c) 2019 Acme " + std::string(10000, 'x');
		const auto largeCtx = TemplateContext::build(builtins);

		TemplateLimits limits;
		limits.maxValueBytes = 64;
		auto parsed = Template::parse(R"({{ originalComment | regexExtract('Copyright \(c\) (\d{4})', 1) }})");
		REQUIRE(parsed.hasValue());
		auto rendered = parsed.value().render(largeCtx, limits);
		REQUIRE(rendered.hasValue());
		REQUIRE(rendered.value() == "2019");
	}
}
