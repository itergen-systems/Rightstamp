/*
 * Copyright (c) 2026-2027 Itergen Systems Ltd.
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

#include "app.hpp"
#include "git/processRunner.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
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

struct TempGitRepo {
	std::filesystem::path path;

	explicit TempGitRepo(std::string_view suffix) {
		path = std::filesystem::temp_directory_path() / ("rightstamp_e2e_" + std::string{suffix});
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
		std::filesystem::create_directories(path);
		runGitOk({"init"});
		runGitOk({"config", "user.name", "Test Author"});
		runGitOk({"config", "user.email", "test@example.com"});
		runGitOk({"config", "commit.gpgsign", "false"});
		runGitOk({"config", "core.autocrlf", "false"});
	}

	~TempGitRepo() {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}

	TempGitRepo(const TempGitRepo&) = delete;
	TempGitRepo& operator=(const TempGitRepo&) = delete;
	TempGitRepo(TempGitRepo&&) = delete;
	TempGitRepo& operator=(TempGitRepo&&) = delete;

	void writeFile(std::string_view relPath, std::string_view content) const {
		const std::filesystem::path full = path / std::filesystem::path{relPath};
		std::filesystem::create_directories(full.parent_path());
		std::ofstream out(full, std::ios::binary);
		out.write(content.data(), static_cast<std::streamsize>(content.size()));
	}

	[[nodiscard]] std::string readFile(std::string_view relPath) const {
		std::ifstream in(path / std::filesystem::path{relPath}, std::ios::binary);
		std::ostringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	void runGitOk(std::vector<std::string> gitArgs, std::vector<std::pair<std::string, std::string>> env = {}) const {
		std::vector<std::string> fullArgs;
		fullArgs.emplace_back("git");
		for (std::string& a : gitArgs) {
			fullArgs.push_back(std::move(a));
		}
		const auto res = rightstamp::git::runProcess(rightstamp::git::ProcessRequest{std::move(fullArgs), path, env});
		if (!res) {
			FAIL(res.error());
		}
		if (res.value().exitCode != 0) {
			FAIL("git command failed: " + res.value().stderrData);
		}
	}

	void commitAt(std::string_view message, std::string_view isoDate) const {
		runGitOk({"commit", "--no-gpg-sign", "-m", std::string{message}},
		    {
		        {"GIT_AUTHOR_DATE", std::string{isoDate}},
		        {"GIT_COMMITTER_DATE", std::string{isoDate}},
		    });
	}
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

struct ScopedRemoveDir {
	std::filesystem::path path;

	explicit ScopedRemoveDir(std::filesystem::path target) : path(std::move(target)) {}

	~ScopedRemoveDir() {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}

	ScopedRemoveDir(const ScopedRemoveDir&) = delete;
	ScopedRemoveDir& operator=(const ScopedRemoveDir&) = delete;
	ScopedRemoveDir(ScopedRemoveDir&&) = delete;
	ScopedRemoveDir& operator=(ScopedRemoveDir&&) = delete;
};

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

TEST_CASE("CLI end-to-end pre-commit fix, originalComment year preservation, renames, multi-scope, and CI stability",
    "[app][e2e]") {
	const TempGitRepo repo{"full_workflow"};

	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["vendor/**", "rightstamp.toml"]

[git]
follow_renames = true
respect_gitignore = true

[props]
project = "AcmeCore"
owner = "Acme Technologies Ltd."

[[license]]
name = "oss-lib"
includes = ["modules/oss/**"]
text = """
Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }}.
SPDX-License-Identifier: MIT
"""

[[license]]
name = "proprietary"
includes = ["**/*"]
text = """
=== {{ project }} ({{ filename }}) ===

{% set headerYear = originalComment | regexExtract("Copyright \\(c\\) (\\d{4})", 1) | toInt %}
{% set creationYear = headerYear ?? startYear %}
NOTICE OF LICENCE AND COPYRIGHT
Copyright (c) {{ creationYear }}{% if endYear > creationYear %}-{{ endYear }}{% endif %} {{ props.owner }}.
All rights reserved.

Acme Technologies Ltd. is a subsidiary of Acme Holdings Ltd. (Est. 1998).
"""
replaces = ['(?i)copyright \(c\) \d{4}(-\d{4})? Acme']

