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
	return ResolvedStyle{slashstar, {slashstar, javadoc, doubleslash}};
}

ResolvedStyle hashStyle() {
	const CommentStyle hash{"hash", "", "# ", ""};
	return ResolvedStyle{hash, {hash}};
}

ResolvedStyle htmlStyle() {
	const CommentStyle html{"html", "<!--", "  ", "-->"};
	return ResolvedStyle{html, {html}};
}

} // namespace

TEST_CASE("processDocument inserts headers cleanly and is strictly idempotent", "[document][processor]") {
	constexpr std::string_view header = "Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.";

	SECTION("inserts header into plain C++ file and is idempotent") {
		constexpr std::string_view source = "#pragma once\n\nint answer();\n";
		const auto first = processDocument(ProcessRequest{source, cFamilyStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content == "/*\n"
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
		REQUIRE(first.content == "<?php\n"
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
		REQUIRE(first.content == "#!/usr/bin/env python3\n"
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
		REQUIRE(first.content == "<!DOCTYPE html>\n"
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
		REQUIRE(first.content == "//go:build linux\n"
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
		REQUIRE(result.content == "/*\n"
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
		REQUIRE(result.content == "/*\n"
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
		REQUIRE(result.content == "<?php\n"
		                          "\n"
		                          "/*\n"
		                          " * Copyright (c) 2023-2026 Itergen Systems Ltd. All rights reserved.\n"
		                          " */\n"
		                          "\n"
		                          "namespace Legacy;\n");
	}
}

TEST_CASE("processDocument leaves third-party licences alone and preserves ordinary comments",
          "[document][processor]") {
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
		REQUIRE(first.content == "/*\n"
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

TEST_CASE("processDocument preserves BOM/CRLF and skips binary, empty, and unsupported files",
          "[document][processor]") {
	constexpr std::string_view header = "Copyright (c) 2026 Itergen Systems Ltd.";

	SECTION("preserves UTF-8 BOM and CRLF line endings") {
		const std::string crlfWithBom = "\xEF\xBB\xBF"
		                                "int x = 1;\r\n";
		const auto first = processDocument(ProcessRequest{crlfWithBom, cFamilyStyle(), header, {}});
		REQUIRE(first.status == DocumentStatus::Updated);
		REQUIRE(first.content == "\xEF\xBB\xBF"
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

	SECTION("returns nullopt when no leading comment exists or content is binary/empty") {
		REQUIRE_FALSE(rightstamp::document::extractOriginalComment("int x = 1;\n", style.accept).has_value());
		REQUIRE_FALSE(rightstamp::document::extractOriginalComment("   \n", style.accept).has_value());
		const std::string bin{"abc\0def", 7};
		REQUIRE_FALSE(rightstamp::document::extractOriginalComment(bin, style.accept).has_value());
	}
}
