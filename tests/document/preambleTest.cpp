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

#include "document/preamble.hpp"

#include <catch2/catch_test_macros.hpp>
#include <string_view>

using rightstamp::document::isDockerfilePath;
using rightstamp::document::PreambleOptions;
using rightstamp::document::scanPreamble;

TEST_CASE("scanPreamble detects single and stacked language preambles", "[document][preamble]") {
	SECTION("no preamble when file starts with code or regular comment") {
		const auto codeSpan = scanPreamble("int main() {}\n");
		REQUIRE_FALSE(codeSpan.hasPreamble());

		const auto commentSpan = scanPreamble("# regular comment\nx = 1\n");
		REQUIRE_FALSE(commentSpan.hasPreamble());
	}

	SECTION("shebang on line 0") {
		constexpr std::string_view text = "#!/usr/bin/env bash\necho hi\n";
		const auto span = scanPreamble(text);
		REQUIRE(span.hasPreamble());
		REQUIRE(text.substr(span.startOffset, span.endOffset - span.startOffset) == "#!/usr/bin/env bash");
	}

	SECTION("shebang plus PEP 263 Python encoding comment") {
		constexpr std::string_view text = "#!/usr/bin/env python3\n"
		                                  "# -*- coding: utf-8 -*-\n"
		                                  "import sys\n";
		const auto span = scanPreamble(text);
		REQUIRE(span.hasPreamble());
		REQUIRE(text.substr(span.startOffset, span.endOffset - span.startOffset) ==
		    "#!/usr/bin/env python3\n# -*- coding: utf-8 -*-");
	}

	SECTION("PEP 263 encoding comment on line 0 without shebang") {
		constexpr std::string_view text = "# coding=utf-8\nprint('hi')\n";
		const auto span = scanPreamble(text);
		REQUIRE(span.hasPreamble());
		REQUIRE(text.substr(span.startOffset, span.endOffset - span.startOffset) == "# coding=utf-8");
	}

	SECTION("standalone PHP open tag and CLI PHP script") {
		constexpr std::string_view phpText = "<?php\n\nnamespace App;\n";
		const auto phpSpan = scanPreamble(phpText);
		REQUIRE(phpSpan.hasPreamble());
		REQUIRE(phpSpan.hasPhpOpenTag);
		REQUIRE_FALSE(phpSpan.hasXmlDeclaration);
		REQUIRE(phpText.substr(phpSpan.startOffset, phpSpan.endOffset - phpSpan.startOffset) == "<?php");

		constexpr std::string_view cliPhp = "#!/usr/bin/env php\n<?php\necho 1;\n";
		const auto cliSpan = scanPreamble(cliPhp);
		REQUIRE(cliSpan.hasPreamble());
		REQUIRE(cliSpan.hasPhpOpenTag);
		REQUIRE_FALSE(cliSpan.hasXmlDeclaration);
		REQUIRE(
		    cliPhp.substr(cliSpan.startOffset, cliSpan.endOffset - cliSpan.startOffset) == "#!/usr/bin/env php\n<?php");

		// Inline PHP with code on the same line is not treated as a standalone preamble line
		const auto inlinePhpSpan = scanPreamble("<?php echo 1; ?>\n");
		REQUIRE_FALSE(inlinePhpSpan.hasPreamble());
		REQUIRE_FALSE(inlinePhpSpan.hasPhpOpenTag);
		REQUIRE_FALSE(inlinePhpSpan.hasXmlDeclaration);
	}

	SECTION("XML declaration and multi-line DOCTYPE stacked") {
		constexpr std::string_view xhtml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		                                   "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\"\n"
		                                   "  \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n"
		                                   "\n"
		                                   "<html></html>\n";
		const auto span = scanPreamble(xhtml);
		REQUIRE(span.hasPreamble());
		REQUIRE(span.hasXmlDeclaration);
		REQUIRE_FALSE(span.hasPhpOpenTag);
		REQUIRE(xhtml.substr(span.startOffset, span.endOffset - span.startOffset) ==
		    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		    "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\"\n"
		    "  \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">");

		const auto doctypeOnly = scanPreamble("<!DOCTYPE html>\n<html></html>\n");
		REQUIRE(doctypeOnly.hasPreamble());
		REQUIRE_FALSE(doctypeOnly.hasXmlDeclaration);
		REQUIRE_FALSE(doctypeOnly.hasPhpOpenTag);
	}

	SECTION("Go build tags stacked") {
		constexpr std::string_view goText = "//go:build linux && amd64\n"
		                                    "// +build linux,amd64\n"
		                                    "\n"
		                                    "package main\n";
		const auto span = scanPreamble(goText);
		REQUIRE(span.hasPreamble());
		REQUIRE(goText.substr(span.startOffset, span.endOffset - span.startOffset) ==
		    "//go:build linux && amd64\n// +build linux,amd64");
	}
}

TEST_CASE("isDockerfilePath identifies Dockerfile and Containerfile naming conventions", "[document][preamble]") {
	REQUIRE(isDockerfilePath("Dockerfile"));
	REQUIRE(isDockerfilePath("docker/Dockerfile"));
	REQUIRE(isDockerfilePath("docker\\Dockerfile"));
	REQUIRE(isDockerfilePath("Containerfile"));
	REQUIRE(isDockerfilePath("app.dockerfile"));
	REQUIRE(isDockerfilePath("ci/Build.DOCKERFILE"));
	REQUIRE(isDockerfilePath("app.containerfile"));
	REQUIRE(isDockerfilePath("Dockerfile.prod"));
	REQUIRE(isDockerfilePath("docker/Dockerfile.dev"));
	REQUIRE(isDockerfilePath("Containerfile.alpine"));

	REQUIRE_FALSE(isDockerfilePath(""));
	REQUIRE_FALSE(isDockerfilePath("main.py"));
	REQUIRE_FALSE(isDockerfilePath("Makefile"));
	REQUIRE_FALSE(isDockerfilePath("Dockerfile/main.py"));
	REQUIRE_FALSE(isDockerfilePath("Dockerfile."));
	REQUIRE_FALSE(isDockerfilePath(".dockerfile"));
	REQUIRE_FALSE(isDockerfilePath("my-dockerfile"));
}

TEST_CASE("scanPreamble handles BuildKit Docker parser directives when enabled", "[document][preamble]") {
	const PreambleOptions dockerOpts{.dockerDirectives = true};

	SECTION("single and stacked directives including case-insensitivity and spaces around =") {
		constexpr std::string_view single = "# syntax=docker/dockerfile:1\nFROM alpine\n";
		const auto singleSpan = scanPreamble(single, 0, dockerOpts);
		REQUIRE(singleSpan.hasPreamble());
		REQUIRE(single.substr(singleSpan.startOffset, singleSpan.endOffset - singleSpan.startOffset) ==
		    "# syntax=docker/dockerfile:1");

		constexpr std::string_view stacked = "#   SYNTAX = docker/dockerfile:1\r\n"
		                                     "#escape=`\r\n"
		                                     "# check=skip=FromAsCasing\r\n"
		                                     "FROM alpine\r\n";
		const auto stackedSpan = scanPreamble(stacked, 0, dockerOpts);
		REQUIRE(stackedSpan.hasPreamble());
		REQUIRE(stacked.substr(stackedSpan.startOffset, stackedSpan.endOffset - stackedSpan.startOffset) ==
		    "#   SYNTAX = docker/dockerfile:1\r\n"
		    "#escape=`\r\n"
		    "# check=skip=FromAsCasing");
	}

	SECTION("ignored when dockerDirectives option is disabled") {
		constexpr std::string_view text = "# syntax=docker/dockerfile:1\nprint('hi')\n";
		REQUIRE_FALSE(scanPreamble(text).hasPreamble());
	}

	SECTION("enforces BuildKit rules: blank lines, comments, duplicates, leading spaces, and invalid syntax") {
		// Blank line before directive -> not a directive
		REQUIRE_FALSE(scanPreamble("\n# syntax=docker/dockerfile:1\nFROM alpine\n", 0, dockerOpts).hasPreamble());

		// Regular comment before directive -> not a directive
		REQUIRE_FALSE(scanPreamble("# regular comment\n# syntax=docker/dockerfile:1\nFROM alpine\n", 0, dockerOpts)
		        .hasPreamble());

		// Leading whitespace before '#' -> not a directive
		REQUIRE_FALSE(scanPreamble("  # syntax=docker/dockerfile:1\nFROM alpine\n", 0, dockerOpts).hasPreamble());

		// Header banner or empty value -> not a directive
		REQUIRE_FALSE(scanPreamble("# === Example (Dockerfile) ===\nFROM alpine\n", 0, dockerOpts).hasPreamble());
		REQUIRE_FALSE(scanPreamble("# syntax=\nFROM alpine\n", 0, dockerOpts).hasPreamble());
		REQUIRE_FALSE(scanPreamble("# syntax=   \nFROM alpine\n", 0, dockerOpts).hasPreamble());

		// Blank line between two directives stops scanning after the first
		constexpr std::string_view gapBetween = "# syntax=docker/dockerfile:1\n"
		                                        "\n"
		                                        "# escape=`\n"
		                                        "FROM alpine\n";
		const auto gapSpan = scanPreamble(gapBetween, 0, dockerOpts);
		REQUIRE(gapSpan.hasPreamble());
		REQUIRE(gapBetween.substr(gapSpan.startOffset, gapSpan.endOffset - gapSpan.startOffset) ==
		    "# syntax=docker/dockerfile:1");

		// Duplicate directive name (case-insensitive) stops scanning after the first
		constexpr std::string_view duplicate = "# syntax=docker/dockerfile:1\n"
		                                       "# SYNTAX=docker/dockerfile:1.4\n"
		                                       "FROM alpine\n";
		const auto dupSpan = scanPreamble(duplicate, 0, dockerOpts);
		REQUIRE(dupSpan.hasPreamble());
		REQUIRE(duplicate.substr(dupSpan.startOffset, dupSpan.endOffset - dupSpan.startOffset) ==
		    "# syntax=docker/dockerfile:1");
	}
}