[[style]]
extensions = ["php", "cpp"]
style = "slashstar"
accept = ["slashstar", "javadoc", "doubleslash"]
)toml");

	// 2022: commit a PHP file carrying a pre-git 2018 JetBrains header, a plain git-history file,
	// and a third-party MIT file.
	repo.writeFile("src/Legacy.php",
	    "<?php\n"
	    "/**\n"
	    " * === AcmeCore (Legacy.php) ===\n"
	    " *\n"
	    " * NOTICE OF LICENCE AND COPYRIGHT\n"
	    " * Copyright (c) 2018-2022 Acme Technologies Ltd.\n"
	    " * Old JetBrains notice (Est. 1998).\n"
	    " */\n"
	    "\n"
	    "namespace App;\n"
	    "function alpha() { return 1; }\n"
	    "function beta() { return 2; }\n"
	    "function gamma() { return 3; }\n"
	    "function delta() { return 4; }\n");
	repo.writeFile("src/HistoryOnly.cpp",
	    "namespace app {\n"
	    "int a() { return 1; }\n"
	    "int b() { return 2; }\n"
	    "int c() { return 3; }\n"
	    "int d() { return 4; }\n"
	    "}\n");
	repo.writeFile("src/ThirdParty.cpp",
	    "/*\n"
	    " * Copyright (c) 2019 External Author.\n"
	    " * Permission is hereby granted, free of charge...\n"
	    " */\n"
	    "\n"
	    "int ext() { return 0; }\n");
	repo.writeFile("vendor/skip.cpp", "int skipped() { return 0; }\n");
	repo.writeFile("data.json", "{\"ok\": true}\n");
	repo.runGitOk({"add", "."});
	repo.commitAt("initial 2022", "2022-04-10T12:00:00+00:00");

	// 2026: rename Legacy.php -> Modern.php (staged!), rename HistoryOnly.cpp -> RenamedHistory.cpp,
	// and add a new OSS module file.
	repo.runGitOk({"mv", "src/Legacy.php", "src/Modern.php"});
	repo.runGitOk({"mv", "src/HistoryOnly.cpp", "src/RenamedHistory.cpp"});
	repo.writeFile("modules/oss/util.cpp", "int util() { return 42; }\n");
	repo.runGitOk({"add", "modules/oss/util.cpp"});

	// 1. Pre-commit hook style `fix --` with zero paths is a clean no-op
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 2> args{"fix", "--"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}

	// 2. CI check before fix reports ChangesNeeded (exit 1)
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"check"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::ChangesNeeded);
		REQUIRE(out.str().find("needs update: src/Modern.php") != std::string::npos);
		REQUIRE(out.str().find("needs update: src/RenamedHistory.cpp") != std::string::npos);
		REQUIRE(out.str().find("needs update: modules/oss/util.cpp") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	// 3. Pre-commit hook runs `rightstamp fix -- <staged files>`
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 5> args{
		    "fix", "--", "src/Modern.php", "src/RenamedHistory.cpp", "modules/oss/util.cpp"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().find("updated: src/Modern.php") != std::string::npos);
		REQUIRE(out.str().find("updated: src/RenamedHistory.cpp") != std::string::npos);
		REQUIRE(out.str().find("updated: modules/oss/util.cpp") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	// Modern.php preserved pre-git 2018 from originalComment (ignoring 1998!) -> 2018-2026,
	// updated filename to Modern.php, and kept <?php preamble!
	const std::string modernContent = repo.readFile("src/Modern.php");
	REQUIRE(modernContent.starts_with("<?php\n\n/*\n * === AcmeCore (Modern.php) ===\n"));
	REQUIRE(modernContent.find("Copyright (c) 2018-2026 Acme Technologies Ltd.") != std::string::npos);
	REQUIRE(modernContent.find("(Est. 1998).") != std::string::npos);

	// RenamedHistory.cpp had no prior header -> fell back to git first commit year 2022 -> 2022-2026!
	const std::string historyContent = repo.readFile("src/RenamedHistory.cpp");
	REQUIRE(historyContent.find("=== AcmeCore (RenamedHistory.cpp) ===") != std::string::npos);
	REQUIRE(historyContent.find("Copyright (c) 2022-2026 Acme Technologies Ltd.") != std::string::npos);

	// modules/oss/util.cpp got MIT scope with single year 2026
	const std::string ossContent = repo.readFile("modules/oss/util.cpp");
	REQUIRE(ossContent.find("Copyright (c) 2026 Acme Technologies Ltd.") != std::string::npos);
	REQUIRE(ossContent.find("SPDX-License-Identifier: MIT") != std::string::npos);

	// Re-stage and commit in 2026 (just like `.githooks/pre-commit`)
	repo.runGitOk({"add", "src/Modern.php", "src/RenamedHistory.cpp", "modules/oss/util.cpp"});
	repo.commitAt("2026 commit", "2026-12-16T10:00:00+00:00");

	// 4. CI check on clean checkout in 2026 passes silently
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"check"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}

	// 5. CI check in a FUTURE year (2029) still passes cleanly on untouched files!
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 2> args{"check", "--verbose"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2029) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().find("unchanged: src/Modern.php") != std::string::npos);
		REQUIRE(out.str().find("unchanged: src/RenamedHistory.cpp") != std::string::npos);
		REQUIRE(out.str().find("skipped (foreign license): src/ThirdParty.cpp") != std::string::npos);
		REQUIRE(out.str().find("skipped (excluded): vendor/skip.cpp") != std::string::npos);
		REQUIRE(out.str().find("skipped (unsupported file type): data.json") != std::string::npos);
		REQUIRE(out.str().find("summary:") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	// 6. Shallow clone fails without --allow-shallow and bypasses with --allow-shallow
	const auto headOid =
	    rightstamp::git::runProcess(rightstamp::git::ProcessRequest{{"git", "rev-parse", "HEAD"}, repo.path, {}});
	REQUIRE(headOid.hasValue());
	repo.writeFile(".git/shallow", headOid.value().stdoutData);

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"check"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
		REQUIRE(err.str().find("fetch-depth: 0") != std::string::npos);
	}
	{
		// With --allow-shallow, the shallow guard is bypassed cleanly (and originalComment preserves 2018/2022).
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 2> fullArgs{"check", "--allow-shallow"};
		REQUIRE(rightstamp::run(fullArgs, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(err.str().empty());
	}
}

TEST_CASE("CLI refuses to write a header that a git author name would break out of", "[app][e2e][security]") {
	const TempGitRepo repo{"author_injection"};

	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = """
Copyright (c) {{ startYear }} ACME Ltd.
Authors: {{ authors | join(", ") }}
"""
)toml");

	const std::string cppBody = "int main() { return 0; }\n";
	const std::string pyBody = "print('hi')\n";
	repo.writeFile("a.cpp", cppBody);
	repo.writeFile("b.py", pyBody);
	repo.runGitOk({"add", "."});
	repo.runGitOk({"commit", "--no-gpg-sign", "-m", "init", "--author=*/ #include \"evil.h\" /* <x@example.invalid>"},
	    {
	        {"GIT_AUTHOR_DATE", "2026-01-10T12:00:00+00:00"},
	        {"GIT_COMMITTER_DATE", "2026-01-10T12:00:00+00:00"},
	    });

	std::ostringstream out;
	std::ostringstream err;
	const std::array<std::string_view, 1> args{"fix"};
	REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);

	// The block-comment file is refused and left byte-for-byte as it was.
	REQUIRE(err.str().find("a.cpp") != std::string::npos);
	REQUIRE(err.str().find("comment terminator '*/'") != std::string::npos);
	REQUIRE(repo.readFile("a.cpp") == cppBody);

	// The same text cannot escape a line comment, so that file is stamped as usual.
	REQUIRE(out.str().find("updated: b.py") != std::string::npos);
	REQUIRE(repo.readFile("b.py").starts_with("# Copyright (c) 2026 ACME Ltd.\n# Authors: */ #include"));
}

