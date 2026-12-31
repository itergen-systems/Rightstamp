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

#include "config/configLoader.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace {

struct TempDir {
	std::filesystem::path path;

	explicit TempDir(std::string_view suffix) {
		path = std::filesystem::temp_directory_path() / ("rightstamp_test_" + std::string{suffix});
		std::filesystem::remove_all(path);
		std::filesystem::create_directories(path);
	}

	~TempDir() {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}

	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;
	TempDir(TempDir&&) = delete;
	TempDir& operator=(TempDir&&) = delete;
};

void writeFile(const std::filesystem::path& filePath, std::string_view content) {
	std::filesystem::create_directories(filePath.parent_path());
	std::ofstream out(filePath, std::ios::binary);
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string escapeTomlBasicString(std::string_view value) {
	std::string escaped;
	escaped.reserve(value.size());
	for (const char ch : value) {
		if (ch == '\\' || ch == '"') {
			escaped.push_back('\\');
		}
		escaped.push_back(ch);
	}
	return escaped;
}

std::string makeFileConfigToml(std::string_view fileFieldValue) {
	return "[[license]]\nname = \"main\"\nincludes = [\"**/*\"]\nfile = \"" + escapeTomlBasicString(fileFieldValue) +
	    "\"\n";
}

bool hasFileDiagnosticContaining(const std::vector<rightstamp::config::Diagnostic>& diags, std::string_view needle) {
	return std::any_of(diags.begin(), diags.end(), [&](const rightstamp::config::Diagnostic& diag) {
		return diag.section == "license[0]" && diag.key == "file" && diag.message.find(needle) != std::string::npos;
	});
}

struct ScopedCurrentDir {
	std::filesystem::path original;

	explicit ScopedCurrentDir(const std::filesystem::path& target) : original(std::filesystem::current_path()) {
		std::filesystem::current_path(target);
	}

	~ScopedCurrentDir() {
		std::error_code ec;
		std::filesystem::current_path(original, ec);
	}

	ScopedCurrentDir(const ScopedCurrentDir&) = delete;
	ScopedCurrentDir& operator=(const ScopedCurrentDir&) = delete;
	ScopedCurrentDir(ScopedCurrentDir&&) = delete;
	ScopedCurrentDir& operator=(ScopedCurrentDir&&) = delete;
};

struct ScopedRemovePath {
	std::filesystem::path path;

	explicit ScopedRemovePath(std::filesystem::path target) : path(std::move(target)) {}

	~ScopedRemovePath() {
		std::error_code ec;
		std::filesystem::remove(path, ec);
	}

	ScopedRemovePath(const ScopedRemovePath&) = delete;
	ScopedRemovePath& operator=(const ScopedRemovePath&) = delete;
	ScopedRemovePath(ScopedRemovePath&&) = delete;
	ScopedRemovePath& operator=(ScopedRemovePath&&) = delete;
};

bool tryCreateFileSymlink(const std::filesystem::path& target, const std::filesystem::path& linkPath) {
	std::error_code ec;
	std::filesystem::create_symlink(target, linkPath, ec);
#ifdef _WIN32
	return !ec;
#else
	REQUIRE_FALSE(ec);
	return true;
#endif
}

bool tryCreateDirectorySymlink(const std::filesystem::path& target, const std::filesystem::path& linkPath) {
	std::error_code ec;
	std::filesystem::create_directory_symlink(target, linkPath, ec);
#ifdef _WIN32
	return !ec;
#else
	REQUIRE_FALSE(ec);
	return true;
#endif
}

#ifdef _WIN32
bool tryCreateDirectoryJunction(const std::filesystem::path& target, const std::filesystem::path& linkPath) {
	std::wstring cmdLine = L"cmd.exe /d /c mklink /J \"" + linkPath.wstring() + L"\" \"" + target.wstring() + L"\"";
	STARTUPINFOW startupInfo{};
	startupInfo.cb = sizeof(startupInfo);
	PROCESS_INFORMATION procInfo{};
	if (CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
	        &startupInfo, &procInfo) == 0) {
		return false;
	}
	(void)WaitForSingleObject(procInfo.hProcess, INFINITE);
	DWORD exitCode = 1U;
	const BOOL gotExit = GetExitCodeProcess(procInfo.hProcess, &exitCode);
	(void)CloseHandle(procInfo.hThread);
	(void)CloseHandle(procInfo.hProcess);
	return gotExit != 0 && exitCode == 0U;
}
#endif

} // namespace

