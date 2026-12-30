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

#include <catch2/catch_test_macros.hpp>

using rightstamp::config::normalizeRepoPath;
using rightstamp::config::PathMatcher;
using rightstamp::config::PatternKind;

TEST_CASE("normalizeRepoPath produces clean POSIX repo-relative paths", "[config][pathMatcher]") {
	REQUIRE(normalizeRepoPath("src\\config\\loader.cpp") == "src/config/loader.cpp");
	REQUIRE(normalizeRepoPath("./src//config/./loader.cpp") == "src/config/loader.cpp");
	REQUIRE(normalizeRepoPath("/src/main.cpp") == "src/main.cpp");
	REQUIRE(normalizeRepoPath("src/dir/") == "src/dir");
	REQUIRE(normalizeRepoPath("Src/Main.CPP") == "Src/Main.CPP");
	REQUIRE(normalizeRepoPath("").empty());
	REQUIRE(normalizeRepoPath(".").empty());
	REQUIRE(normalizeRepoPath("./").empty());
}

TEST_CASE("PathMatcher compiles and matches standard globs", "[config][pathMatcher]") {
	SECTION("single star does not cross path separators") {
		auto matcher = PathMatcher::compile("*.cpp");
		REQUIRE(matcher.hasValue());
		REQUIRE(matcher.value().kind() == PatternKind::Glob);

		REQUIRE(matcher.value().matches("main.cpp"));
		REQUIRE_FALSE(matcher.value().matches("src/main.cpp"));
		REQUIRE_FALSE(matcher.value().matches("main.hpp"));
	}

	SECTION("double star matches zero or more directories") {
		auto allFiles = PathMatcher::compile("**/*");
		REQUIRE(allFiles.hasValue());
		REQUIRE(allFiles.value().matches("README.md"));
		REQUIRE(allFiles.value().matches("src/main.cpp"));
		REQUIRE(allFiles.value().matches("src/config/pathMatcher.cpp"));

		auto nested = PathMatcher::compile("src/**/test/*.cpp");
		REQUIRE(nested.hasValue());
		REQUIRE(nested.value().matches("src/test/foo.cpp"));
		REQUIRE(nested.value().matches("src/a/test/foo.cpp"));
		REQUIRE(nested.value().matches("src/a/b/test/foo.cpp"));
		REQUIRE_FALSE(nested.value().matches("src/atest/foo.cpp"));
		REQUIRE_FALSE(nested.value().matches("src/test/sub/foo.cpp"));

		auto dirTree = PathMatcher::compile("vendor/**");
		REQUIRE(dirTree.hasValue());
		REQUIRE(dirTree.value().matches("vendor/lib.php"));
		REQUIRE(dirTree.value().matches("vendor/a/b/c.php"));
		REQUIRE_FALSE(dirTree.value().matches("vendor_extra/lib.php"));
		REQUIRE_FALSE(dirTree.value().matches("vendor"));
	}

	SECTION("question mark matches a single non-slash character") {
		auto matcher = PathMatcher::compile("src/file?.cpp");
		REQUIRE(matcher.hasValue());
		REQUIRE(matcher.value().matches("src/file1.cpp"));
		REQUIRE(matcher.value().matches("src/fileA.cpp"));
		REQUIRE_FALSE(matcher.value().matches("src/file12.cpp"));
		REQUIRE_FALSE(matcher.value().matches("src/file/.cpp"));
	}

	SECTION("character classes match and never cross slash") {
		auto positive = PathMatcher::compile("src/v[0-9]/app.cpp");
		REQUIRE(positive.hasValue());
		REQUIRE(positive.value().matches("src/v1/app.cpp"));
		REQUIRE_FALSE(positive.value().matches("src/va/app.cpp"));

		auto negated = PathMatcher::compile("src/[!0-9]*.cpp");
		REQUIRE(negated.hasValue());
		REQUIRE(negated.value().matches("src/app.cpp"));
		REQUIRE_FALSE(negated.value().matches("src/1app.cpp"));
		REQUIRE_FALSE(negated.value().matches("src/sub/app.cpp"));

		// ASCII range '.' (0x2E) to '0' (0x30) spans '/' (0x2F), which must be excluded
		auto slashSpan = PathMatcher::compile("a[.-0]b");
		REQUIRE(slashSpan.hasValue());
		REQUIRE(slashSpan.value().matches("a.b"));
		REQUIRE(slashSpan.value().matches("a0b"));
		REQUIRE_FALSE(slashSpan.value().matches("a/b"));
	}

	SECTION("brace expansion including nested braces") {
		auto simple = PathMatcher::compile("src/**/*.{cpp,hpp}");
		REQUIRE(simple.hasValue());
		REQUIRE(simple.value().matches("src/app.cpp"));
		REQUIRE(simple.value().matches("src/config/loader.hpp"));
		REQUIRE_FALSE(simple.value().matches("src/config/loader.c"));

		auto nested = PathMatcher::compile("{src,include}/**/*.{c,h}{,pp}");
		REQUIRE(nested.hasValue());
		REQUIRE(nested.value().matches("src/main.c"));
		REQUIRE(nested.value().matches("src/main.cpp"));
		REQUIRE(nested.value().matches("include/api/types.h"));
		REQUIRE(nested.value().matches("include/api/types.hpp"));
		REQUIRE_FALSE(nested.value().matches("tests/main.cpp"));
	}

	SECTION("matching is always case-sensitive and normalises backslashes") {
		auto matcher = PathMatcher::compile("src/**/*.cpp");
		REQUIRE(matcher.hasValue());
		REQUIRE(matcher.value().matches("src\\config\\loader.cpp"));
		REQUIRE_FALSE(matcher.value().matches("Src/config/loader.cpp"));
		REQUIRE_FALSE(matcher.value().matches("src/config/loader.CPP"));
	}

	SECTION("escaped metacharacters match literally") {
		auto matcher = PathMatcher::compile("docs/note\\*\\[1\\].txt");
		REQUIRE(matcher.hasValue());
		REQUIRE(matcher.value().matches("docs/note*[1].txt"));
		REQUIRE_FALSE(matcher.value().matches("docs/noteX1.txt"));
	}
}

