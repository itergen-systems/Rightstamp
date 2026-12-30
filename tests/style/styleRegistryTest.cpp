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

#include "style/styleRegistry.hpp"

#include "style/commentStyle.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using rightstamp::style::CommentStyle;
using rightstamp::style::extractLeadingComment;
using rightstamp::style::StyleRegistry;

TEST_CASE("CommentStyle formats block and line styles without trailing spaces on blank lines", "[style]") {
	SECTION("slashstar always renders multi-line, even for single-line text") {
		const CommentStyle slashstar{"slashstar", "/*", " * ", " */"};
		REQUIRE(slashstar.format("Copyright (c) 2026 Itergen Systems Ltd.") ==
		    "/*\n"
		    " * Copyright (c) 2026 Itergen Systems Ltd.\n"
		    " */");
	}

	SECTION("slashstar omits trailing spaces on internal blank lines and trims trailing newlines") {
		const CommentStyle slashstar{"slashstar", "/*", " * ", " */"};
		REQUIRE(slashstar.format("Line 1\n\nLine 2\n\n") ==
		    "/*\n"
		    " * Line 1\n"
		    " *\n"
		    " * Line 2\n"
		    " */");
	}

	SECTION("doubleslash formats line comments and respects CRLF") {
		const CommentStyle doubleslash{"doubleslash", "", "// ", ""};
		REQUIRE(doubleslash.format("Line 1\n\nLine 2\n", "\r\n") == "// Line 1\r\n//\r\n// Line 2");
	}

	SECTION("html block comment omits indentation on blank lines") {
		const CommentStyle html{"html", "<!--", "  ", "-->"};
		REQUIRE(html.format("Line 1\n\nLine 2") ==
		    "<!--\n"
		    "  Line 1\n"
		    "\n"
		    "  Line 2\n"
		    "-->");
	}

	SECTION("line styles emit bare prefix lines above and/or below when padTop/padBottom are set") {
		const CommentStyle hashClosed{
		    .name = "hash_closed", .open = "", .line = "# ", .close = "", .padTop = false, .padBottom = true};
		REQUIRE_FALSE(hashClosed.isBlock());
		REQUIRE(hashClosed.format("Line 1\n\nLine 2\n\n") ==
		    "# Line 1\n"
		    "#\n"
		    "# Line 2\n"
		    "#");

		const CommentStyle hashTop{
		    .name = "hash_top", .open = "", .line = "# ", .close = "", .padTop = true, .padBottom = false};
		REQUIRE(hashTop.format("Line 1") ==
		    "#\n"
		    "# Line 1");

		const CommentStyle hashFramed{
		    .name = "hash_framed", .open = "", .line = "# ", .close = "", .padTop = true, .padBottom = true};
		REQUIRE(hashFramed.format("Line 1\n\nLine 2\n", "\r\n") ==
		    "#\r\n"
		    "# Line 1\r\n"
		    "#\r\n"
		    "# Line 2\r\n"
		    "#");
	}
}