TEST_CASE("loadConfigFromString parses a full multi-scope configuration", "[config][loader]") {
	constexpr std::string_view tomlText = R"toml(
excludes = ["vendor/**", "node_modules/**", "regex:\\.generated\\."]

[git]
follow_renames = true
respect_gitignore = false

[props]
owner = "Itergen Systems Ltd."
internal = true
year_floor = 2020
tags = ["core", "cpp"]

[[license]]
name = "oss-lib"
includes = ["modules/oss-lib/**"]
text = """
Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }}.
SPDX-License-Identifier: MIT
"""

[license.props]
owner = "OSS Contributors"
spdx = "MIT"

[[license]]
name = "proprietary"
includes = ["**/*"]
excludes = ["docs/**"]
text = "Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }}. All rights reserved.\n"
replaces = ['(?i)copyright \(c\) \d{4}(-\d{4})? Itergen']

[[style]]
extensions = [".php", "js", "ts"]
filenames = ["Makefile"]
style = "slashstar"
accept = ["slashstar", "javadoc", "doubleslash"]

[comment_styles.custom_sql]
line = "-- "

[comment_styles.custom_block]
open = "(*"
line = " * "
close = " *)"
)toml";

	const auto result = rightstamp::config::loadConfigFromString(tomlText);
	REQUIRE(result.hasValue());

	const auto& cfg = result.value();
	REQUIRE(cfg.excludes.size() == 3);
	REQUIRE(cfg.git.followRenames);
	REQUIRE_FALSE(cfg.git.respectGitignore);

	REQUIRE(std::get<std::string>(cfg.props.at("owner")) == "Itergen Systems Ltd.");
	REQUIRE(std::get<bool>(cfg.props.at("internal")) == true);
	REQUIRE(std::get<std::int64_t>(cfg.props.at("year_floor")) == 2020);
	REQUIRE(std::get<std::vector<std::string>>(cfg.props.at("tags")) == std::vector<std::string>{"core", "cpp"});

	REQUIRE(cfg.licenses.size() == 2);
	REQUIRE(cfg.licenses[0].name == "oss-lib");
	REQUIRE(std::get<std::string>(cfg.licenses[0].props.at("owner")) == "OSS Contributors");
	REQUIRE(cfg.licenses[1].name == "proprietary");
	REQUIRE(cfg.licenses[1].replaces.size() == 1);
	REQUIRE(cfg.licenses[1].replaces[0].matches("Copyright (c) 2023-2026 Itergen Systems"));

	REQUIRE(cfg.styles.size() == 1);
	REQUIRE(cfg.styles[0].extensions == std::vector<std::string>{"php", "js", "ts"});
	REQUIRE(cfg.styles[0].filenames == std::vector<std::string>{"Makefile"});
	REQUIRE(cfg.styles[0].style == "slashstar");
	REQUIRE(cfg.styles[0].accept.size() == 3);

	REQUIRE(cfg.commentStyles.size() == 2);
	REQUIRE(cfg.commentStyles.at("custom_sql").line == "-- ");
	REQUIRE(cfg.commentStyles.at("custom_block").open == "(*");
	REQUIRE(cfg.commentStyles.at("custom_block").close == " *)");

	const auto styleRegistry = rightstamp::config::buildStyleRegistry(cfg);
	const auto phpStyle = styleRegistry.resolveForPath("src/index.php");
	REQUIRE(phpStyle.has_value());
	REQUIRE(phpStyle->primary.name == "slashstar");
	const auto makeStyle = styleRegistry.resolveForPath("Makefile");
	REQUIRE(makeStyle.has_value());
	REQUIRE(makeStyle->primary.name == "slashstar");
}

TEST_CASE("loadConfigFromFile resolves relative license file templates", "[config][loader]") {
	const TempDir temp{"config_loader_file"};
	writeFile(temp.path / "headers" / "mit.txt", "Copyright (c) {{ startYear }} {{ props.owner }}.\r\nMIT\r\n");
	writeFile(temp.path / "rightstamp.toml", R"toml(
[[license]]
name = "mit"
includes = ["src/**"]
file = "headers/mit.txt"
)toml");

	const auto result = rightstamp::config::loadConfigFromFile(temp.path / "rightstamp.toml");
	REQUIRE(result.hasValue());
	REQUIRE(result.value().configPath == temp.path / "rightstamp.toml");
	REQUIRE(result.value().licenses.size() == 1);
	REQUIRE(result.value().licenses[0].text == "Copyright (c) {{ startYear }} {{ props.owner }}.\nMIT\n");
	REQUIRE(result.value().licenses[0].sourceFile.has_value());
}

