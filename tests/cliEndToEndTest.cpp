#include "app.hpp"
#include "git/processRunner.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
	repo.writeFile("src/Legacy.php", "<?php\n"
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
	repo.writeFile("src/HistoryOnly.cpp", "namespace app {\n"
	                                      "int a() { return 1; }\n"
	                                      "int b() { return 2; }\n"
	                                      "int c() { return 3; }\n"
	                                      "int d() { return 4; }\n"
	                                      "}\n");
	repo.writeFile("src/ThirdParty.cpp", "/*\n"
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
		const std::array<std::string_view, 5> args{"fix", "--", "src/Modern.php", "src/RenamedHistory.cpp",
		                                           "modules/oss/util.cpp"};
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