TEST_CASE("CLI handles non-ASCII file names in full scans, directory arguments and file arguments", "[app][e2e]") {
	const TempGitRepo repo{"non_ascii_names"};

	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = """
Copyright (c) {{ startYear }} ACME Ltd.
"""
)toml");

	// UTF-8 for a CJK directory and file name: outside every single-byte Windows code page.
	const std::string relPath = "\xE6\xBA\x90/\xE6\x96\x87\xE4\xBB\xB6.cpp";
	repo.writeFile(relPath, "int a;\n");
	repo.writeFile("plain.cpp", "int b;\n");
	repo.runGitOk({"add", "."});
	repo.commitAt("init", "2026-01-10T12:00:00+00:00");

	const auto runArgs = [&repo](std::span<const std::string_view> args, std::string& outText, std::string& errText) {
		std::ostringstream out;
		std::ostringstream err;
		const auto code = rightstamp::run(args, repo.path, out, err, 2026);
		outText = out.str();
		errText = err.str();
		return code;
	};

	std::string out;
	std::string err;

	// Each way of naming the file must find it and report that it needs a header.
	const std::array<std::string_view, 1> fullScan{"check"};
	REQUIRE(runArgs(fullScan, out, err) == rightstamp::ExitCode::ChangesNeeded);
	REQUIRE(err.empty());
	REQUIRE(out.find("needs update: " + relPath) != std::string::npos);

	const std::array<std::string_view, 3> dirArg{"check", "--", "."};
	REQUIRE(runArgs(dirArg, out, err) == rightstamp::ExitCode::ChangesNeeded);
	REQUIRE(err.empty());
	REQUIRE(out.find("needs update: " + relPath) != std::string::npos);

	const std::array<std::string_view, 3> fileArg{"check", "--", relPath};
	REQUIRE(runArgs(fileArg, out, err) == rightstamp::ExitCode::ChangesNeeded);
	REQUIRE(err.empty());
	REQUIRE(out.find("needs update: " + relPath) != std::string::npos);

	const std::array<std::string_view, 1> fix{"fix"};
	REQUIRE(runArgs(fix, out, err) == rightstamp::ExitCode::Ok);
	REQUIRE(err.empty());
	REQUIRE(repo.readFile(relPath) == "/*\n * Copyright (c) 2026 ACME Ltd.\n */\n\nint a;\n");

	REQUIRE(runArgs(fullScan, out, err) == rightstamp::ExitCode::Ok);
}