TEST_CASE("loadConfigFromString validates strictly and collects multiple diagnostics", "[config][loader]") {
	SECTION("unknown keys and invalid fields are all reported in one pass") {
		constexpr std::string_view badToml = R"toml(
unknown_top = true

[git]
follow_rename = true

[props]
ratio = 3.14

[[license]]
name = "dup"
includes = []
text = "hi"
file = "other.txt"
replaces = ["[invalid"]
unknown_lic = 1

[[license]]
name = "dup"
includes = ["src/{unclosed"]
extra_bad = "x"

[[style]]
filenames = ["dir/Makefile"]
unknown_style_key = true

[comment_styles.broken]
open = "/*"
)toml";

		const auto result = rightstamp::config::loadConfigFromString(badToml);
		REQUIRE_FALSE(result.hasValue());

		const auto& diags = result.error();
		// Expect at least: unknown_top, follow_rename, float prop, empty includes,
		// mutually exclusive text/file, bad regex, unknown_lic, duplicate name,
		// unclosed brace glob, missing text/file, unknown key in license[1],
		// bad filename separator, missing style, unknown_style_key, broken comment_style
		REQUIRE(diags.size() >= 10);

		const auto hasDiag = [&](std::string_view section, std::string_view key) {
			return std::any_of(diags.begin(), diags.end(),
			    [&](const rightstamp::config::Diagnostic& d) { return d.section == section && d.key == key; });
		};

		REQUIRE(hasDiag("root", "unknown_top"));
		REQUIRE(hasDiag("git", "follow_rename"));
		REQUIRE(hasDiag("props", "ratio"));
		REQUIRE(hasDiag("license[0]", "includes"));
		REQUIRE(hasDiag("license[0]", "file"));
		REQUIRE(hasDiag("license[0]", "replaces[0]"));
		REQUIRE(hasDiag("license[1]", "name"));
		REQUIRE(hasDiag("license[1]", "includes[0]"));
		REQUIRE(hasDiag("style[0]", "style"));
		REQUIRE(hasDiag("comment_styles.broken", ""));
	}

	SECTION("missing license block is rejected") {
		const auto result = rightstamp::config::loadConfigFromString("[git]\nfollow_renames = true\n");
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].key == "license");
	}

	SECTION("TOML syntax error returns diagnostic with line number") {
		const auto result = rightstamp::config::loadConfigFromString("[[license]]\nname = \n");
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].line.has_value());
		REQUIRE_FALSE(result.error()[0].format().empty());
	}

	SECTION("missing referenced license file fails validation") {
		const TempDir temp{"config_loader_missing_file"};
		writeFile(temp.path / "rightstamp.toml", R"toml(
[[license]]
name = "missing"
includes = ["**/*"]
file = "does-not-exist.txt"
)toml");

		const auto result = rightstamp::config::loadConfigFromFile(temp.path / "rightstamp.toml");
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].key == "file");
	}

	SECTION("unknown style names in [[style]] fail validation while custom styles pass") {
		constexpr std::string_view unknownStyleToml = R"toml(
[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright"

[[style]]
extensions = ["php"]
style = "slashstarr"
accept = ["slashstar", "nonexistent"]
)toml";

		const auto bad = rightstamp::config::loadConfigFromString(unknownStyleToml);
		REQUIRE_FALSE(bad.hasValue());
		REQUIRE(bad.error().size() == 2);
		REQUIRE(bad.error()[0].key == "style");
		REQUIRE(bad.error()[1].key == "accept[1]");

		// Custom style declared AFTER [[style]] must still validate cleanly
		constexpr std::string_view customOrderToml = R"toml(
[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright"

[[style]]
extensions = ["ml"]
style = "ocaml"

[comment_styles.ocaml]
open = "(*"
line = " * "
close = " *)"
)toml";

		const auto ok = rightstamp::config::loadConfigFromString(customOrderToml);
		REQUIRE(ok.hasValue());
	}

	SECTION("invalid template syntax in [[license]].text is rejected eagerly on load") {
		constexpr std::string_view badTemplateToml = R"toml(
[[license]]
name = "broken"
includes = ["**/*"]
text = "Copyright (c) {{ years } {% if props.spdx %}MIT"
)toml";

		const auto result = rightstamp::config::loadConfigFromString(badTemplateToml);
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].section == "license[0]");
		REQUIRE(result.error()[0].key == "text");
	}
}