TEST_CASE("extractLeadingComment handles block openers, JetBrains banners, and line blocks", "[style]") {
	const std::vector<CommentStyle> cFamily{
	    CommentStyle{"slashstar", "/*", " * ", " */"},
	    CommentStyle{"javadoc", "/**", " * ", " */"},
	    CommentStyle{"doubleslash", "", "// ", ""},
	};

	SECTION("distinguishes javadoc (/**) before slashstar (/*)") {
		constexpr std::string_view text = "/**\n"
		                                  " * Copyright (c) 2024 Acme.\n"
		                                  " */\n"
		                                  "int x = 0;\n";
		const auto extracted = extractLeadingComment(text, 0, cFamily);
		REQUIRE(extracted.has_value());
		REQUIRE(extracted->styleName == "javadoc");
		REQUIRE(extracted->strippedText == "Copyright (c) 2024 Acme.");
	}

	SECTION("strips decorative JetBrains star borders") {
		constexpr std::string_view text = "/**********************************\n"
		                                  " * Copyright (c) 2023 Acme.\n"
		                                  " * All rights reserved.\n"
		                                  " **********************************/\n"
		                                  "class Foo {};\n";
		const auto extracted = extractLeadingComment(text, 0, cFamily);
		REQUIRE(extracted.has_value());
		REQUIRE(extracted->strippedText == "Copyright (c) 2023 Acme.\nAll rights reserved.");
	}

	SECTION("ignores inline block comments with code on the same line") {
		constexpr std::string_view text = "/* @var int */ $x = 1;\n";
		REQUIRE_FALSE(extractLeadingComment(text, 0, cFamily).has_value());
	}

	SECTION("stops line comment extraction at the first blank line") {
		constexpr std::string_view text = "// Copyright (c) 2025 Acme.\n"
		                                  "// All rights reserved.\n"
		                                  "\n"
		                                  "// Function docs\n"
		                                  "int main() {}\n";
		const auto extracted = extractLeadingComment(text, 0, cFamily);
		REQUIRE(extracted.has_value());
		REQUIRE(extracted->styleName == "doubleslash");
		REQUIRE(extracted->strippedText == "Copyright (c) 2025 Acme.\nAll rights reserved.");
	}

	SECTION("batch REM prefix matches case-insensitively and requires word boundary") {
		const std::vector<CommentStyle> batStyles{CommentStyle{"bat", "", "REM ", ""}};

		const auto ok = extractLeadingComment("rem Copyright 2026\n@echo off\n", 0, batStyles);
		REQUIRE(ok.has_value());
		REQUIRE(ok->strippedText == "Copyright 2026");

		REQUIRE_FALSE(extractLeadingComment("REMOVE something\n", 0, batStyles).has_value());
	}

	SECTION("framed line comments preserve rawText framing while trimming blank edges from strippedText") {
		const std::vector<CommentStyle> hashStyles{
		    CommentStyle{
		        .name = "hash_framed", .open = "", .line = "# ", .close = "", .padTop = true, .padBottom = true},
		};
		constexpr std::string_view text = "#\n"
		                                  "# === Example (pre-commit) ===\n"
		                                  "# Copyright (c) 2026 Example Ltd.\n"
		                                  "#\n"
		                                  "\n"
		                                  "set -e\n";
		const auto extracted = extractLeadingComment(text, 0, hashStyles);
		REQUIRE(extracted.has_value());
		REQUIRE(extracted->styleName == "hash_framed");
		REQUIRE(extracted->rawText ==
		    "#\n"
		    "# === Example (pre-commit) ===\n"
		    "# Copyright (c) 2026 Example Ltd.\n"
		    "#");
		REQUIRE(extracted->strippedText == "=== Example (pre-commit) ===\nCopyright (c) 2026 Example Ltd.");
	}
}