TEST_CASE("CLI preserves Docker parser directives above copyright headers", "[app][e2e]") {
	const TempGitRepo repo{"docker_directives"};

	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = """
{% set headerYear = originalComment | regexExtract("Copyright \\(c\\) (\\d{4})", 1) | toInt %}
{% set creationYear = headerYear ?? startYear %}
Copyright (c) {{ creationYear }}{% if endYear > creationYear %}-{{ endYear }}{% endif %} Example Ltd.
"""
)toml");

	repo.writeFile("Dockerfile", "# syntax=docker/dockerfile:1\nFROM alpine\n");
	repo.writeFile("docker/app.dockerfile",
	    "# syntax=docker/dockerfile:1\n"
	    "# escape=`\n"
	    "\n"
	    "# Copyright (c) 2021-2023 Example Ltd.\n"
	    "\n"
	    "FROM alpine\n");
	repo.runGitOk({"add", "."});
	repo.commitAt("init", "2024-05-01T12:00:00+00:00");

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"check"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::ChangesNeeded);
		REQUIRE(out.str().find("needs update: Dockerfile") != std::string::npos);
		REQUIRE(out.str().find("needs update: docker/app.dockerfile") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"fix"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(err.str().empty());
	}

	REQUIRE(repo.readFile("Dockerfile") ==
	    "# syntax=docker/dockerfile:1\n"
	    "\n"
	    "# Copyright (c) 2024-2026 Example Ltd.\n"
	    "\n"
	    "FROM alpine\n");

	// Preserved pre-git 2021 year via originalComment after skipping stacked directives!
	REQUIRE(repo.readFile("docker/app.dockerfile") ==
	    "# syntax=docker/dockerfile:1\n"
	    "# escape=`\n"
	    "\n"
	    "# Copyright (c) 2021-2026 Example Ltd.\n"
	    "\n"
	    "FROM alpine\n");

	// Running fix a second time changes nothing, and check exits 0
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> fixArgs{"fix"};
		REQUIRE(rightstamp::run(fixArgs, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> checkArgs{"check"};
		REQUIRE(rightstamp::run(checkArgs, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}
}

TEST_CASE("CLI skips un-smudged Git LFS pointer files in check and fix modes", "[app][e2e]") {
	const TempGitRepo repo{"git_lfs_pointers"};

	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."

[[style]]
extensions = ["svg"]
style = "html"
)toml");

	const std::string lfsPointer = "version https://git-lfs.github.com/spec/v1\n"
	                               "oid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\n"
	                               "size 8192\n";
	repo.writeFile("assets/logo.svg", lfsPointer);
	repo.runGitOk({"add", "."});
	repo.commitAt("init", "2026-01-10T12:00:00+00:00");

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 2> args{"check", "--verbose"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().find("skipped (git lfs pointer): assets/logo.svg") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"fix"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
		REQUIRE(repo.readFile("assets/logo.svg") == lfsPointer);
	}
}

TEST_CASE("CLI reproduces and accepts all five configurable header layouts end-to-end", "[app][e2e]") {
	const TempGitRepo repo{"configurable_header_layouts"};

	repo.writeFile("rightstamp.toml", R"toml(
preamble_blank_lines = 0
excludes = ["rightstamp.toml"]

[props]
project = "Example Project"
owner = "Example Ltd."

[comment_styles.xml_tilde]
open = "<!--"
line = "  ~ "
close = "  -->"

[comment_styles.hash_closed]
line = "# "
pad_bottom = true

[comment_styles.hash_framed]
line = "# "
pad_top = true
pad_bottom = true

[[license]]
name = "proprietary"
includes = ["**/*"]
text = """
{% set headerYear = originalComment | regexExtract("Copyright \\(c\\) (\\d{4})", 1) | toInt %}
{% set creationYear = headerYear ?? startYear %}
=== {{ props.project }} ({{ filename }}) ===

NOTICE OF LICENCE AND COPYRIGHT
Copyright (c) {{ creationYear }}{% if endYear > creationYear %}-{{ endYear }}{% endif %} {{ props.owner }}
"""

[[style]]
extensions = ["xml"]
style = "xml_tilde"
accept = ["xml_tilde", "html"]

[[style]]
extensions = ["py", "yml", "conf", "hcl", "dockerfile"]
filenames = ["Dockerfile", "Containerfile"]
style = "hash_closed"
accept = ["hash_closed", "hash"]

[[style]]
extensions = ["sh"]
filenames = ["pre-commit"]
style = "hash_framed"
accept = ["hash_framed", "hash"]
)toml");

	const std::string targetPhp = "<?php\n"
	                              "/*\n"
	                              " * === Example Project (Foo.php) ===\n"
	                              " *\n"
	                              " * NOTICE OF LICENCE AND COPYRIGHT\n"
	                              " * Copyright (c) 2024-2026 Example Ltd.\n"
	                              " */\n"
	                              "\n"
	                              "namespace App;\n";

	const std::string targetXml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	                              "<!--\n"
	                              "  ~ === Example Project (phpunit.xml) ===\n"
	                              "  ~\n"
	                              "  ~ NOTICE OF LICENCE AND COPYRIGHT\n"
	                              "  ~ Copyright (c) 2026 Example Ltd.\n"
	                              "  -->\n"
	                              "\n"
	                              "<phpunit>\n";

	const std::string targetPy = "# === Example Project (main.py) ===\n"
	                             "#\n"
	                             "# NOTICE OF LICENCE AND COPYRIGHT\n"
	                             "# Copyright (c) 2026 Example Ltd.\n"
	                             "#\n"
	                             "\n"
	                             "from __future__ import annotations\n";

	const std::string targetHook = "#!/bin/sh\n"
	                               "#\n"
	                               "# === Example Project (pre-commit) ===\n"
	                               "#\n"
	                               "# NOTICE OF LICENCE AND COPYRIGHT\n"
	                               "# Copyright (c) 2026 Example Ltd.\n"
	                               "#\n"
	                               "\n"
	                               "set -e\n";

	const std::string targetDockerfile = "# syntax=docker/dockerfile:1\n"
	                                     "# === Example Project (Dockerfile) ===\n"
	                                     "#\n"
	                                     "# NOTICE OF LICENCE AND COPYRIGHT\n"
	                                     "# Copyright (c) 2026 Example Ltd.\n"
	                                     "#\n"
	                                     "\n"
	                                     "FROM alpine\n";

	repo.writeFile("src/Foo.php", targetPhp);
	repo.writeFile("phpunit.xml", targetXml);
	repo.writeFile("scripts/main.py", targetPy);
	repo.writeFile(".githooks/pre-commit", targetHook);
	repo.writeFile("Dockerfile", targetDockerfile);
	repo.runGitOk({"add", "."});
	repo.commitAt("initial layouts", "2026-03-01T12:00:00+00:00");

	// 1. All five already-correct layouts report `unchanged` and check exits 0.
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 2> args{"check", "--verbose"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().find("unchanged: src/Foo.php") != std::string::npos);
		REQUIRE(out.str().find("unchanged: phpunit.xml") != std::string::npos);
		REQUIRE(out.str().find("unchanged: scripts/main.py") != std::string::npos);
		REQUIRE(out.str().find("unchanged: .githooks/pre-commit") != std::string::npos);
		REQUIRE(out.str().find("unchanged: Dockerfile") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	// 2. Introduce gap-only and framing-only deviations on every file -> check reports needs update.
	repo.writeFile("src/Foo.php",
	    "<?php\n"
	    "\n"
	    "/*\n"
	    " * === Example Project (Foo.php) ===\n"
	    " *\n"
	    " * NOTICE OF LICENCE AND COPYRIGHT\n"
	    " * Copyright (c) 2024-2026 Example Ltd.\n"
	    " */\n"
	    "\n"
	    "namespace App;\n");
	repo.writeFile("phpunit.xml",
	    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	    "\n"
	    "<!--\n"
	    "  ~ === Example Project (phpunit.xml) ===\n"
	    "  ~\n"
	    "  ~ NOTICE OF LICENCE AND COPYRIGHT\n"
	    "  ~ Copyright (c) 2026 Example Ltd.\n"
	    "  -->\n"
	    "\n"
	    "<phpunit>\n");
	repo.writeFile("scripts/main.py",
	    "# === Example Project (main.py) ===\n"
	    "#\n"
	    "# NOTICE OF LICENCE AND COPYRIGHT\n"
	    "# Copyright (c) 2026 Example Ltd.\n"
	    "\n"
	    "from __future__ import annotations\n");
	repo.writeFile(".githooks/pre-commit",
	    "#!/bin/sh\n"
	    "\n"
	    "# === Example Project (pre-commit) ===\n"
	    "#\n"
	    "# NOTICE OF LICENCE AND COPYRIGHT\n"
	    "# Copyright (c) 2026 Example Ltd.\n"
	    "\n"
	    "set -e\n");
	repo.writeFile("Dockerfile",
	    "# syntax=docker/dockerfile:1\n"
	    "\n"
	    "# === Example Project (Dockerfile) ===\n"
	    "#\n"
	    "# NOTICE OF LICENCE AND COPYRIGHT\n"
	    "# Copyright (c) 2026 Example Ltd.\n"
	    "\n"
	    "FROM alpine\n");

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"check"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::ChangesNeeded);
		REQUIRE(out.str().find("needs update: src/Foo.php") != std::string::npos);
		REQUIRE(out.str().find("needs update: phpunit.xml") != std::string::npos);
		REQUIRE(out.str().find("needs update: scripts/main.py") != std::string::npos);
		REQUIRE(out.str().find("needs update: .githooks/pre-commit") != std::string::npos);
		REQUIRE(out.str().find("needs update: Dockerfile") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	// 3. `fix` normalises all five files back to the exact byte-for-byte targets.
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"fix"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(err.str().empty());
	}
	REQUIRE(repo.readFile("src/Foo.php") == targetPhp);
	REQUIRE(repo.readFile("phpunit.xml") == targetXml);
	REQUIRE(repo.readFile("scripts/main.py") == targetPy);
	REQUIRE(repo.readFile(".githooks/pre-commit") == targetHook);
	REQUIRE(repo.readFile("Dockerfile") == targetDockerfile);

	// 4. Second `fix` changes nothing and `check` exits 0.
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> fixArgs{"fix"};
		REQUIRE(rightstamp::run(fixArgs, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> checkArgs{"check"};
		REQUIRE(rightstamp::run(checkArgs, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}
}

TEST_CASE(
    "CLI handles per-style header_blank_lines alongside preamble_blank_lines and padded line styles", "[app][e2e]") {
	const TempGitRepo repo{"header_blank_lines"};
	repo.writeFile("rightstamp.toml", R"toml(
preamble_blank_lines = 0
excludes = ["rightstamp.toml"]

[props]
owner = "Example Ltd."
project = "Example Project"

[comment_styles.hash_closed]
line = "# "
pad_bottom = true

[[license]]
name = "proprietary"
includes = ["**/*"]
text = """
{% set headerYear = originalComment | regexExtract("Copyright \\(c\\) (\\d{4})", 1) | toInt %}
{% set creationYear = headerYear ?? startYear %}
=== {{ props.project }} ({{ filename }}) ===

Copyright (c) {{ creationYear }}{% if endYear > creationYear %}-{{ endYear }}{% endif %} {{ props.owner }}
"""

[[style]]
extensions = ["php"]
filenames = ["console"]
style = "slashstar"
accept = ["slashstar", "javadoc", "doubleslash"]
header_blank_lines = 2

[[style]]
extensions = ["py"]
style = "hash_closed"
accept = ["hash_closed", "hash"]
)toml");

	const std::string targetPhp = "<?php\n"
	                              "/*\n"
	                              " * === Example Project (Foo.php) ===\n"
	                              " *\n"
	                              " * Copyright (c) 2024-2026 Example Ltd.\n"
	                              " */\n"
	                              "\n"
	                              "\n"
	                              "namespace App;\n";

	const std::string targetConsole = "#!/usr/bin/env php\n"
	                                  "<?php\n"
	                                  "/*\n"
	                                  " * === Example Project (console) ===\n"
	                                  " *\n"
	                                  " * Copyright (c) 2026 Example Ltd.\n"
	                                  " */\n"
	                                  "\n"
	                                  "\n"
	                                  "require 'vendor/autoload.php';\n";

	const std::string targetTs = "/*\n"
	                             " * === Example Project (app.ts) ===\n"
	                             " *\n"
	                             " * Copyright (c) 2026 Example Ltd.\n"
	                             " */\n"
	                             "\n"
	                             "export const ok = true;\n";

	const std::string targetPy = "# === Example Project (main.py) ===\n"
	                             "#\n"
	                             "# Copyright (c) 2026 Example Ltd.\n"
	                             "#\n"
	                             "\n"
	                             "import os\n";

	repo.writeFile("src/Foo.php", targetPhp);
	repo.writeFile("bin/console", targetConsole);
	repo.writeFile("src/app.ts", targetTs);
	repo.writeFile("scripts/main.py", targetPy);
	repo.runGitOk({"add", "."});
	repo.commitAt("initial layouts", "2026-03-01T12:00:00+00:00");

	// 1. All four matching files report `unchanged` and check exits 0.
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 2> args{"check", "--verbose"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().find("unchanged: src/Foo.php") != std::string::npos);
		REQUIRE(out.str().find("unchanged: bin/console") != std::string::npos);
		REQUIRE(out.str().find("unchanged: src/app.ts") != std::string::npos);
		REQUIRE(out.str().find("unchanged: scripts/main.py") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	// 2. Introduce post-header blank-line deviations and a missing header on `console`.
	repo.writeFile("src/Foo.php",
	    "<?php\n"
	    "/*\n"
	    " * === Example Project (Foo.php) ===\n"
	    " *\n"
	    " * Copyright (c) 2024-2026 Example Ltd.\n"
	    " */\n"
	    "\n"
	    "namespace App;\n");
	repo.writeFile("bin/console",
	    "#!/usr/bin/env php\n"
	    "<?php\n"
	    "require 'vendor/autoload.php';\n");
	repo.writeFile("src/app.ts",
	    "/*\n"
	    " * === Example Project (app.ts) ===\n"
	    " *\n"
	    " * Copyright (c) 2026 Example Ltd.\n"
	    " */\n"
	    "\n"
	    "\n"
	    "export const ok = true;\n");
	repo.writeFile("scripts/main.py",
	    "# === Example Project (main.py) ===\n"
	    "#\n"
	    "# Copyright (c) 2026 Example Ltd.\n"
	    "#\n"
	    "\n"
	    "\n"
	    "import os\n");

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"check"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::ChangesNeeded);
		REQUIRE(out.str().find("needs update: src/Foo.php") != std::string::npos);
		REQUIRE(out.str().find("needs update: bin/console") != std::string::npos);
		REQUIRE(out.str().find("needs update: src/app.ts") != std::string::npos);
		REQUIRE(out.str().find("needs update: scripts/main.py") != std::string::npos);
		REQUIRE(err.str().empty());
	}

	// 3. `fix` normalises all four files back to the exact byte-for-byte targets.
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"fix"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(err.str().empty());
	}
	REQUIRE(repo.readFile("src/Foo.php") == targetPhp);
	REQUIRE(repo.readFile("bin/console") == targetConsole);
	REQUIRE(repo.readFile("src/app.ts") == targetTs);
	REQUIRE(repo.readFile("scripts/main.py") == targetPy);

	// 4. `check` exits 0 and a second `fix` changes nothing.
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> checkArgs{"check"};
		REQUIRE(rightstamp::run(checkArgs, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}
	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> fixArgs{"fix"};
		REQUIRE(rightstamp::run(fixArgs, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}
}

TEST_CASE("CLI rejects full-scan files reached through Windows junctions or directory symlinks outside the repository",
    "[app][e2e][security]") {
	const auto writeAt = [](const std::filesystem::path& filePath, std::string_view content) {
		std::filesystem::create_directories(filePath.parent_path());
		std::ofstream out(filePath, std::ios::binary);
		out.write(content.data(), static_cast<std::streamsize>(content.size()));
	};
	const auto readAt = [](const std::filesystem::path& filePath) {
		std::ifstream in(filePath, std::ios::binary);
		std::ostringstream ss;
		ss << in.rdbuf();
		return ss.str();
	};

	constexpr std::string_view simpleConfig = R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml";

#ifdef _WIN32
	SECTION("full scan rejects files listed by git ls-files beneath an outside NTFS junction") {
		const TempGitRepo repo{"junction_escape"};
		const std::filesystem::path outsideDir =
		    std::filesystem::temp_directory_path() / "rightstamp_e2e_junction_escape_outside";
		std::error_code ec;
		std::filesystem::remove_all(outsideDir, ec);
		std::filesystem::create_directories(outsideDir);
		const ScopedRemoveDir outsideGuard{outsideDir};

		const std::string victimBody = "int victim() { return 0; }\n";
		writeAt(outsideDir / "victim.cpp", victimBody);

		repo.writeFile("rightstamp.toml", simpleConfig);
		repo.writeFile("src/ok.cpp", "int ok() { return 1; }\n");
		repo.runGitOk({"add", "."});
		repo.commitAt("init", "2026-01-10T12:00:00+00:00");

		const std::filesystem::path juncPath = repo.path / "junc";
		const ScopedRemovePath removeJunc{juncPath};
		REQUIRE(tryCreateDirectoryJunction(outsideDir, juncPath));

		{
			std::ostringstream out;
			std::ostringstream err;
			const std::array<std::string_view, 1> args{"check"};
			REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
			REQUIRE(err.str().find("junc/victim.cpp") != std::string::npos);
			REQUIRE(err.str().find("path is outside repository root") != std::string::npos);
		}
		{
			std::ostringstream out;
			std::ostringstream err;
			const std::array<std::string_view, 1> args{"fix"};
			REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
			REQUIRE(err.str().find("junc/victim.cpp") != std::string::npos);
			REQUIRE(err.str().find("path is outside repository root") != std::string::npos);
		}

		REQUIRE(readAt(outsideDir / "victim.cpp") == victimBody);
		REQUIRE(repo.readFile("src/ok.cpp").find("Copyright (c) 2026 Example Ltd.") != std::string::npos);
	}
#endif

	SECTION("full scan rejects a tracked directory replaced by an external symlink") {
		const TempGitRepo repo{"dir_symlink_escape"};
		const std::filesystem::path outsideDir =
		    std::filesystem::temp_directory_path() / "rightstamp_e2e_dir_symlink_escape_outside";
		std::error_code ec;
		std::filesystem::remove_all(outsideDir, ec);
		std::filesystem::create_directories(outsideDir);
		const ScopedRemoveDir outsideGuard{outsideDir};

		const std::string externalBody = "int external() { return 0; }\n";
		writeAt(outsideDir / "foo.cpp", externalBody);

		repo.writeFile("rightstamp.toml", simpleConfig);
		repo.writeFile("sub/foo.cpp", "int inside() { return 1; }\n");
		repo.writeFile("src/ok.cpp", "int ok() { return 2; }\n");
		repo.runGitOk({"add", "."});
		repo.commitAt("init", "2026-01-10T12:00:00+00:00");

		std::filesystem::remove_all(repo.path / "sub", ec);
		REQUIRE_FALSE(ec);
		const std::filesystem::path subLink = repo.path / "sub";
		const ScopedRemovePath removeSub{subLink};
		if (!tryCreateDirectorySymlink(outsideDir, subLink)) {
			SKIP("creating symbolic links is not permitted in this Windows environment");
		}

		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 1> args{"fix"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
		REQUIRE(err.str().find("sub/foo.cpp") != std::string::npos);
		REQUIRE(err.str().find("path is outside repository root") != std::string::npos);
		REQUIRE(readAt(outsideDir / "foo.cpp") == externalBody);
		REQUIRE(repo.readFile("src/ok.cpp").find("Copyright (c) 2026 Example Ltd.") != std::string::npos);
	}
}

TEST_CASE("CLI handles files whose names contain git pathspec metacharacters", "[app][e2e][security]") {
	const TempGitRepo repo{"literal_pathspecs"};
	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} Example Ltd."
)toml");

	repo.writeFile("a0.cpp", "int a0() { return 0; }\n");
	repo.runGitOk({"add", "--", "rightstamp.toml", "a0.cpp"});
	repo.commitAt("add a0", "2021-02-01T12:00:00+00:00");

	repo.writeFile("a[0].cpp", "int aBracket() { return 1; }\n");
	repo.runGitOk({"--literal-pathspecs", "add", "--", "a[0].cpp"});
	repo.commitAt("add a bracket", "2024-06-15T12:00:00+00:00");

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 3> args{"fix", "--", "a[0].cpp"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(err.str().empty());
		REQUIRE(repo.readFile("a[0].cpp").find("Copyright (c) 2024-2026 Example Ltd.") != std::string::npos);
	}

#ifndef _WIN32
	repo.writeFile("other.c", "int other(void) { return 0; }\n");
	repo.runGitOk({"add", "--", "other.c"});
	repo.commitAt("add other", "2021-02-01T12:00:00+00:00");

	repo.writeFile(":!x.c", "int magic(void) { return 1; }\n");
	repo.runGitOk({"--literal-pathspecs", "add", "--", ":!x.c"});
	repo.commitAt("add magic", "2023-07-01T12:00:00+00:00");

	repo.writeFile("*.c", "int star(void) { return 2; }\n");
	repo.runGitOk({"--literal-pathspecs", "add", "--", "*.c"});
	repo.commitAt("add star", "2025-08-01T12:00:00+00:00");

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 4> args{"fix", "--", ":!x.c", "*.c"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(err.str().empty());
		REQUIRE(repo.readFile(":!x.c").find("Copyright (c) 2023-2026 Example Ltd.") != std::string::npos);
		REQUIRE(repo.readFile("*.c").find("Copyright (c) 2025-2026 Example Ltd.") != std::string::npos);
	}
#endif
}

TEST_CASE("CLI sanitizes newlines and ESC in printed paths", "[app][e2e][security]") {
	const TempGitRepo repo{"sanitize_output"};
	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml");
	repo.runGitOk({"add", "--", "rightstamp.toml"});
	repo.commitAt("init", "2026-01-10T12:00:00+00:00");

	SECTION("missing explicit paths with newline and ESC are escaped on stderr") {
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 4> args{
		    "check", "--", "missing\nneeds update: fake.cpp", "\x1B[31mmissing.cpp"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().find('\x1B') == std::string::npos);
		REQUIRE(err.str().find("\nneeds update:") == std::string::npos);
		REQUIRE(err.str().find(R"(missing\nneeds update: fake.cpp)") != std::string::npos);
		REQUIRE(err.str().find(R"(\x1b[31mmissing.cpp)") != std::string::npos);
	}

#ifndef _WIN32
	SECTION("actual files with newline and ESC in their names cannot forge stdout lines") {
		const std::string nlName = "a\nneeds update: fake.cpp";
		const std::string escName = "\x1B[31mreal.cpp";
		repo.writeFile(nlName, "int a() { return 0; }\n");
		repo.writeFile(escName, "int b() { return 1; }\n");
		repo.runGitOk({"--literal-pathspecs", "add", "--", nlName, escName});
		repo.commitAt("add special names", "2026-02-01T12:00:00+00:00");

		{
			std::ostringstream out;
			std::ostringstream err;
			const std::array<std::string_view, 1> args{"check"};
			REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::ChangesNeeded);
			REQUIRE(err.str().empty());
			REQUIRE(out.str().find('\x1B') == std::string::npos);
			REQUIRE(out.str().find("\nneeds update: fake.cpp") == std::string::npos);
			REQUIRE(out.str().find(R"(needs update: a\nneeds update: fake.cpp)") != std::string::npos);
			REQUIRE(out.str().find(R"(needs update: \x1b[31mreal.cpp)") != std::string::npos);
		}
		{
			std::ostringstream out;
			std::ostringstream err;
			const std::array<std::string_view, 1> args{"fix"};
			REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
			REQUIRE(err.str().empty());
			REQUIRE(out.str().find('\x1B') == std::string::npos);
			REQUIRE(out.str().find(R"(updated: a\nneeds update: fake.cpp)") != std::string::npos);
			REQUIRE(out.str().find(R"(updated: \x1b[31mreal.cpp)") != std::string::npos);
		}
		{
			std::ostringstream out;
			std::ostringstream err;
			const std::array<std::string_view, 2> args{"check", "--verbose"};
			REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
			REQUIRE(err.str().empty());
			REQUIRE(out.str().find('\x1B') == std::string::npos);
			REQUIRE(out.str().find(R"(unchanged: a\nneeds update: fake.cpp)") != std::string::npos);
			REQUIRE(out.str().find(R"(unchanged: \x1b[31mreal.cpp)") != std::string::npos);
		}
	}
#endif
}

#ifndef _WIN32
TEST_CASE("CLI rejects explicit FIFO targets and --config FIFOs without hanging", "[app][e2e][security]") {
	const TempGitRepo repo{"fifo_targets"};
	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }} Example Ltd."
)toml");
	repo.runGitOk({"add", "--", "rightstamp.toml"});
	repo.commitAt("init", "2026-01-10T12:00:00+00:00");

	const std::filesystem::path cppFifo = repo.path / "pipe.cpp";
	const std::filesystem::path bareFifo = repo.path / "myfifo";
	const std::filesystem::path cfgFifo = repo.path / "cfg.toml";
	REQUIRE(::mkfifo(cppFifo.c_str(), 0600) == 0);
	REQUIRE(::mkfifo(bareFifo.c_str(), 0600) == 0);
	REQUIRE(::mkfifo(cfgFifo.c_str(), 0600) == 0);

	for (const std::string_view cmd : {"check", "fix"}) {
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 4> args{cmd, "--", "pipe.cpp", "myfifo"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
		REQUIRE(err.str().find("pipe.cpp") != std::string::npos);
		REQUIRE(err.str().find("myfifo") != std::string::npos);
		REQUIRE(err.str().find("path is not a regular file") != std::string::npos);
	}

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 3> args{"check", "--config", "cfg.toml"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
		REQUIRE(err.str().find("regular file") != std::string::npos);
	}
}
#endif