TEST_CASE("loadConfigFromString enforces min_version and short-circuits on older binaries", "[config][loader]") {
	SECTION("satisfied by exact, newer, rc, and dev versions sharing numeric X.Y.Z core") {
		constexpr std::string_view tomlText = R"toml(
min_version = "0.2.0"

[[license]]
name = "main"
includes = ["src/**"]
text = "Copyright (c) {{ startYear }} Itergen Systems Ltd."
)toml";

		for (const std::string_view running :
		    {"0.2.0", "0.2.1", "0.3.0", "1.0.0", "0.2.0-rc.1", "0.2.0-dev.3+abcdef1234", "0.2.0-dev+5397008848"}) {
			const auto res = rightstamp::config::loadConfigFromString(tomlText, std::nullopt, running);
			REQUIRE(res.hasValue());
			REQUIRE(res.value().minVersion == "0.2.0");
		}
	}

	SECTION("older binary short-circuits before unknown keys or newer template filters") {
		constexpr std::string_view futureToml = R"toml(
min_version = "0.3.0"
future_top_level_key = true

[[license]]
name = "future"
includes = ["src/**"]
text = "Copyright {{ startYear | futureFilterThatDoesNotExist }}"
)toml";

		const auto res = rightstamp::config::loadConfigFromString(futureToml, std::nullopt, "0.2.1");
		REQUIRE_FALSE(res.hasValue());
		REQUIRE(res.error().size() == 1);
		REQUIRE(res.error()[0].section == "root");
		REQUIRE(res.error()[0].key == "min_version");
		REQUIRE(res.error()[0].message.find(">= 0.3.0") != std::string::npos);
		REQUIRE(res.error()[0].message.find("0.2.1") != std::string::npos);
	}

	SECTION("malformed min_version values are rejected") {
		const std::array<std::string_view, 6> badSpecs{
		    "min_version = 2",
		    "min_version = \"v0.2.0\"",
		    "min_version = \"0.2\"",
		    "min_version = \"0.2.0-rc.1\"",
		    "min_version = \"01.2.0\"",
		    "min_version = \"\"",
		};
		for (const std::string_view badSpec : badSpecs) {
			const std::string doc =
			    std::string{badSpec} + "\n[[license]]\nname = \"x\"\nincludes = [\"**/*\"]\ntext = \"Copyright\"\n";
			const auto res = rightstamp::config::loadConfigFromString(doc, std::nullopt, "1.0.0");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(res.error().size() == 1);
			REQUIRE(res.error()[0].section == "root");
			REQUIRE(res.error()[0].key == "min_version");
		}
	}
}

TEST_CASE("loadConfigFromString parses and validates preamble_blank_lines and line-style padding", "[config][loader]") {
	SECTION("defaults match 0.1.3 when new layout keys are omitted") {
		constexpr std::string_view minimal = R"toml(
[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml";
		const auto res = rightstamp::config::loadConfigFromString(minimal);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().preambleBlankLines == 1);

		const auto registry = rightstamp::config::buildStyleRegistry(res.value());
		const auto php = registry.resolveForPath("src/Foo.php");
		REQUIRE(php.has_value());
		REQUIRE(php->preambleBlankLines == 1);
		const auto py = registry.resolveForPath("main.py");
		REQUIRE(py.has_value());
		REQUIRE_FALSE(py->primary.padTop);
		REQUIRE_FALSE(py->primary.padBottom);
	}

	SECTION("parses root preamble_blank_lines, per-style override, and pad_top/pad_bottom") {
		constexpr std::string_view tomlText = R"toml(
preamble_blank_lines = 0

[comment_styles.hash]
line = "# "
pad_bottom = true

[comment_styles.hash_framed]
line = "# "
pad_top = true
pad_bottom = true

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."

[[style]]
extensions = ["go"]
style = "slashstar"
preamble_blank_lines = 1

[[style]]
extensions = ["sh"]
filenames = ["pre-commit"]
style = "hash_framed"
accept = ["hash_framed", "hash"]
)toml";
		const auto res = rightstamp::config::loadConfigFromString(tomlText);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().preambleBlankLines == 0);
		REQUIRE(res.value().commentStyles.at("hash").padBottom);
		REQUIRE_FALSE(res.value().commentStyles.at("hash").padTop);
		REQUIRE(res.value().commentStyles.at("hash_framed").padTop);
		REQUIRE(res.value().commentStyles.at("hash_framed").padBottom);
		REQUIRE(res.value().styles[0].preambleBlankLines == 1);
		REQUIRE_FALSE(res.value().styles[1].preambleBlankLines.has_value());

		const auto registry = rightstamp::config::buildStyleRegistry(res.value());
		REQUIRE(registry.resolveForPath("src/Foo.php")->preambleBlankLines == 0);
		REQUIRE(registry.resolveForPath("cmd/main.go")->preambleBlankLines == 1);
		const auto hook = registry.resolveForPath(".githooks/pre-commit");
		REQUIRE(hook.has_value());
		REQUIRE(hook->preambleBlankLines == 0);
		REQUIRE(hook->primary.padTop);
		REQUIRE(hook->primary.padBottom);
	}

	SECTION(
	    "rejects invalid preamble_blank_lines, non-boolean padding, block padding, and whitespace-only line styles") {
		constexpr std::string_view badToml = R"toml(
preamble_blank_lines = 2

[comment_styles.bad_block]
open = "/*"
line = " * "
close = " */"
pad_top = true
pad_bottom = false

[comment_styles.bad_types]
line = "# "
pad_top = "#"
pad_bottom = 1

[comment_styles.blank_line_style]
line = "   "

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."

[[style]]
extensions = ["php"]
style = "slashstar"
preamble_blank_lines = -1

[[style]]
extensions = ["xml"]
style = "html"
preamble_blank_lines = "0"
)toml";

		const auto res = rightstamp::config::loadConfigFromString(badToml);
		REQUIRE_FALSE(res.hasValue());
		const auto& diags = res.error();

		const auto hasDiag = [&](std::string_view section, std::string_view key) {
			return std::any_of(diags.begin(), diags.end(),
			    [&](const rightstamp::config::Diagnostic& d) { return d.section == section && d.key == key; });
		};

		REQUIRE(hasDiag("root", "preamble_blank_lines"));
		REQUIRE(hasDiag("comment_styles.bad_block", "pad_top"));
		REQUIRE(hasDiag("comment_styles.bad_block", "pad_bottom"));
		REQUIRE(hasDiag("comment_styles.bad_types", "pad_top"));
		REQUIRE(hasDiag("comment_styles.bad_types", "pad_bottom"));
		REQUIRE(hasDiag("comment_styles.blank_line_style", "line"));
		REQUIRE(hasDiag("style[0]", "preamble_blank_lines"));
		REQUIRE(hasDiag("style[1]", "preamble_blank_lines"));
	}

	SECTION("older binary short-circuits on min_version before rejecting new layout keys") {
		constexpr std::string_view tomlText = R"toml(
min_version = "0.1.6"
preamble_blank_lines = 0

[comment_styles.hash_closed]
line = "# "
pad_bottom = true

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml";
		const auto res = rightstamp::config::loadConfigFromString(tomlText, std::nullopt, "0.1.3");
		REQUIRE_FALSE(res.hasValue());
		REQUIRE(res.error().size() == 1);
		REQUIRE(res.error()[0].section == "root");
		REQUIRE(res.error()[0].key == "min_version");
		REQUIRE(res.error()[0].message.find(">= 0.1.6") != std::string::npos);
	}
}