TEST_CASE("StyleRegistry resolves built-in defaults, user overrides, and unsupported files", "[style]") {
	auto registry = StyleRegistry::withDefaults();
	registry.registerCustomStyle(CommentStyle{"custom_ocaml", "(*", " * ", " *)"});
	const std::vector<std::string> cppExts{"cpp", "hpp"};
	registry.addRule(cppExts, {}, "doubleslash");
	const std::vector<std::string> customFiles{"CustomBuild"};
	registry.addRule({}, customFiles, "custom_ocaml");

	SECTION("C-family built-in defaults to slashstar accepting slashstar/javadoc/doubleslash") {
		const auto php = registry.resolveForPath("src/index.php");
		REQUIRE(php.has_value());
		REQUIRE(php->primary.name == "slashstar");
		REQUIRE(php->accept.size() == 3);
	}

	SECTION("built-in filename and extension mappings work across languages") {
		const auto makefile = registry.resolveForPath("sub/Makefile");
		REQUIRE(makefile.has_value());
		REQUIRE(makefile->primary.name == "hash");

		const auto cmake = registry.resolveForPath("CMakeLists.txt");
		REQUIRE(cmake.has_value());
		REQUIRE(cmake->primary.name == "hash");

		const auto html = registry.resolveForPath("web/index.HTML");
		REQUIRE(html.has_value());
		REQUIRE(html->primary.name == "html");

		const auto sql = registry.resolveForPath("db/schema.sql");
		REQUIRE(sql.has_value());
		REQUIRE(sql->primary.name == "sql");
	}

	SECTION("user [[style]] overrides built-ins and omitted accept defaults to [style]") {
		const auto cpp = registry.resolveForPath("src/app.CPP");
		REQUIRE(cpp.has_value());
		REQUIRE(cpp->primary.name == "doubleslash");
		REQUIRE(cpp->accept.size() == 1);
		REQUIRE(cpp->accept[0].name == "doubleslash");

		const auto custom = registry.resolveForPath("tools/CustomBuild");
		REQUIRE(custom.has_value());
		REQUIRE(custom->primary.name == "custom_ocaml");
		REQUIRE(custom->primary.open == "(*");
	}

	SECTION("unsupported extensions and dotfiles return nullopt") {
		REQUIRE_FALSE(registry.resolveForPath("package.json").has_value());
		REQUIRE_FALSE(registry.resolveForPath("Cargo.lock").has_value());
		REQUIRE_FALSE(registry.resolveForPath(".gitignore").has_value());
		REQUIRE_FALSE(registry.resolveForPath("notes.unknownext").has_value());
	}

	SECTION("defaultPreambleBlankLines is inherited and overridable per rule, and built-in styles can be overridden") {
		auto customRegistry = StyleRegistry::withDefaults(0);
		customRegistry.registerCustomStyle(
		    CommentStyle{.name = "hash", .open = "", .line = "# ", .close = "", .padTop = false, .padBottom = true});
		const std::vector<std::string> goExts{"go"};
		customRegistry.addRule(goExts, {}, "slashstar", {"slashstar", "doubleslash"}, 1);
		const std::vector<std::string> phpExts{"php"};
		customRegistry.addRule(phpExts, {}, "slashstar", {});

		const auto py = customRegistry.resolveForPath("app/main.py");
		REQUIRE(py.has_value());
		REQUIRE(py->preambleBlankLines == 0);
		REQUIRE(py->primary.padBottom);
		REQUIRE_FALSE(py->primary.padTop);

		const auto php = customRegistry.resolveForPath("src/Index.php");
		REQUIRE(php.has_value());
		REQUIRE(php->preambleBlankLines == 0);

		const auto goFile = customRegistry.resolveForPath("cmd/main.go");
		REQUIRE(goFile.has_value());
		REQUIRE(goFile->preambleBlankLines == 1);
	}
}

TEST_CASE("StyleRegistry inherits and overrides headerBlankLines independently of preambleBlankLines", "[style]") {
	SECTION("withDefaults defaults headerBlankLines to 1") {
		const auto registry = StyleRegistry::withDefaults();
		const auto php = registry.resolveForPath("src/Foo.php");
		REQUIRE(php.has_value());
		REQUIRE(php->preambleBlankLines == 1);
		REQUIRE(php->headerBlankLines == 1);
	}

	SECTION("defaultHeaderBlankLines is inherited and independently overridable per rule") {
		auto registry = StyleRegistry::withDefaults(0, 2);
		const std::vector<std::string> goExts{"go"};
		registry.addRule(goExts, {}, "slashstar", {"slashstar", "doubleslash"}, 1, std::nullopt);
		const std::vector<std::string> tsExts{"ts"};
		registry.addRule(tsExts, {}, "slashstar", {}, std::nullopt, 1);
		const std::vector<std::string> phpExts{"php"};
		const std::vector<std::string> consoleFiles{"console"};
		registry.addRule(phpExts, consoleFiles, "slashstar", {}, 0, 2);

		const auto py = registry.resolveForPath("scripts/main.py");
		REQUIRE(py.has_value());
		REQUIRE(py->preambleBlankLines == 0);
		REQUIRE(py->headerBlankLines == 2);

		const auto goFile = registry.resolveForPath("cmd/main.go");
		REQUIRE(goFile.has_value());
		REQUIRE(goFile->preambleBlankLines == 1);
		REQUIRE(goFile->headerBlankLines == 2);

		const auto tsFile = registry.resolveForPath("src/app.ts");
		REQUIRE(tsFile.has_value());
		REQUIRE(tsFile->preambleBlankLines == 0);
		REQUIRE(tsFile->headerBlankLines == 1);

		const auto phpFile = registry.resolveForPath("src/Foo.php");
		REQUIRE(phpFile.has_value());
		REQUIRE(phpFile->preambleBlankLines == 0);
		REQUIRE(phpFile->headerBlankLines == 2);

		const auto consoleFile = registry.resolveForPath("bin/console");
		REQUIRE(consoleFile.has_value());
		REQUIRE(consoleFile->preambleBlankLines == 0);
		REQUIRE(consoleFile->headerBlankLines == 2);
	}

	SECTION("per-rule override to 2 leaves other built-in languages at default 1") {
		auto registry = StyleRegistry::withDefaults(0, 1);
		const std::vector<std::string> phpExts{"php"};
		const std::vector<std::string> consoleFiles{"console"};
		registry.addRule(phpExts, consoleFiles, "slashstar", {}, std::nullopt, 2);

		REQUIRE(registry.resolveForPath("src/Foo.php")->headerBlankLines == 2);
		REQUIRE(registry.resolveForPath("bin/console")->headerBlankLines == 2);
		REQUIRE(registry.resolveForPath("src/app.ts")->headerBlankLines == 1);
		REQUIRE(registry.resolveForPath("scripts/main.py")->headerBlankLines == 1);
		REQUIRE(registry.resolveForPath("phpunit.xml")->headerBlankLines == 1);
	}
}

