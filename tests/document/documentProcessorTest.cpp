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

#include "document/documentProcessor.hpp"

#include "style/styleRegistry.hpp"
#include "util/regexPattern.hpp"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>
#include <vector>

using rightstamp::document::DocumentStatus;
using rightstamp::document::processDocument;
using rightstamp::document::ProcessRequest;
using rightstamp::style::CommentStyle;
using rightstamp::style::ResolvedStyle;
using rightstamp::util::RegexPattern;

namespace {

ResolvedStyle cFamilyStyle() {
	const CommentStyle slashstar{"slashstar", "/*", " * ", " */"};
	const CommentStyle javadoc{"javadoc", "/**", " * ", " */"};
	const CommentStyle doubleslash{"doubleslash", "", "// ", ""};
	return ResolvedStyle{.primary = slashstar, .accept = {slashstar, javadoc, doubleslash}, .denyTokens = {}};
}

ResolvedStyle hashStyle() {
	const CommentStyle hash{"hash", "", "# ", ""};
	return ResolvedStyle{.primary = hash, .accept = {hash}, .denyTokens = {}};
}

ResolvedStyle htmlStyle() {
	const CommentStyle html{"html", "<!--", "  ", "-->"};
	return ResolvedStyle{.primary = html, .accept = {html}, .denyTokens = {}};
}

} // namespace