TEST_CASE("loadConfigFromString parses and validates header_blank_lines", "[config][loader]") {
	SECTION("defaults to 1 when header_blank_lines is omitted") {
		constexpr std::string_view minimal = R"toml(
[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml";
		const auto res = rightstamp::config::loadConfigFromString(minimal);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().headerBlankLines == 1);

		const auto registry = rightstamp::config::buildStyleRegistry(res.value());
		const auto php = registry.resolveForPath("src/Foo.php");
		REQUIRE(php.has_value());
		REQUIRE(php->headerBlankLines == 1);
		const auto py = registry.resolveForPath("main.py");
		REQUIRE(py.has_value());
		REQUIRE(py->headerBlankLines == 1);
	}

	SECTION("parses top-level header_blank_lines and per-style overrides") {
		constexpr std::string_view rootTwoToml = R"toml(
header_blank_lines = 2

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."

[[style]]
extensions = ["ts"]
style = "slashstar"
header_blank_lines = 1

[[style]]
extensions = ["php"]
filenames = ["console"]
style = "slashstar"
preamble_blank_lines = 0
)toml";
		const auto rootTwoRes = rightstamp::config::loadConfigFromString(rootTwoToml);
		REQUIRE(rootTwoRes.hasValue());
		REQUIRE(rootTwoRes.value().headerBlankLines == 2);
		REQUIRE(rootTwoRes.value().styles[0].headerBlankLines == 1);
		REQUIRE_FALSE(rootTwoRes.value().styles[1].headerBlankLines.has_value());

		const auto rootTwoRegistry = rightstamp::config::buildStyleRegistry(rootTwoRes.value());
		REQUIRE(rootTwoRegistry.resolveForPath("main.py")->headerBlankLines == 2);
		REQUIRE(rootTwoRegistry.resolveForPath("src/app.ts")->headerBlankLines == 1);
		REQUIRE(rootTwoRegistry.resolveForPath("src/Foo.php")->headerBlankLines == 2);
		REQUIRE(rootTwoRegistry.resolveForPath("bin/console")->headerBlankLines == 2);

		constexpr std::string_view styleTwoToml = R"toml(
preamble_blank_lines = 0

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."

[[style]]
extensions = ["php"]
filenames = ["console"]
style = "slashstar"
header_blank_lines = 2
)toml";
		const auto styleTwoRes = rightstamp::config::loadConfigFromString(styleTwoToml);
		REQUIRE(styleTwoRes.hasValue());
		REQUIRE(styleTwoRes.value().headerBlankLines == 1);
		REQUIRE(styleTwoRes.value().styles[0].headerBlankLines == 2);

		const auto styleTwoRegistry = rightstamp::config::buildStyleRegistry(styleTwoRes.value());
		REQUIRE(styleTwoRegistry.resolveForPath("src/Foo.php")->headerBlankLines == 2);
		REQUIRE(styleTwoRegistry.resolveForPath("bin/console")->headerBlankLines == 2);
		REQUIRE(styleTwoRegistry.resolveForPath("src/app.ts")->headerBlankLines == 1);
		REQUIRE(styleTwoRegistry.resolveForPath("scripts/main.py")->headerBlankLines == 1);
	}

	SECTION("rejects out-of-range and non-integer header_blank_lines at root and in [[style]]") {
		constexpr std::string_view badRootZero = R"toml(
header_blank_lines = 0

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."

[[style]]
extensions = ["php"]
style = "slashstar"
header_blank_lines = -1

[[style]]
extensions = ["ts"]
style = "slashstar"
header_blank_lines = 3

[[style]]
extensions = ["py"]
style = "hash"
header_blank_lines = "2"

[[style]]
extensions = ["sql"]
style = "sql"
header_blank_lines = true
)toml";
		const auto res = rightstamp::config::loadConfigFromString(badRootZero);
		REQUIRE_FALSE(res.hasValue());
		const auto& diags = res.error();

		const auto hasDiagWithMessage = [&](std::string_view section, std::string_view key, std::string_view message) {
			return std::any_of(diags.begin(), diags.end(), [&](const rightstamp::config::Diagnostic& d) {
				return d.section == section && d.key == key && d.message == message;
			});
		};

		REQUIRE(hasDiagWithMessage("root", "header_blank_lines", "expected 1 or 2"));
		REQUIRE(hasDiagWithMessage("style[0]", "header_blank_lines", "expected 1 or 2"));
		REQUIRE(hasDiagWithMessage("style[1]", "header_blank_lines", "expected 1 or 2"));
		REQUIRE(hasDiagWithMessage("style[2]", "header_blank_lines", "expected an integer (1 or 2)"));
		REQUIRE(hasDiagWithMessage("style[3]", "header_blank_lines", "expected an integer (1 or 2)"));

		constexpr std::string_view badRootType = R"toml(