TEST_CASE("PathMatcher supports regex: prefix with RE2", "[config][pathMatcher]") {
	auto anchored = PathMatcher::compile("regex:^src/.*\\.gen\\.(cpp|hpp)$");
	REQUIRE(anchored.hasValue());
	REQUIRE(anchored.value().kind() == PatternKind::Regex);

	REQUIRE(anchored.value().matches("src/proto/msg.gen.cpp"));
	REQUIRE(anchored.value().matches("src\\proto\\msg.gen.hpp"));
	REQUIRE_FALSE(anchored.value().matches("tests/proto/msg.gen.cpp"));
	REQUIRE_FALSE(anchored.value().matches("src/proto/msg.cpp"));

	auto inlineFlag = PathMatcher::compile("regex:(?i)^readme\\.md$");
	REQUIRE(inlineFlag.hasValue());
	REQUIRE(inlineFlag.value().matches("README.md"));
	REQUIRE(inlineFlag.value().matches("readme.MD"));
	REQUIRE_FALSE(inlineFlag.value().matches("docs/README.md"));
}

TEST_CASE("PathMatcher rejects malformed patterns with clear errors", "[config][pathMatcher]") {
	REQUIRE_FALSE(PathMatcher::compile("").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("regex:").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("regex:[unclosed").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("src/[unclosed").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("src/[z-a].cpp").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("src/{a,b").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("src/a,b}").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("src/trailing\\").hasValue());
	REQUIRE_FALSE(PathMatcher::compile("src/[/].cpp").hasValue());
}
