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