header_blank_lines = "2"

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml";
		const auto typeRes = rightstamp::config::loadConfigFromString(badRootType);
		REQUIRE_FALSE(typeRes.hasValue());
		REQUIRE(typeRes.error().size() == 1);
		REQUIRE(typeRes.error()[0].section == "root");
		REQUIRE(typeRes.error()[0].key == "header_blank_lines");
		REQUIRE(typeRes.error()[0].message == "expected an integer (1 or 2)");
	}

	SECTION("older binary short-circuits on min_version before rejecting header_blank_lines") {
		constexpr std::string_view tomlText = R"toml(
min_version = "0.2.1"
header_blank_lines = 2

[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml";
		const auto res = rightstamp::config::loadConfigFromString(tomlText, std::nullopt, "0.2.0");
		REQUIRE_FALSE(res.hasValue());
		REQUIRE(res.error().size() == 1);
		REQUIRE(res.error()[0].section == "root");
		REQUIRE(res.error()[0].key == "min_version");
		REQUIRE(res.error()[0].message.find(">= 0.2.1") != std::string::npos);
	}
}

TEST_CASE("loadConfigFromFile accepts valid confined licence template paths", "[config][loader]") {
	const TempDir temp{"config_loader_confined_ok"};
	const std::filesystem::path configDir = temp.path / "repo";
	writeFile(configDir / "HEADER.txt", "Root Header");
	writeFile(configDir / "headers" / "sub" / "mit.txt", "Nested MIT");
	writeFile(configDir / "..mit.txt", "Leading Dots");
	writeFile(configDir / "headers" / "v1..v2.txt", "Double Dots In Name");

	const std::filesystem::path canonicalConfigDir = std::filesystem::canonical(configDir);

	SECTION("accepts simple, dotted, nested, and intra-directory parent segments") {
		const std::vector<std::pair<std::string_view, std::pair<std::string_view, std::filesystem::path>>> cases{
		    {"HEADER.txt", {"Root Header", canonicalConfigDir / "HEADER.txt"}},
		    {"./HEADER.txt", {"Root Header", canonicalConfigDir / "HEADER.txt"}},
		    {"headers/sub/mit.txt", {"Nested MIT", canonicalConfigDir / "headers" / "sub" / "mit.txt"}},
		    {"./headers/./sub/mit.txt", {"Nested MIT", canonicalConfigDir / "headers" / "sub" / "mit.txt"}},
		    {"headers/../HEADER.txt", {"Root Header", canonicalConfigDir / "HEADER.txt"}},
		    {"headers/sub/../v1..v2.txt", {"Double Dots In Name", canonicalConfigDir / "headers" / "v1..v2.txt"}},
		    {"..mit.txt", {"Leading Dots", canonicalConfigDir / "..mit.txt"}},
		};

		for (const auto& [relPath, expected] : cases) {
			INFO("file = " << relPath);
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(relPath));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE(res.hasValue());
			REQUIRE(res.value().licenses[0].text == expected.first);
			REQUIRE(res.value().licenses[0].sourceFile == expected.second);
		}
	}

	SECTION("accepts bare relative config filename resolved against current working directory") {
		writeFile(configDir / "rightstamp.toml", makeFileConfigToml("HEADER.txt"));
		const ScopedCurrentDir cwdGuard{configDir};
		const auto res = rightstamp::config::loadConfigFromFile("rightstamp.toml");
		REQUIRE(res.hasValue());
		REQUIRE(res.value().licenses[0].text == "Root Header");
		REQUIRE(res.value().licenses[0].sourceFile == canonicalConfigDir / "HEADER.txt");
	}

	SECTION("allows symlinked ancestor directory above the config directory") {
		const std::filesystem::path ancestorLink = temp.path / "ancestor_link";
		const ScopedRemovePath removeLink{ancestorLink};
		if (!tryCreateDirectorySymlink(configDir, ancestorLink)) {
			SKIP("creating symbolic links is not permitted in this Windows environment");
		}
		writeFile(configDir / "rightstamp.toml", makeFileConfigToml("headers/sub/mit.txt"));
		const auto res = rightstamp::config::loadConfigFromFile(ancestorLink / "rightstamp.toml");
		REQUIRE(res.hasValue());
		REQUIRE(res.value().licenses[0].text == "Nested MIT");
		REQUIRE(res.value().licenses[0].sourceFile == canonicalConfigDir / "headers" / "sub" / "mit.txt");
	}

