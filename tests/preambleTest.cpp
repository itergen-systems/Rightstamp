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
		REQUIRE(phpText.substr(phpSpan.startOffset, phpSpan.endOffset - phpSpan.startOffset) == "<?php");

		constexpr std::string_view cliPhp = "#!/usr/bin/env php\n<?php\necho 1;\n";
		const auto cliSpan = scanPreamble(cliPhp);
		REQUIRE(cliSpan.hasPreamble());
		REQUIRE(
		    cliPhp.substr(cliSpan.startOffset, cliSpan.endOffset - cliSpan.startOffset) == "#!/usr/bin/env php\n<?php");

		// Inline PHP with code on the same line is not treated as a standalone preamble line
		REQUIRE_FALSE(scanPreamble("<?php echo 1; ?>\n").hasPreamble());
	}

	SECTION("XML declaration and multi-line DOCTYPE stacked") {
		constexpr std::string_view xhtml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		                                   "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\"\n"
		                                   "  \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">\n"
		                                   "\n"
		                                   "<html></html>\n";
		const auto span = scanPreamble(xhtml);
		REQUIRE(span.hasPreamble());
		REQUIRE(xhtml.substr(span.startOffset, span.endOffset - span.startOffset) ==
		    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		    "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\"\n"
		    "  \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\">");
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