TEST_CASE("CommentStyle rejects header text that would end the comment early", "[style][security]") {
	const CommentStyle slashstar{.name = "slashstar", .open = "/*", .line = " * ", .close = " */"};
	const CommentStyle html{.name = "html", .open = "<!--", .line = "  ", .close = "-->"};
	const CommentStyle hash{.name = "hash", .open = "", .line = "# ", .close = ""};

	SECTION("ordinary header text is accepted in every style") {
		const std::string_view text = "Copyright (c) 2026 ACME Ltd.\n\nAuthors: A * B, C/D\r\n";
		REQUIRE_FALSE(slashstar.headerTextHazard(text).has_value());
		REQUIRE_FALSE(html.headerTextHazard(text).has_value());
		REQUIRE_FALSE(hash.headerTextHazard(text).has_value());
	}

	SECTION("a block terminator inside the text is rejected for that block style only") {
		const std::string_view text = "Authors: */ #include \"evil.h\" /*";
		const auto hazard = slashstar.headerTextHazard(text);
		REQUIRE(hazard.has_value());
		REQUIRE(hazard->find("*/") != std::string::npos);
		REQUIRE_FALSE(html.headerTextHazard(text).has_value());
		REQUIRE_FALSE(hash.headerTextHazard(text).has_value());

		REQUIRE(html.headerTextHazard("x --> <script>").has_value());
	}

	SECTION("a terminator assembled from the line prefix and the text is rejected") {
		const CommentStyle tight{.name = "tight", .open = "/*", .line = "*", .close = "*/"};
		REQUIRE(tight.headerTextHazard("/ int injected;").has_value());
		REQUIRE_FALSE(tight.headerTextHazard("int notInjected;").has_value());
	}

	SECTION("line breaks that format() does not split on are rejected in line styles too") {
		REQUIRE(hash.headerTextHazard("Authors: A\rimport os").has_value());
		REQUIRE(hash.headerTextHazard("Authors: A\xE2\x80\xA8import os").has_value());
		REQUIRE(hash.headerTextHazard("Authors: A\xE2\x80\xA9import os").has_value());
		REQUIRE(hash.headerTextHazard(std::string_view{"a\0b", 3}).has_value());
	}

	SECTION("ASCII C0, DEL, UTF-8 C1, and all 12 Unicode bidi controls are rejected") {
		const std::vector<std::pair<std::string_view, std::string_view>> controls{
		    {"\x07", "U+0007"},
		    {"\x08", "U+0008"},
		    {"\x0B", "U+000B"},
		    {"\x0C", "U+000C"},
		    {"\x1B[31m", "U+001B"},
		    {"\x7F", "U+007F"},
		    {"\xC2\x85", "U+0085"},
		    {"\xC2\x9B", "U+009B"},
		};
		for (const auto& [seq, expectedCp] : controls) {
			const std::string text = "Author: " + std::string{seq} + "Eve";
			const auto hazard = hash.headerTextHazard(text);
			REQUIRE(hazard.has_value());
			REQUIRE(hazard->find(expectedCp) != std::string::npos);
		}

		const std::vector<std::pair<std::string_view, std::string_view>> bidiControls{
		    {"\xD8\x9C", "U+061C"},
		    {"\xE2\x80\x8E", "U+200E"},
		    {"\xE2\x80\x8F", "U+200F"},
		    {"\xE2\x80\xAA", "U+202A"},
		    {"\xE2\x80\xAB", "U+202B"},
		    {"\xE2\x80\xAC", "U+202C"},
		    {"\xE2\x80\xAD", "U+202D"},
		    {"\xE2\x80\xAE", "U+202E"},
		    {"\xE2\x81\xA6", "U+2066"},
		    {"\xE2\x81\xA7", "U+2067"},
		    {"\xE2\x81\xA8", "U+2068"},
		    {"\xE2\x81\xA9", "U+2069"},
		};
		for (const auto& [seq, expectedCp] : bidiControls) {
			const std::string text = "Author: " + std::string{seq} + "Eve";
			const auto hazard = slashstar.headerTextHazard(text);
			REQUIRE(hazard.has_value());
			REQUIRE(hazard->find(expectedCp) != std::string::npos);
		}
	}

	SECTION("valid UTF-8 text, tabs, and CRLF are accepted") {
		const std::string_view utf8Text = "Copyright \xC2\xA9 2023\xE2\x80\x93"
		                                  "2026 Ren\xC3\xA9\t\r\n"
		                                  "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 "
		                                  "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D "
		                                  "\xE4\xB8\xAD\xE6\x96\x87 \xF0\x9F\x9A\x80\n";
		REQUIRE_FALSE(slashstar.headerTextHazard(utf8Text).has_value());
		REQUIRE_FALSE(html.headerTextHazard(utf8Text).has_value());
		REQUIRE_FALSE(hash.headerTextHazard(utf8Text).has_value());
	}

	SECTION("HTML style rejects -->, --!>, and <!-- while allowing decorative -- and ---") {
		REQUIRE(html.headerTextHazard("x --> y").has_value());
		REQUIRE(html.headerTextHazard("x --!> y").has_value());
		REQUIRE(html.headerTextHazard("x <!-- y").has_value());
		REQUIRE_FALSE(html.headerTextHazard("---\nCopyright (c) 2026\n--").has_value());

		const CommentStyle htmlDashPrefix{.name = "html_dash", .open = "<!--", .line = "-", .close = "-->"};
		REQUIRE(htmlDashPrefix.headerTextHazard("-!> <script>").has_value());

		const std::vector<std::string> xmlDeny{"--"};
		REQUIRE(html.headerTextHazard("---", xmlDeny).has_value());
		REQUIRE(html.headerTextHazard("foo -- bar", xmlDeny).has_value());
	}

	SECTION("caller deny tokens apply to line styles and block interiors without matching outer delimiters") {
		const CommentStyle doubleslash{.name = "doubleslash", .open = "", .line = "// ", .close = ""};
		const CommentStyle javadoc{.name = "javadoc", .open = "/**", .line = " * ", .close = " */"};

		const std::vector<std::string> phpDeny{"?>"};
		REQUIRE(doubleslash.headerTextHazard("Authors: Eve ?>", phpDeny).has_value());
		REQUIRE_FALSE(doubleslash.headerTextHazard("Authors: Eve", phpDeny).has_value());

		const std::vector<std::string> jvmDeny{"\\u"};
		REQUIRE(doubleslash.headerTextHazard("Authors: Eve \\u000a", jvmDeny).has_value());

		const std::vector<std::string> nestDeny{"/*"};
		REQUIRE_FALSE(slashstar.headerTextHazard("Authors: Alice", nestDeny).has_value());
		REQUIRE(slashstar.headerTextHazard("Authors: Eve /*", nestDeny).has_value());
		REQUIRE_FALSE(javadoc.headerTextHazard("Authors: Alice", nestDeny).has_value());
		REQUIRE(javadoc.headerTextHazard("Authors: Eve /*", nestDeny).has_value());
	}
}