#ifdef _WIN32
	SECTION("allows NTFS junction ancestor directory above the config directory") {
		const std::filesystem::path ancestorJunction = temp.path / "ancestor_junction";
		const ScopedRemovePath removeJunction{ancestorJunction};
		REQUIRE(tryCreateDirectoryJunction(configDir, ancestorJunction));
		writeFile(configDir / "rightstamp.toml", makeFileConfigToml("headers/sub/mit.txt"));
		const auto res = rightstamp::config::loadConfigFromFile(ancestorJunction / "rightstamp.toml");
		REQUIRE(res.hasValue());
		REQUIRE(res.value().licenses[0].text == "Nested MIT");
		REQUIRE(res.value().licenses[0].sourceFile == canonicalConfigDir / "headers" / "sub" / "mit.txt");
	}
#endif
}

TEST_CASE("loadConfigFromFile rejects absolute, rooted, invalid, and escaping template paths", "[config][loader]") {
	const TempDir temp{"config_loader_confined_reject"};
	const std::filesystem::path configDir = temp.path / "repo";
	const std::filesystem::path outsideDir = temp.path / "outside";
	writeFile(configDir / "HEADER.txt", "Safe Header");
	writeFile(configDir / "headers" / "mit.txt", "MIT");
	writeFile(outsideDir / "secret.txt", "TOP SECRET");

	SECTION("rejects absolute paths outside and inside the config directory") {
		const std::vector<std::filesystem::path> absPaths{
		    outsideDir / "secret.txt",
		    configDir / "HEADER.txt",
		};
		for (const std::filesystem::path& absPath : absPaths) {
			INFO("absPath = " << absPath.string());
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(absPath.string()));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(hasFileDiagnosticContaining(res.error(), "relative"));
		}

		const auto noBaseRes = rightstamp::config::loadConfigFromString(
		    makeFileConfigToml((outsideDir / "secret.txt").string()), std::nullopt);
		REQUIRE_FALSE(noBaseRes.hasValue());
		REQUIRE(hasFileDiagnosticContaining(noBaseRes.error(), "relative"));
	}

	SECTION("rejects trailing slashes, dot leaves, and directories") {
		const std::vector<std::pair<std::string_view, std::string_view>> cases{
		    {"headers/", "regular file"},
		    {"HEADER.txt/", "regular file"},
		    {".", "regular file"},
		    {"headers/.", "regular file"},
		    {"headers/..", "regular file"},
		    {"headers", "regular file"},
		};
		for (const auto& [relPath, expectedNeedle] : cases) {
			INFO("file = " << relPath);
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(relPath));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(hasFileDiagnosticContaining(res.error(), expectedNeedle));
		}
	}

	SECTION("rejects embedded NUL byte in template path") {
		writeFile(configDir / "rightstamp.toml",
		    "[[license]]\nname = \"main\"\nincludes = [\"**/*\"]\nfile = \"HEADER.txt\\u0000ignored\"\n");
		const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
		REQUIRE_FALSE(res.hasValue());
		REQUIRE(hasFileDiagnosticContaining(res.error(), "NUL"));
	}

	SECTION("rejects parent-directory escapes, escape-and-reenter, and invalid intermediate segments") {
		const std::vector<std::pair<std::string, std::string_view>> cases{
		    {"../outside/secret.txt", "escapes"},
		    {"headers/../../outside/secret.txt", "escapes"},
		    {"../repo/HEADER.txt", "escapes"},
		    {"missing_dir/../HEADER.txt", "does not exist"},
		    {"HEADER.txt/../HEADER.txt", "not a directory"},
		};
		for (const auto& [relPath, expectedNeedle] : cases) {
			INFO("file = " << relPath);
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(relPath));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(hasFileDiagnosticContaining(res.error(), expectedNeedle));
		}
	}