TEST_CASE("processDocument inserts headers cleanly and is strictly idempotent", "[document][processor]") {
	constexpr std::string_view header = "Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.";

	SECTION("inserts header into plain C++ file and is idempotent") {
		constexpr std::string_view source = "#pragma once\n\nint answer();\n";
		const auto first = processDocument(ProcessRequest{source, cFamilyStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "/*\n"
		    " * Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    " */\n"
		    "\n"
		    "#pragma once\n"
		    "\n"
		    "int answer();\n");

		const auto second = processDocument(ProcessRequest{first.content, cFamilyStyle(), header, {}});
		REQUIRE(second.status == DocumentStatus::Unchanged);
	}

	SECTION("inserts header after PHP <?php preamble") {
		constexpr std::string_view php = "<?php\n\ndeclare(strict_types=1);\n\nnamespace App;\n";
		const auto first = processDocument(ProcessRequest{php, cFamilyStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "<?php\n"
		    "\n"
		    "/*\n"
		    " * Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    " */\n"
		    "\n"
		    "declare(strict_types=1);\n"
		    "\n"
		    "namespace App;\n");

		const auto second = processDocument(ProcessRequest{first.content, cFamilyStyle(), header, {}});
		REQUIRE(second.status == DocumentStatus::Unchanged);
	}

	SECTION("inserts header after Python shebang and coding preamble") {
		constexpr std::string_view py = "#!/usr/bin/env python3\n"
		                                "# -*- coding: utf-8 -*-\n"
		                                "import os\n";
		const auto first = processDocument(ProcessRequest{py, hashStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "#!/usr/bin/env python3\n"
		    "# -*- coding: utf-8 -*-\n"
		    "\n"
		    "# Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    "\n"
		    "import os\n");

		const auto second = processDocument(ProcessRequest{first.content, hashStyle(), header, {}});
		REQUIRE(second.status == DocumentStatus::Unchanged);
	}

	SECTION("inserts header after HTML DOCTYPE and preserves indentation") {
		constexpr std::string_view html = "<!DOCTYPE html>\n<html>\n  <body>Hi</body>\n</html>\n";
		const auto first = processDocument(ProcessRequest{html, htmlStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "<!DOCTYPE html>\n"
		    "\n"
		    "<!--\n"
		    "  Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    "-->\n"
		    "\n"
		    "<html>\n"
		    "  <body>Hi</body>\n"
		    "</html>\n");

		const auto second = processDocument(ProcessRequest{first.content, htmlStyle(), header, {}});
		REQUIRE(second.status == DocumentStatus::Unchanged);
	}

	SECTION("inserts header after Go build tags") {
		constexpr std::string_view goSrc = "//go:build linux\n"
		                                   "// +build linux\n"
		                                   "\n"
		                                   "package main\n";
		const auto first = processDocument(ProcessRequest{goSrc, cFamilyStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "//go:build linux\n"
		    "// +build linux\n"
		    "\n"
		    "/*\n"
		    " * Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    " */\n"
		    "\n"
		    "package main\n");

		const auto second = processDocument(ProcessRequest{first.content, cFamilyStyle(), header, {}});
		REQUIRE(second.status == DocumentStatus::Unchanged);
	}

	SECTION("inserts header after Docker parser directives and updates existing Dockerfile headers in place") {
		const rightstamp::document::PreambleOptions dockerOpts{.dockerDirectives = true};
		constexpr std::string_view exampleHeader = "Copyright (c) 2023-2026 Example Ltd.";

		constexpr std::string_view bareDockerfile = "# syntax=docker/dockerfile:1\nFROM alpine\n";
		const auto first = processDocument(ProcessRequest{bareDockerfile, hashStyle(), exampleHeader, {}, dockerOpts});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "# syntax=docker/dockerfile:1\n"
		    "\n"
		    "# Copyright (c) 2023-2026 Example Ltd.\n"
		    "\n"
		    "FROM alpine\n");

		const auto second = processDocument(ProcessRequest{first.content, hashStyle(), exampleHeader, {}, dockerOpts});
		REQUIRE(second.status == DocumentStatus::Unchanged);

		// Existing headed Dockerfile directly under the directive must be recognised as outdated,
		// not skipped as a foreign licence.
		constexpr std::string_view outdatedDockerfile = "# syntax=docker/dockerfile:1\n"
		                                                "# Copyright (c) 2023-2025 Example Ltd.\n"
		                                                "\n"
		                                                "FROM alpine\n";
		const auto updated =
		    processDocument(ProcessRequest{outdatedDockerfile, hashStyle(), exampleHeader, {}, dockerOpts});
		REQUIRE(updated.status == DocumentStatus::Updated);
		REQUIRE(updated.content ==
		    "# syntax=docker/dockerfile:1\n"
		    "\n"
		    "# Copyright (c) 2023-2026 Example Ltd.\n"
		    "\n"
		    "FROM alpine\n");

		// UTF-8 BOM + CRLF Dockerfile
		const std::string bomCrlf = "\xEF\xBB\xBF"
		                            "# syntax=docker/dockerfile:1\r\n"
		                            "FROM alpine\r\n";
		const auto bomRes = processDocument(ProcessRequest{bomCrlf, hashStyle(), exampleHeader, {}, dockerOpts});
		REQUIRE(bomRes.status == DocumentStatus::Updated);
		REQUIRE(bomRes.content ==
		    "\xEF\xBB\xBF"
		    "# syntax=docker/dockerfile:1\r\n"
		    "\r\n"
		    "# Copyright (c) 2023-2026 Example Ltd.\r\n"
		    "\r\n"
		    "FROM alpine\r\n");
	}
}

TEST_CASE("processDocument updates outdated years and replaces legacy headers", "[document][processor]") {
	constexpr std::string_view header = "Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.";

	SECTION("updates outdated year range in place without requiring replaces regex") {
		constexpr std::string_view outdated = "/*\n"
		                                      " * Copyright (c) 2023-2025 Itergen Systems Ltd. All rights reserved.\n"
		                                      " */\n"
		                                      "\n"
		                                      "int x = 1;\n";
		const auto result = processDocument(ProcessRequest{outdated, cFamilyStyle(), header, {}});
		REQUIRE(result.status == DocumentStatus::Updated);
		REQUIRE(result.content ==
		    "/*\n"
		    " * Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    " */\n"
		    "\n"
		    "int x = 1;\n");
	}

	SECTION("normalises accepted doubleslash header with en-dash year range to primary slashstar") {
		const std::string legacy = "// Copyright (c) 2023\xE2\x80\x93"
		                           "2025 Itergen Systems Ltd. All rights reserved.\n"
		                           "\n"
		                           "int x = 1;\n";
		const auto result = processDocument(ProcessRequest{legacy, cFamilyStyle(), header, {}});
		REQUIRE(result.status == DocumentStatus::Updated);
		REQUIRE(result.content ==
		    "/*\n"
		    " * Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    " */\n"
		    "\n"
		    "int x = 1;\n");
	}

	SECTION("replaces legacy JetBrains javadoc header matching replaces regex") {
		auto pattern = RegexPattern::compile(R"((?i)copyright \(c\) \d{4}(-\d{4})? Acme)");
		REQUIRE(pattern.hasValue());
		const std::vector<RegexPattern> replaces{pattern.value()};

		constexpr std::string_view jetbrainsPhp = "<?php\n"
		                                          "/**\n"
		                                          " * Copyright (c) 2021-2024 Acme Technologies Ltd.\n"
		                                          " * Legacy notice text.\n"
		                                          " */\n"
		                                          "\n"
		                                          "namespace Legacy;\n";

		const auto result = processDocument(ProcessRequest{jetbrainsPhp, cFamilyStyle(), header, replaces});
		REQUIRE(result.status == DocumentStatus::Updated);
		REQUIRE(result.content ==
		    "<?php\n"
		    "\n"
		    "/*\n"
		    " * Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		    " */\n"
		    "\n"
		    "namespace Legacy;\n");
	}
}

TEST_CASE(
    "processDocument leaves third-party licences alone and preserves ordinary comments", "[document][processor]") {
	constexpr std::string_view header = "Copyright (c) 2026 Itergen Systems Ltd. All rights reserved.";

	SECTION("skips file with a third-party MIT copyright notice") {
		constexpr std::string_view thirdParty = "/*\n"
		                                        " * Copyright (c) 2019 Someone Else.\n"
		                                        " * Permission is hereby granted, free of charge...\n"
		                                        " */\n"
		                                        "\n"
		                                        "int vendorFunc();\n";
		const auto result = processDocument(ProcessRequest{thirdParty, cFamilyStyle(), header, {}});
		REQUIRE(result.status == DocumentStatus::SkippedForeignLicense);
	}

	SECTION("skips file with UTF-8 copyright symbol or SPDX identifier") {
		const std::string utf8Copy = "// \xC2\xA9 2022 Acme Corp.\nint a();\n";
		REQUIRE(processDocument(ProcessRequest{utf8Copy, cFamilyStyle(), header, {}}).status ==
		    DocumentStatus::SkippedForeignLicense);

		constexpr std::string_view spdx = "// SPDX-License-Identifier: Apache-2.0\nint b();\n";
		REQUIRE(processDocument(ProcessRequest{spdx, cFamilyStyle(), header, {}}).status ==
		    DocumentStatus::SkippedForeignLicense);
	}

	SECTION("inserts header above an ordinary leading docblock without clobbering it") {
		constexpr std::string_view withDoc = "/**\n"
		                                     " * @file helpers.hpp\n"
		                                     " * Utility functions for string formatting.\n"
		                                     " */\n"
		                                     "\n"
		                                     "void format();\n";
		const auto first = processDocument(ProcessRequest{withDoc, cFamilyStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "/*\n"
		    " * Copyright (c) 2026 Itergen Systems Ltd. All rights reserved.\n"
		    " */\n"
		    "\n"
		    "/**\n"
		    " * @file helpers.hpp\n"
		    " * Utility functions for string formatting.\n"
		    " */\n"
		    "\n"
		    "void format();\n");

		const auto second = processDocument(ProcessRequest{first.content, cFamilyStyle(), header, {}});
		REQUIRE(second.status == DocumentStatus::Unchanged);
	}
}

TEST_CASE(
    "processDocument preserves BOM/CRLF and skips binary, empty, and unsupported files", "[document][processor]") {
	constexpr std::string_view header = "Copyright (c) 2026 Itergen Systems Ltd.";

	SECTION("preserves UTF-8 BOM and CRLF line endings") {
		const std::string crlfWithBom = "\xEF\xBB\xBF"
		                                "int x = 1;\r\n";
		const auto first = processDocument(ProcessRequest{crlfWithBom, cFamilyStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content ==
		    "\xEF\xBB\xBF"
		    "/*\r\n"
		    " * Copyright (c) 2026 Itergen Systems Ltd.\r\n"
		    " */\r\n"
		    "\r\n"
		    "int x = 1;\r\n");

		const auto second = processDocument(ProcessRequest{first.content, cFamilyStyle(), header, {}});
		REQUIRE(second.status == DocumentStatus::Unchanged);
	}

	SECTION("skips binary files containing NUL bytes") {
		const std::string binary{"\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16};
		REQUIRE(processDocument(ProcessRequest{binary, cFamilyStyle(), header, {}}).status ==
		    DocumentStatus::SkippedBinary);
	}

	SECTION("skips Git LFS v1 pointer files without modifying them") {
		constexpr std::string_view lfsLf =
		    "version https://git-lfs.github.com/spec/v1\n"
		    "oid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\n"
		    "size 12345\n";
		REQUIRE(processDocument(ProcessRequest{lfsLf, htmlStyle(), header, {}}).status ==
		    DocumentStatus::SkippedLfsPointer);
		REQUIRE_FALSE(rightstamp::document::extractOriginalComment(lfsLf, htmlStyle().accept).has_value());

		constexpr std::string_view lfsCrlfWithExt =
		    "version https://git-lfs.github.com/spec/v1\r\n"
		    "ext-0-foo sha256:0000000000000000000000000000000000000000000000000000000000000000\r\n"
		    "oid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\r\n"
		    "size 999\r\n";
		REQUIRE(processDocument(ProcessRequest{lfsCrlfWithExt, htmlStyle(), header, {}}).status ==
		    DocumentStatus::SkippedLfsPointer);

		// Files that merely mention the spec URL, omit oid/size, or exceed 1024 bytes are not LFS pointers.
		constexpr std::string_view notPointerMissingOid = "version https://git-lfs.github.com/spec/v1\nsize 12\n";
		REQUIRE(processDocument(ProcessRequest{notPointerMissingOid, htmlStyle(), header, {}}).status ==
		    DocumentStatus::Updated);

		constexpr std::string_view notPointerInComment =
		    "<!-- version https://git-lfs.github.com/spec/v1 -->\n<svg/>\n";
		REQUIRE(processDocument(ProcessRequest{notPointerInComment, htmlStyle(), header, {}}).status ==
		    DocumentStatus::Updated);

		std::string oversizedPointer{lfsLf};
		oversizedPointer.append(1024, 'x');
		REQUIRE(processDocument(ProcessRequest{oversizedPointer, htmlStyle(), header, {}}).status ==
		    DocumentStatus::Updated);
	}

	SECTION("skips empty and whitespace-only files (including BOM-only)") {
		REQUIRE(processDocument(ProcessRequest{"", cFamilyStyle(), header, {}}).status == DocumentStatus::SkippedEmpty);
		REQUIRE(processDocument(ProcessRequest{"  \r\n\t \n", cFamilyStyle(), header, {}}).status ==
		    DocumentStatus::SkippedEmpty);
		REQUIRE(processDocument(ProcessRequest{"\xEF\xBB\xBF\n", cFamilyStyle(), header, {}}).status ==
		    DocumentStatus::SkippedEmpty);
	}

	SECTION("skips files with no resolved comment style") {
		REQUIRE(processDocument(ProcessRequest{"{\"key\": 1}\n", std::nullopt, header, {}}).status ==
		    DocumentStatus::SkippedUnsupported);
	}
}

TEST_CASE("extractOriginalComment extracts leading comment after BOM and preambles", "[document][processor]") {
	const auto style = cFamilyStyle();

	SECTION("extracts stripped text after <?php preamble") {
		constexpr std::string_view php = "<?php\n"
		                                 "/**\n"
		                                 " * Copyright (c) 2018-2024 Acme.\n"
		                                 " */\n"
		                                 "namespace App;\n";
		const auto comment = rightstamp::document::extractOriginalComment(php, style.accept);
		REQUIRE(comment.has_value());
		REQUIRE(*comment == "Copyright (c) 2018-2024 Acme.");
	}

	SECTION("extracts stripped text after Docker parser directives when enabled") {
		const auto hash = hashStyle();
		const rightstamp::document::PreambleOptions dockerOpts{.dockerDirectives = true};
		constexpr std::string_view dockerfile = "# syntax=docker/dockerfile:1\n"
		                                        "\n"
		                                        "# Copyright (c) 2021-2024 Example Ltd.\n"
		                                        "\n"
		                                        "FROM alpine\n";
		const auto comment = rightstamp::document::extractOriginalComment(dockerfile, hash.accept, dockerOpts);
		REQUIRE(comment.has_value());
		REQUIRE(*comment == "Copyright (c) 2021-2024 Example Ltd.");
	}

	SECTION("returns nullopt when no leading comment exists or content is binary/empty") {
		REQUIRE_FALSE(rightstamp::document::extractOriginalComment("int x = 1;\n", style.accept).has_value());
		REQUIRE_FALSE(rightstamp::document::extractOriginalComment("   \n", style.accept).has_value());
		const std::string bin{"abc\0def", 7};
		REQUIRE_FALSE(rightstamp::document::extractOriginalComment(bin, style.accept).has_value());
	}
}

TEST_CASE("processDocument handles configurable preambleBlankLines and framed line styles consistently",
    "[document][processor]") {
	constexpr std::string_view header = "=== Example Project (File) ===\n\nCopyright (c) 2024-2026 Example Ltd.";

	SECTION("preambleBlankLines = 0 places header directly under preamble and normalises gap-only differences") {
		ResolvedStyle phpTight = cFamilyStyle();
		phpTight.preambleBlankLines = 0;

		constexpr std::string_view exactPhp = "<?php\n"
		                                      "/*\n"
		                                      " * === Example Project (File) ===\n"
		                                      " *\n"
		                                      " * Copyright (c) 2024-2026 Example Ltd.\n"
		                                      " */\n"
		                                      "\n"
		                                      "namespace App;\n";
		REQUIRE(processDocument(ProcessRequest{exactPhp, phpTight, header, {}}).status == DocumentStatus::Unchanged);

		// Differs only by having 1 blank line after <?php -> classified as Updated and normalised to 0.
		constexpr std::string_view gappedPhp = "<?php\n"
		                                       "\n"
		                                       "/*\n"
		                                       " * === Example Project (File) ===\n"
		                                       " *\n"
		                                       " * Copyright (c) 2024-2026 Example Ltd.\n"
		                                       " */\n"
		                                       "\n"
		                                       "namespace App;\n";
		const auto normToZero = processDocument(ProcessRequest{gappedPhp, phpTight, header, {}});
		REQUIRE(normToZero.status == DocumentStatus::Updated);
		REQUIRE(normToZero.content == exactPhp);
		REQUIRE(processDocument(ProcessRequest{normToZero.content, phpTight, header, {}}).status ==
		    DocumentStatus::Unchanged);

		// Conversely, with default preambleBlankLines = 1, 0 blank lines is normalised to 1.
		const auto normToOne = processDocument(ProcessRequest{exactPhp, cFamilyStyle(), header, {}});
		REQUIRE(normToOne.status == DocumentStatus::Updated);
		REQUIRE(normToOne.content == gappedPhp);

		// UTF-8 BOM + CRLF with preambleBlankLines = 0
		const std::string bomCrlf = "\xEF\xBB\xBF"
		                            "<?php\r\n"
		                            "namespace App;\r\n";
		const auto bomRes = processDocument(ProcessRequest{bomCrlf, phpTight, header, {}});
		REQUIRE(bomRes.status == DocumentStatus::Updated);
		REQUIRE(bomRes.content ==
		    "\xEF\xBB\xBF"
		    "<?php\r\n"
		    "/*\r\n"
		    " * === Example Project (File) ===\r\n"
		    " *\r\n"
		    " * Copyright (c) 2024-2026 Example Ltd.\r\n"
		    " */\r\n"
		    "\r\n"
		    "namespace App;\r\n");
		REQUIRE(
		    processDocument(ProcessRequest{bomRes.content, phpTight, header, {}}).status == DocumentStatus::Unchanged);
	}

	SECTION("framed line styles classify missing/extra bare prefix lines as outdated and preserve ordinary comments") {
		const CommentStyle hashClosed{
		    .name = "hash_closed", .open = "", .line = "# ", .close = "", .padTop = false, .padBottom = true};
		const CommentStyle hashFramed{
		    .name = "hash_framed", .open = "", .line = "# ", .close = "", .padTop = true, .padBottom = true};
		const CommentStyle hashPlain{.name = "hash", .open = "", .line = "# ", .close = ""};

		// Intentionally put plain "hash" before "hash_closed" in accept to ensure exact matches still stay Unchanged.
		const ResolvedStyle closedStyle{
		    .primary = hashClosed, .accept = {hashPlain, hashClosed}, .preambleBlankLines = 0, .denyTokens = {}};
		const ResolvedStyle framedStyle{
		    .primary = hashFramed, .accept = {hashFramed, hashPlain}, .preambleBlankLines = 0, .denyTokens = {}};

		constexpr std::string_view exactClosed = "# === Example Project (File) ===\n"
		                                         "#\n"
		                                         "# Copyright (c) 2024-2026 Example Ltd.\n"
		                                         "#\n"
		                                         "\n"
		                                         "import os\n";
		REQUIRE(
		    processDocument(ProcessRequest{exactClosed, closedStyle, header, {}}).status == DocumentStatus::Unchanged);

		// Missing closing '#' line -> Updated and normalised
		constexpr std::string_view missingClose = "# === Example Project (File) ===\n"
		                                          "#\n"
		                                          "# Copyright (c) 2024-2026 Example Ltd.\n"
		                                          "\n"
		                                          "import os\n";
		const auto fixedClose = processDocument(ProcessRequest{missingClose, closedStyle, header, {}});
		REQUIRE(fixedClose.status == DocumentStatus::Updated);
		REQUIRE(fixedClose.content == exactClosed);

		// Extra opening '#' line when only padBottom is wanted -> Updated and normalised
		constexpr std::string_view extraOpen = "#\n"
		                                       "# === Example Project (File) ===\n"
		                                       "#\n"
		                                       "# Copyright (c) 2024-2026 Example Ltd.\n"
		                                       "#\n"
		                                       "\n"
		                                       "import os\n";
		const auto strippedOpen = processDocument(ProcessRequest{extraOpen, closedStyle, header, {}});
		REQUIRE(strippedOpen.status == DocumentStatus::Updated);
		REQUIRE(strippedOpen.content == exactClosed);

		// Shell script with shebang + ordinary comment gets framed header directly under shebang
		constexpr std::string_view scriptWithComment = "#!/bin/sh\n"
		                                               "# Run checks\n"
		                                               "set -e\n";
		const auto stampedScript = processDocument(ProcessRequest{scriptWithComment, framedStyle, header, {}});
		REQUIRE(stampedScript.status == DocumentStatus::Updated);
		REQUIRE(stampedScript.content ==
		    "#!/bin/sh\n"
		    "#\n"
		    "# === Example Project (File) ===\n"
		    "#\n"
		    "# Copyright (c) 2024-2026 Example Ltd.\n"
		    "#\n"
		    "\n"
		    "# Run checks\n"
		    "set -e\n");
		REQUIRE(processDocument(ProcessRequest{stampedScript.content, framedStyle, header, {}}).status ==
		    DocumentStatus::Unchanged);
	}

	SECTION("replaces JetBrains legacy notice under <?php with preambleBlankLines = 0 and CRLF") {
		auto pattern = RegexPattern::compile(R"((?i)copyright \(c\) \d{4}(-\d{4})? Legacy Corp)");
		REQUIRE(pattern.hasValue());
		const std::vector<RegexPattern> replaces{pattern.value()};

		ResolvedStyle phpTight = cFamilyStyle();
		phpTight.preambleBlankLines = 0;

		constexpr std::string_view legacyPhp = "<?php\r\n"
		                                       "\r\n"
		                                       "/**\r\n"
		                                       " * Copyright (c) 2019-2022 Legacy Corp.\r\n"
		                                       " * Old JetBrains notice.\r\n"
		                                       " */\r\n"
		                                       "\r\n"
		                                       "namespace App;\r\n";
		const auto res = processDocument(ProcessRequest{legacyPhp, phpTight, header, replaces});
		REQUIRE(res.status == DocumentStatus::Updated);
		REQUIRE(res.content ==
		    "<?php\r\n"
		    "/*\r\n"
		    " * === Example Project (File) ===\r\n"
		    " *\r\n"
		    " * Copyright (c) 2024-2026 Example Ltd.\r\n"
		    " */\r\n"
		    "\r\n"
		    "namespace App;\r\n");
		REQUIRE(processDocument(ProcessRequest{res.content, phpTight, header, replaces}).status ==
		    DocumentStatus::Unchanged);
	}
}

TEST_CASE("processDocument handles configurable headerBlankLines across all paths", "[document][processor]") {
	constexpr std::string_view header = "=== Example Project (Foo.php) ===\n\nCopyright (c) 2024-2026 Example Ltd.";

	SECTION("exact match and gap-only normalisation work for headerBlankLines = 2 with preambleBlankLines 0 and 1") {
		ResolvedStyle phpTightTwo = cFamilyStyle();
		phpTightTwo.preambleBlankLines = 0;
		phpTightTwo.headerBlankLines = 2;

		constexpr std::string_view exactTwo = "<?php\n"
		                                      "/*\n"
		                                      " * === Example Project (Foo.php) ===\n"
		                                      " *\n"
		                                      " * Copyright (c) 2024-2026 Example Ltd.\n"
		                                      " */\n"
		                                      "\n"
		                                      "\n"
		                                      "namespace App;\n";
		REQUIRE(processDocument(ProcessRequest{exactTwo, phpTightTwo, header, {}}).status == DocumentStatus::Unchanged);

		// 0, 1, or 3 blank lines after the header all normalise to 2 blank lines and stay Unchanged on re-run.
		const std::string headerPrefix = "<?php\n"
		                                 "/*\n"
		                                 " * === Example Project (Foo.php) ===\n"
		                                 " *\n"
		                                 " * Copyright (c) 2024-2026 Example Ltd.\n"
		                                 " */\n";
		const std::vector<std::string> variants{
		    headerPrefix + "namespace App;\n",
		    headerPrefix + "\nnamespace App;\n",
		    headerPrefix + "\n\n\nnamespace App;\n",
		};
		for (const std::string& input : variants) {
			const auto res = processDocument(ProcessRequest{input, phpTightTwo, header, {}});
			REQUIRE(res.status == DocumentStatus::Updated);
			REQUIRE(res.content == exactTwo);
			REQUIRE(processDocument(ProcessRequest{res.content, phpTightTwo, header, {}}).status ==
			    DocumentStatus::Unchanged);
		}

		// With default headerBlankLines = 1 and preambleBlankLines = 0, 2 blank lines normalise back to 1.
		ResolvedStyle phpTightOne = cFamilyStyle();
		phpTightOne.preambleBlankLines = 0;
		phpTightOne.headerBlankLines = 1;
		const auto normToOne = processDocument(ProcessRequest{exactTwo, phpTightOne, header, {}});
		REQUIRE(normToOne.status == DocumentStatus::Updated);
		REQUIRE(normToOne.content == variants[1]);

		// With preambleBlankLines = 1 and headerBlankLines = 2, both gaps are enforced.
		ResolvedStyle phpGappedTwo = cFamilyStyle();
		phpGappedTwo.preambleBlankLines = 1;
		phpGappedTwo.headerBlankLines = 2;
		constexpr std::string_view exactGappedTwo = "<?php\n"
		                                            "\n"
		                                            "/*\n"
		                                            " * === Example Project (Foo.php) ===\n"
		                                            " *\n"
		                                            " * Copyright (c) 2024-2026 Example Ltd.\n"
		                                            " */\n"
		                                            "\n"
		                                            "\n"
		                                            "namespace App;\n";
		const auto gappedRes = processDocument(ProcessRequest{exactTwo, phpGappedTwo, header, {}});
		REQUIRE(gappedRes.status == DocumentStatus::Updated);
		REQUIRE(gappedRes.content == exactGappedTwo);
		REQUIRE(processDocument(ProcessRequest{gappedRes.content, phpGappedTwo, header, {}}).status ==
		    DocumentStatus::Unchanged);
	}

	SECTION("applies headerBlankLines = 2 on outdated replacement, legacy replaces, insertion, and ordinary comments") {
		auto pattern = RegexPattern::compile(R"((?i)copyright \(c\) \d{4}(-\d{4})? Legacy Corp)");
		REQUIRE(pattern.hasValue());
		const std::vector<RegexPattern> replaces{pattern.value()};

		ResolvedStyle phpTightTwo = cFamilyStyle();
		phpTightTwo.preambleBlankLines = 0;
		phpTightTwo.headerBlankLines = 2;

		constexpr std::string_view expectedCode = "<?php\n"
		                                          "/*\n"
		                                          " * === Example Project (Foo.php) ===\n"
		                                          " *\n"
		                                          " * Copyright (c) 2024-2026 Example Ltd.\n"
		                                          " */\n"
		                                          "\n"
		                                          "\n"
		                                          "namespace App;\n";

		// Outdated year in accepted javadoc style
		constexpr std::string_view outdatedJavadoc = "<?php\n"
		                                             "/**\n"
		                                             " * === Example Project (Foo.php) ===\n"
		                                             " *\n"
		                                             " * Copyright (c) 2024-2025 Example Ltd.\n"
		                                             " */\n"
		                                             "\n"
		                                             "namespace App;\n";
		const auto outdatedRes = processDocument(ProcessRequest{outdatedJavadoc, phpTightTwo, header, replaces});
		REQUIRE(outdatedRes.status == DocumentStatus::Updated);
		REQUIRE(outdatedRes.content == expectedCode);

		// Legacy header matched via replaces
		constexpr std::string_view legacy = "<?php\n"
		                                    "/*\n"
		                                    " * Copyright (c) 2019-2022 Legacy Corp.\n"
		                                    " */\n"
		                                    "\n"
		                                    "namespace App;\n";
		const auto legacyRes = processDocument(ProcessRequest{legacy, phpTightTwo, header, replaces});
		REQUIRE(legacyRes.status == DocumentStatus::Updated);
		REQUIRE(legacyRes.content == expectedCode);

		// Insertion into a file with no header
		constexpr std::string_view noHeader = "<?php\n\nnamespace App;\n";
		const auto insertedRes = processDocument(ProcessRequest{noHeader, phpTightTwo, header, replaces});
		REQUIRE(insertedRes.status == DocumentStatus::Updated);
		REQUIRE(insertedRes.content == expectedCode);

		// Insertion above an ordinary leading comment
		constexpr std::string_view withDocblock = "<?php\n"
		                                          "/**\n"
		                                          " * Application entry point.\n"
		                                          " */\n"
		                                          "namespace App;\n";
		const auto docblockRes = processDocument(ProcessRequest{withDocblock, phpTightTwo, header, replaces});
		REQUIRE(docblockRes.status == DocumentStatus::Updated);
		REQUIRE(docblockRes.content ==
		    "<?php\n"
		    "/*\n"
		    " * === Example Project (Foo.php) ===\n"
		    " *\n"
		    " * Copyright (c) 2024-2026 Example Ltd.\n"
		    " */\n"
		    "\n"
		    "\n"
		    "/**\n"
		    " * Application entry point.\n"
		    " */\n"
		    "namespace App;\n");
		REQUIRE(processDocument(ProcessRequest{docblockRes.content, phpTightTwo, header, replaces}).status ==
		    DocumentStatus::Unchanged);
	}

	SECTION("empty body receives no trailing blank lines even when headerBlankLines = 2") {
		ResolvedStyle phpTightTwo = cFamilyStyle();
		phpTightTwo.preambleBlankLines = 0;
		phpTightTwo.headerBlankLines = 2;

		constexpr std::string_view preambleOnly = "<?php\n";
		const auto res = processDocument(ProcessRequest{preambleOnly, phpTightTwo, header, {}});
		REQUIRE(res.status == DocumentStatus::Updated);
		REQUIRE(res.content ==
		    "<?php\n"
		    "/*\n"
		    " * === Example Project (Foo.php) ===\n"
		    " *\n"
		    " * Copyright (c) 2024-2026 Example Ltd.\n"
		    " */\n");
		REQUIRE(
		    processDocument(ProcessRequest{res.content, phpTightTwo, header, {}}).status == DocumentStatus::Unchanged);

		// Existing header-only file with trailing blank lines has them trimmed cleanly
		constexpr std::string_view headerOnlyWithTrailing = "<?php\n"
		                                                    "/*\n"
		                                                    " * === Example Project (Foo.php) ===\n"
		                                                    " *\n"
		                                                    " * Copyright (c) 2024-2026 Example Ltd.\n"
		                                                    " */\n"
		                                                    "\n"
		                                                    "\n";
		const auto trimmedRes = processDocument(ProcessRequest{headerOnlyWithTrailing, phpTightTwo, header, {}});
		REQUIRE(trimmedRes.status == DocumentStatus::Updated);
		REQUIRE(trimmedRes.content == res.content);
	}

	SECTION("preserves CRLF and UTF-8 BOM with headerBlankLines = 2") {
		ResolvedStyle phpTightTwo = cFamilyStyle();
		phpTightTwo.preambleBlankLines = 0;
		phpTightTwo.headerBlankLines = 2;

		const std::string bomCrlf = "\xEF\xBB\xBF"
		                            "<?php\r\n"
		                            "namespace App;\r\n";
		const auto bomRes = processDocument(ProcessRequest{bomCrlf, phpTightTwo, header, {}});
		REQUIRE(bomRes.status == DocumentStatus::Updated);
		REQUIRE(bomRes.content ==
		    "\xEF\xBB\xBF"
		    "<?php\r\n"
		    "/*\r\n"
		    " * === Example Project (Foo.php) ===\r\n"
		    " *\r\n"
		    " * Copyright (c) 2024-2026 Example Ltd.\r\n"
		    " */\r\n"
		    "\r\n"
		    "\r\n"
		    "namespace App;\r\n");
		REQUIRE(processDocument(ProcessRequest{bomRes.content, phpTightTwo, header, {}}).status ==
		    DocumentStatus::Unchanged);

		ResolvedStyle phpGappedTwo = cFamilyStyle();
		phpGappedTwo.preambleBlankLines = 1;
		phpGappedTwo.headerBlankLines = 2;

		const auto crlfGapped =
		    processDocument(ProcessRequest{"<?php\r\nnamespace App;\r\n", phpGappedTwo, header, {}});
		REQUIRE(crlfGapped.status == DocumentStatus::Updated);
		REQUIRE(crlfGapped.content ==
		    "<?php\r\n"
		    "\r\n"
		    "/*\r\n"
		    " * === Example Project (Foo.php) ===\r\n"
		    " *\r\n"
		    " * Copyright (c) 2024-2026 Example Ltd.\r\n"
		    " */\r\n"
		    "\r\n"
		    "\r\n"
		    "namespace App;\r\n");
		REQUIRE(processDocument(ProcessRequest{crlfGapped.content, phpGappedTwo, header, {}}).status ==
		    DocumentStatus::Unchanged);
	}

	SECTION("works with padded line styles and headerBlankLines = 2") {
		const CommentStyle hashFramed{
		    .name = "hash_framed", .open = "", .line = "# ", .close = "", .padTop = true, .padBottom = true};
		const CommentStyle hashPlain{.name = "hash", .open = "", .line = "# ", .close = ""};
		const ResolvedStyle framedTwo{.primary = hashFramed,
		    .accept = {hashFramed, hashPlain},
		    .preambleBlankLines = 0,
		    .headerBlankLines = 2,
		    .denyTokens = {}};

		constexpr std::string_view scriptWithComment = "#!/bin/sh\n"
		                                               "# Run checks\n"
		                                               "set -e\n";
		const auto stamped = processDocument(ProcessRequest{scriptWithComment, framedTwo, header, {}});
		REQUIRE(stamped.status == DocumentStatus::Updated);
		REQUIRE(stamped.content ==
		    "#!/bin/sh\n"
		    "#\n"
		    "# === Example Project (Foo.php) ===\n"
		    "#\n"
		    "# Copyright (c) 2024-2026 Example Ltd.\n"
		    "#\n"
		    "\n"
		    "\n"
		    "# Run checks\n"
		    "set -e\n");
		REQUIRE(processDocument(ProcessRequest{stamped.content, framedTwo, header, {}}).status ==
		    DocumentStatus::Unchanged);

		// Normalises 1 blank line after padded line header to 2
		constexpr std::string_view oneBlankLine = "#!/bin/sh\n"
		                                          "#\n"
		                                          "# === Example Project (Foo.php) ===\n"
		                                          "#\n"
		                                          "# Copyright (c) 2024-2026 Example Ltd.\n"
		                                          "#\n"
		                                          "\n"
		                                          "# Run checks\n"
		                                          "set -e\n";
		const auto normalised = processDocument(ProcessRequest{oneBlankLine, framedTwo, header, {}});
		REQUIRE(normalised.status == DocumentStatus::Updated);
		REQUIRE(normalised.content == stamped.content);
	}
}