#ifdef _WIN32
TEST_CASE("CLI resolves canonical on-disk casing on Windows for excludes, deduplication, and history",
    "[app][e2e][security]") {
	const TempGitRepo repo{"windows_canonical_leaf"};
	repo.writeFile("rightstamp.toml", R"toml(
excludes = ["rightstamp.toml", "generated.c", "src/generated.c", "vendor/**"]

[[license]]
name = "proprietary"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} Example Ltd."
)toml");

	const std::string genBody = "int gen(void) { return 0; }\n";
	repo.writeFile("generated.c", genBody);
	repo.writeFile("src/generated.c", genBody);
	repo.writeFile("vendor/gen.c", genBody);
	repo.writeFile("src/main.c", "int main(void) { return 1; }\n");
	repo.runGitOk({"add", "."});
	repo.commitAt("init 2022", "2022-05-01T12:00:00+00:00");

	for (const std::string_view cmd : {"check", "fix"}) {
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 6> args{
		    cmd, "--", "GENERATED.C", "SRC/GENERATED.C", "VENDOR/GEN.C", "generated.c."};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(out.str().empty());
		REQUIRE(err.str().empty());
	}

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 3> args{"fix", "--", "generated.c::$DATA"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Error);
		REQUIRE(err.str().find("alternate data streams are not allowed") != std::string::npos);
	}

	REQUIRE(repo.readFile("generated.c") == genBody);
	REQUIRE(repo.readFile("src/generated.c") == genBody);
	REQUIRE(repo.readFile("vendor/gen.c") == genBody);

	{
		std::ostringstream out;
		std::ostringstream err;
		const std::array<std::string_view, 4> args{"fix", "--", "SRC/MAIN.C", "src/main.c"};
		REQUIRE(rightstamp::run(args, repo.path, out, err, 2026) == rightstamp::ExitCode::Ok);
		REQUIRE(err.str().empty());
		REQUIRE(out.str() == "updated: src/main.c\n");
		REQUIRE(repo.readFile("src/main.c").find("Copyright (c) 2022-2026 Example Ltd.") != std::string::npos);
	}
}
#endif