#ifdef _WIN32
	SECTION("rejects Windows root-relative, drive-relative, UNC, ADS, and device paths") {
		const std::vector<std::pair<std::string_view, std::string_view>> cases{
		    {R"(\Windows\win.ini)", "relative"},
		    {"/secret.txt", "relative"},
		    {"C:secret.txt", "relative"},
		    {R"(\\server\share\secret.txt)", "relative"},
		    {"HEADER.txt:ads", ":"},
		    {"NUL", "regular file"},
		};
		for (const auto& [relPath, expectedNeedle] : cases) {
			INFO("file = " << relPath);
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(relPath));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(hasFileDiagnosticContaining(res.error(), expectedNeedle));
		}
	}
#endif
}

TEST_CASE("loadConfigFromFile refuses symlinks, junctions, and non-regular template files", "[config][loader]") {
	const TempDir temp{"config_loader_symlinks"};
	const std::filesystem::path configDir = temp.path / "repo";
	const std::filesystem::path outsideDir = temp.path / "outside";
	writeFile(configDir / "HEADER.txt", "Safe Root Header");
	writeFile(configDir / "real.txt", "Real Inside File");
	writeFile(configDir / "real_headers" / "mit.txt", "Real Inside Dir");
	writeFile(outsideDir / "secret.txt", "PRIVATE SSH KEY");

	SECTION("rejects file symlinks pointing outside, inside, or dangling") {
		const std::filesystem::path linkOut = configDir / "link_out.txt";
		const std::filesystem::path linkIn = configDir / "link_in.txt";
		const std::filesystem::path linkDangling = configDir / "link_dangling.txt";
		if (!tryCreateFileSymlink(outsideDir / "secret.txt", linkOut)) {
			SKIP("creating symbolic links is not permitted in this Windows environment");
		}
		REQUIRE(tryCreateFileSymlink(configDir / "real.txt", linkIn));
		REQUIRE(tryCreateFileSymlink(outsideDir / "missing.txt", linkDangling));

		for (const std::string_view relPath : {"link_out.txt", "link_in.txt", "link_dangling.txt"}) {
			INFO("file = " << relPath);
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(relPath));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(hasFileDiagnosticContaining(res.error(), "symbolic link"));
		}
	}

	SECTION("rejects directory symlinks pointing outside, inside, and followed by parent traversal") {
		const std::filesystem::path dirLinkOut = configDir / "dir_out";
		const std::filesystem::path dirLinkIn = configDir / "dir_in";
		const ScopedRemovePath removeOut{dirLinkOut};
		const ScopedRemovePath removeIn{dirLinkIn};
		if (!tryCreateDirectorySymlink(outsideDir, dirLinkOut)) {
			SKIP("creating symbolic links is not permitted in this Windows environment");
		}
		REQUIRE(tryCreateDirectorySymlink(configDir / "real_headers", dirLinkIn));

		for (const std::string_view relPath : {"dir_out/secret.txt", "dir_in/mit.txt", "dir_in/../HEADER.txt"}) {
			INFO("file = " << relPath);
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(relPath));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(hasFileDiagnosticContaining(res.error(), "symbolic link"));
		}
	}

#ifdef _WIN32
	SECTION("rejects NTFS directory junctions pointing outside, inside, and followed by parent traversal") {
		const std::filesystem::path juncOut = configDir / "junc_out";
		const std::filesystem::path juncIn = configDir / "junc_in";
		const ScopedRemovePath removeOut{juncOut};
		const ScopedRemovePath removeIn{juncIn};
		REQUIRE(tryCreateDirectoryJunction(outsideDir, juncOut));
		REQUIRE(tryCreateDirectoryJunction(configDir / "real_headers", juncIn));

		for (const std::string_view relPath : {"junc_out/secret.txt", "junc_in/mit.txt", "junc_in/../HEADER.txt"}) {
			INFO("file = " << relPath);
			writeFile(configDir / "rightstamp.toml", makeFileConfigToml(relPath));
			const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(hasFileDiagnosticContaining(res.error(), "symbolic link"));
		}
	}
#else
	SECTION("rejects FIFO special file without blocking") {
		const std::filesystem::path fifoPath = configDir / "pipe.txt";
		REQUIRE(::mkfifo(fifoPath.c_str(), 0600) == 0);
		writeFile(configDir / "rightstamp.toml", makeFileConfigToml("pipe.txt"));
		const auto res = rightstamp::config::loadConfigFromFile(configDir / "rightstamp.toml");
		REQUIRE_FALSE(res.hasValue());
		REQUIRE(hasFileDiagnosticContaining(res.error(), "regular file"));
	}

	SECTION("rejects FIFO config file directly without blocking") {
		const std::filesystem::path fifoPath = configDir / "config_pipe.toml";
		REQUIRE(::mkfifo(fifoPath.c_str(), 0600) == 0);
		const auto res = rightstamp::config::loadConfigFromFile(fifoPath);
		REQUIRE_FALSE(res.hasValue());
		REQUIRE_FALSE(res.error().empty());
		REQUIRE(res.error()[0].message.find("regular file") != std::string::npos);
	}
#endif
}