TEST_CASE("StyleRegistry populates per-language denyTokens across built-ins and overrides", "[style][security]") {
	auto registry = StyleRegistry::withDefaults();
	registry.registerCustomStyle(CommentStyle{.name = "ocaml", .open = "(*", .line = " * ", .close = " *)"});

	const auto hasToken = [](const std::vector<std::string>& tokens, std::string_view needle) {
		return std::ranges::find(tokens, needle) != tokens.end();
	};

	const std::vector<std::string> phpExts{"php"};
	registry.addRule(phpExts, {}, "doubleslash");
	const std::vector<std::string> phtmlExts{"phtml"};
	registry.addRule(phtmlExts, {}, "hash");
	const std::vector<std::string> rsExts{"rs"};
	registry.addRule(rsExts, {}, "javadoc");
	const std::vector<std::string> swiftExts{"swift"};
	registry.addRule(swiftExts, {}, "doubleslash");
	const std::vector<std::string> mlExts{"ml"};
	registry.addRule(mlExts, {}, "ocaml");
	const std::vector<std::string> svgExts{"svg"};
	registry.addRule(svgExts, {}, "html");
	const std::vector<std::string> javaExts{"java"};
	registry.addRule(javaExts, {}, "doubleslash");

	SECTION("PHP files deny ?> across block and line styles") {
		REQUIRE(hasToken(registry.resolveForPath("src/index.php")->denyTokens, "?>"));
		REQUIRE(hasToken(registry.resolveForPath("views/page.phtml")->denyTokens, "?>"));

		const auto defaultRegistry = StyleRegistry::withDefaults();
		REQUIRE(hasToken(defaultRegistry.resolveForPath("src/index.php")->denyTokens, "?>"));
	}

	SECTION("nesting block languages deny opener in block styles only") {
		REQUIRE(hasToken(registry.resolveForPath("src/lib.rs")->denyTokens, "/*"));
		REQUIRE_FALSE(hasToken(registry.resolveForPath("Sources/App.swift")->denyTokens, "/*"));
		REQUIRE(hasToken(registry.resolveForPath("lib/main.ml")->denyTokens, "(*"));

		const auto defaultRegistry = StyleRegistry::withDefaults();
		for (const std::string_view path : {"a.rs", "b.swift", "c.kt", "d.kts", "e.scala", "f.dart"}) {
			REQUIRE(hasToken(defaultRegistry.resolveForPath(path)->denyTokens, "/*"));
		}
		REQUIRE_FALSE(hasToken(defaultRegistry.resolveForPath("src/main.cpp")->denyTokens, "/*"));
	}

	SECTION("HTML restricts --!> and <!-- while XML bans --") {
		for (const std::string_view htmlPath : {"index.html", "page.htm", "App.vue", "App.svelte"}) {
			const auto resolved = registry.resolveForPath(htmlPath);
			REQUIRE(resolved.has_value());
			const auto& tokens = resolved->denyTokens;
			REQUIRE(hasToken(tokens, "--!>"));
			REQUIRE(hasToken(tokens, "<!--"));
			REQUIRE_FALSE(hasToken(tokens, "--"));
		}
		for (const std::string_view xmlPath : {"phpunit.xml", "page.xhtml", "icon.svg"}) {
			const auto resolved = registry.resolveForPath(xmlPath);
			REQUIRE(resolved.has_value());
			REQUIRE(hasToken(resolved->denyTokens, "--"));
		}
	}

	SECTION("JVM languages deny \\u across block and line styles") {
		REQUIRE(hasToken(registry.resolveForPath("src/Main.java")->denyTokens, "\\u"));

		const auto defaultRegistry = StyleRegistry::withDefaults();
		for (const std::string_view jvmPath : {"Main.java", "Script.groovy", "build.gradle", "App.scala"}) {
			REQUIRE(hasToken(defaultRegistry.resolveForPath(jvmPath)->denyTokens, "\\u"));
		}
		const auto scala = defaultRegistry.resolveForPath("App.scala");
		REQUIRE(scala.has_value());
		REQUIRE(hasToken(scala->denyTokens, "/*"));
		REQUIRE(hasToken(scala->denyTokens, "\\u"));

		const auto kts = defaultRegistry.resolveForPath("build.gradle.kts");
		REQUIRE(kts.has_value());
		REQUIRE(hasToken(kts->denyTokens, "/*"));
		REQUIRE_FALSE(hasToken(kts->denyTokens, "\\u"));
	}
}
