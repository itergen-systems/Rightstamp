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

#include "util/terminalSanitizer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>

using rightstamp::util::sanitizeForDisplay;

TEST_CASE("sanitizeForDisplay preserves printable ASCII and valid UTF-8 paths", "[util][terminalSanitizer]") {
	REQUIRE(sanitizeForDisplay("src/main.cpp") == "src/main.cpp");
	REQUIRE(sanitizeForDisplay("a/b c-d_e.hpp") == "a/b c-d_e.hpp");
	REQUIRE(
	    sanitizeForDisplay("\xE6\xBA\x90/\xE6\x96\x87\xE4\xBB\xB6.cpp") == "\xE6\xBA\x90/\xE6\x96\x87\xE4\xBB\xB6.cpp");
	REQUIRE(sanitizeForDisplay("caf\xC3\xA9.py") == "caf\xC3\xA9.py");
	REQUIRE(sanitizeForDisplay("").empty());
}

TEST_CASE(
    "sanitizeForDisplay escapes line breaks, tabs, C0 controls, DEL, and invalid UTF-8", "[util][terminalSanitizer]") {
	REQUIRE(sanitizeForDisplay("a\nb\rc\td") == R"(a\nb\rc\td)");
	REQUIRE(sanitizeForDisplay("a\nneeds update: fake.cpp") == R"(a\nneeds update: fake.cpp)");
	REQUIRE(sanitizeForDisplay("\x1B[31mred.cpp\x1B[0m") == R"(\x1b[31mred.cpp\x1b[0m)");
	REQUIRE(sanitizeForDisplay(std::string_view{"a\0b", 3}) == R"(a\x00b)");
	REQUIRE(sanitizeForDisplay("a\x1E"
	                           "b\x1F"
	                           "c\x7F") == R"(a\x1eb\x1fc\x7f)");
	REQUIRE(sanitizeForDisplay("\x9B"
	                           "31m") == R"(\x9b31m)");
	REQUIRE(sanitizeForDisplay("\xFF\xC0\xAF") == R"(\xff\xc0\xaf)");
}

TEST_CASE(
    "sanitizeForDisplay escapes Unicode C1 controls, line separators, and bidi controls", "[util][terminalSanitizer]") {
	REQUIRE(sanitizeForDisplay("\xC2\x9B"
	                           "31m") == R"(\u009b31m)");
	REQUIRE(sanitizeForDisplay("\xC2\x80") == R"(\u0080)");
	REQUIRE(sanitizeForDisplay("a\xE2\x80\xA8"
	                           "b\xE2\x80\xA9"
	                           "c") == R"(a\u2028b\u2029c)");
	REQUIRE(sanitizeForDisplay("\xE2\x80\xAE"
	                           "exe.txt") == R"(\u202eexe.txt)");
	REQUIRE(sanitizeForDisplay("\xD8\x9C\xE2\x80\x8E\xE2\x80\x8F\xE2\x81\xA6\xE2\x81\xA9") ==
	    R"(\u061c\u200e\u200f\u2066\u2069)");
}
