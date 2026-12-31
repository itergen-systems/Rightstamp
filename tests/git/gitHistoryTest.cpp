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

#include "git/gitCliHistoryProvider.hpp"
#include "git/processRunner.hpp"
#include "git/yearResolver.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct TempGitRepo {
	std::filesystem::path path;

	explicit TempGitRepo(std::string_view suffix) {
		path = std::filesystem::temp_directory_path() / ("rightstamp_git_" + std::string{suffix});
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
		std::filesystem::create_directories(path);
		runGitOk({"init"});
		runGitOk({"config", "user.name", "Test User"});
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
		const std::filesystem::path fullPath = path / std::filesystem::path{relPath};
		std::filesystem::create_directories(fullPath.parent_path());
		std::ofstream out(fullPath, std::ios::binary);
		out.write(content.data(), static_cast<std::streamsize>(content.size()));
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

	void commitAs(std::string_view message, std::string_view authorName, std::string_view authorEmail,
	    std::string_view isoDate) const {
		runGitOk({"commit", "--no-gpg-sign", "-m", std::string{message}},
		    {
		        {"GIT_AUTHOR_NAME", std::string{authorName}},
		        {"GIT_AUTHOR_EMAIL", std::string{authorEmail}},
		        {"GIT_AUTHOR_DATE", std::string{isoDate}},
		        {"GIT_COMMITTER_NAME", std::string{authorName}},
		        {"GIT_COMMITTER_EMAIL", std::string{authorEmail}},
		        {"GIT_COMMITTER_DATE", std::string{isoDate}},
		    });
	}
};

} // namespace

TEST_CASE("GitCliHistoryProvider handles brand-new unborn repository gracefully", "[git][integration]") {
	const TempGitRepo repo{"unborn"};
	repo.writeFile("src/main.cpp", "int main() {}\n");
	repo.runGitOk({"add", "src/main.cpp"});

	auto providerRes = rightstamp::git::GitCliHistoryProvider::create(repo.path, true);
	REQUIRE(providerRes.hasValue());
	auto& provider = *providerRes.value();

	REQUIRE_FALSE(provider.hasHeadCommit());
	const auto shallow = provider.isShallowRepository();
	REQUIRE(shallow.hasValue());
	REQUIRE_FALSE(shallow.value());

	const auto hist = provider.fileHistory("src/main.cpp");
	REQUIRE(hist.hasValue());
	REQUIRE_FALSE(hist.value().firstCommitYear.has_value());
	REQUIRE(hist.value().hasLocalChanges);

	const auto years = rightstamp::git::resolveYears(hist.value(), 2026);
	REQUIRE(years.startYear == 2026);
	REQUIRE(years.endYear == 2026);

	const auto authors = rightstamp::git::resolveAuthors(hist.value(), provider.currentUserName());
	REQUIRE(authors == std::vector<std::string>{"Test User"});

	REQUIRE(provider.preloadAll().hasValue());
}

TEST_CASE(
    "GitCliHistoryProvider tracks rename chains, staged renames, dirty files, and bulk preload", "[git][integration]") {
	const TempGitRepo repo{"renames_and_preload"};

	// 2022: initial multi-line file created by Alice (enough unchanged lines for git rename detection)
	const std::string baseBody = "namespace sample {\n"
	                             "int alpha() { return 10; }\n"
	                             "int beta() { return 20; }\n"
	                             "int gamma() { return 30; }\n"
	                             "int delta() { return 40; }\n"
	                             "int epsilon() { return 50; }\n";
	repo.writeFile("src/old name.cpp", baseBody + "int v() { return 1; }\n}\n");
	repo.runGitOk({"add", "src/old name.cpp"});
	repo.commitAs("initial", "Alice", "alice@example.com", "2022-05-10T12:00:00+00:00");

	// 2024: renamed by Bob to mid.cpp
	repo.runGitOk({"mv", "src/old name.cpp", "src/mid.cpp"});
	repo.commitAs("rename 1", "Bob", "bob@example.com", "2024-03-15T12:00:00+00:00");

	// 2025: modified by Charlie (preserving >85% similarity) and renamed again to final.cpp
	repo.writeFile("src/mid.cpp", baseBody + "int v() { return 2; }\n}\n");
	repo.runGitOk({"mv", "src/mid.cpp", "src/final.cpp"});
	repo.runGitOk({"add", "src/final.cpp"});
	repo.commitAs("rename 2", "Charlie", "charlie@example.com", "2025-11-20T12:00:00+00:00");

	// Clean separate file from 2023
	repo.writeFile("src/clean.cpp", "int c() { return 0; }\n");
	repo.runGitOk({"add", "src/clean.cpp"});
	repo.commitAs("clean file", "Dana", "dana@example.com", "2023-01-10T12:00:00+00:00");

	// Add an untracked file and a staged rename (not yet committed!)
	repo.writeFile("src/untracked.cpp", "int u() { return 0; }\n");
	repo.runGitOk({"mv", "src/final.cpp", "src/stagedMoved.cpp"});

	SECTION("per-file mode with followRenames=true traces both committed and staged renames") {
		auto providerRes = rightstamp::git::GitCliHistoryProvider::create(repo.path, true);
		REQUIRE(providerRes.hasValue());
		const auto& provider = *providerRes.value();

		const auto moved = provider.fileHistory("src/stagedMoved.cpp");
		REQUIRE(moved.hasValue());
		REQUIRE(moved.value().firstCommitYear == 2022);
		REQUIRE(moved.value().lastCommitYear == 2025);
		REQUIRE(moved.value().hasLocalChanges);
		REQUIRE(moved.value().authors == std::vector<std::string>{"Alice", "Bob", "Charlie"});
		const auto movedRange = rightstamp::git::resolveYears(moved.value(), 2026);
		REQUIRE(movedRange.startYear == 2022);
		REQUIRE(movedRange.endYear == 2026);

		const auto clean = provider.fileHistory("src/clean.cpp");
		REQUIRE(clean.hasValue());
		REQUIRE(clean.value().firstCommitYear == 2023);
		REQUIRE(clean.value().lastCommitYear == 2023);
		REQUIRE_FALSE(clean.value().hasLocalChanges);
		const auto cleanRange = rightstamp::git::resolveYears(clean.value(), 2026);
		REQUIRE(cleanRange.startYear == 2023);
		REQUIRE(cleanRange.endYear == 2023);

		const auto untracked = provider.fileHistory("src/untracked.cpp");
		REQUIRE(untracked.hasValue());
		REQUIRE_FALSE(untracked.value().firstCommitYear.has_value());
		REQUIRE(untracked.value().hasLocalChanges);
		const auto untrackedRange = rightstamp::git::resolveYears(untracked.value(), 2026);
		REQUIRE(untrackedRange.startYear == 2026);
		REQUIRE(untrackedRange.endYear == 2026);
	}

	SECTION("single-pass bulk preloadAll matches per-file rename history") {
		auto providerRes = rightstamp::git::GitCliHistoryProvider::create(repo.path, true);
		REQUIRE(providerRes.hasValue());
		auto& provider = *providerRes.value();

		const auto preloaded = provider.preloadAll();
		REQUIRE(preloaded.hasValue());

		const auto moved = provider.fileHistory("src/stagedMoved.cpp");
		REQUIRE(moved.hasValue());
		REQUIRE(moved.value().firstCommitYear == 2022);
		REQUIRE(moved.value().lastCommitYear == 2025);
		REQUIRE(moved.value().hasLocalChanges);
		REQUIRE(moved.value().authors == std::vector<std::string>{"Alice", "Bob", "Charlie"});

		const auto clean = provider.fileHistory("src/clean.cpp");
		REQUIRE(clean.hasValue());
		REQUIRE(clean.value().firstCommitYear == 2023);
		REQUIRE(clean.value().lastCommitYear == 2023);
		REQUIRE_FALSE(clean.value().hasLocalChanges);
		REQUIRE(clean.value().authors == std::vector<std::string>{"Dana"});

		const auto untracked = provider.fileHistory("src/untracked.cpp");
		REQUIRE(untracked.hasValue());
		REQUIRE_FALSE(untracked.value().firstCommitYear.has_value());
		REQUIRE(untracked.value().hasLocalChanges);
	}

	SECTION("followRenames=false stops at rename boundary") {
		// Commit the staged rename so HEAD has src/stagedMoved.cpp as a rename commit
		repo.commitAs("commit move", "Eve", "eve@example.com", "2026-01-05T12:00:00+00:00");

		auto providerRes = rightstamp::git::GitCliHistoryProvider::create(repo.path, false);
		REQUIRE(providerRes.hasValue());
		auto& provider = *providerRes.value();

		const auto single = provider.fileHistory("src/stagedMoved.cpp");
		REQUIRE(single.hasValue());
		REQUIRE(single.value().firstCommitYear == 2026);
		REQUIRE(single.value().lastCommitYear == 2026);

		REQUIRE(provider.preloadAll().hasValue());
		const auto bulk = provider.fileHistory("src/stagedMoved.cpp");
		REQUIRE(bulk.hasValue());
		REQUIRE(bulk.value().firstCommitYear == 2026);
		REQUIRE(bulk.value().lastCommitYear == 2026);
	}
}

TEST_CASE(
    "GitCliHistoryProvider detects shallow clones and respects .gitignore when listing files", "[git][integration]") {
	const TempGitRepo repo{"shallow_and_ignore"};
	repo.writeFile(".gitignore", "ignored.cpp\n");
	repo.writeFile("a.cpp", "int a() { return 1; }\n");
	repo.runGitOk({"add", ".gitignore", "a.cpp"});
	repo.commitAs("c1", "Alice", "alice@example.com", "2022-01-01T12:00:00+00:00");

	repo.writeFile("a.cpp", "int a() { return 2; }\n");
	repo.runGitOk({"add", "a.cpp"});
	repo.commitAs("c2", "Bob", "bob@example.com", "2025-01-01T12:00:00+00:00");

	repo.writeFile("ignored.cpp", "int ignored() {}\n");

	auto normalProvider = rightstamp::git::GitCliHistoryProvider::create(repo.path, true);
	REQUIRE(normalProvider.hasValue());

	const auto notShallow = normalProvider.value()->isShallowRepository();
	REQUIRE(notShallow.hasValue());
	REQUIRE_FALSE(notShallow.value());

	const auto respected = normalProvider.value()->listRepositoryFiles(true);
	REQUIRE(respected.hasValue());
	REQUIRE(std::find(respected.value().begin(), respected.value().end(), "a.cpp") != respected.value().end());
	REQUIRE(std::find(respected.value().begin(), respected.value().end(), "ignored.cpp") == respected.value().end());

	const auto unignored = normalProvider.value()->listRepositoryFiles(false);
	REQUIRE(unignored.hasValue());
	REQUIRE(std::find(unignored.value().begin(), unignored.value().end(), "ignored.cpp") != unignored.value().end());

	// Mark HEAD as a shallow boundary commit (the exact mechanism `git clone --depth 1` uses)
	const auto headOidRes =
	    rightstamp::git::runProcess(rightstamp::git::ProcessRequest{{"git", "rev-parse", "HEAD"}, repo.path, {}});
	REQUIRE(headOidRes.hasValue());
	REQUIRE(headOidRes.value().exitCode == 0);
	repo.writeFile(".git/shallow", headOidRes.value().stdoutData);

	const auto isShallow = normalProvider.value()->isShallowRepository();
	REQUIRE(isShallow.hasValue());
	REQUIRE(isShallow.value());
}

#ifdef _WIN32
TEST_CASE("runProcess does not run an executable found only in the current directory", "[git][security]") {
	// Windows' own process search looks in the current directory before PATH. Rightstamp runs
	// inside repositories it does not trust, so a bare command must come from PATH alone.
	const std::filesystem::path dir = std::filesystem::temp_directory_path() / "rightstamp_git_cwd_search";
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir);

	// Any harmless system program will do as the stand-in, under a name that is not on PATH.
	const std::filesystem::path systemProgram = "C:/Windows/System32/whoami.exe";
	REQUIRE(std::filesystem::exists(systemProgram));
	std::filesystem::copy_file(systemProgram, dir / "rightstampCwdProbe.exe");

	const std::filesystem::path previousDir = std::filesystem::current_path();
	std::filesystem::current_path(dir);
	const auto bare = rightstamp::git::runProcess(rightstamp::git::ProcessRequest{{"rightstampCwdProbe"}, {}, {}});
	const auto explicitPath = rightstamp::git::runProcess(
	    rightstamp::git::ProcessRequest{{(dir / "rightstampCwdProbe.exe").string()}, {}, {}});
	std::filesystem::current_path(previousDir);
	std::filesystem::remove_all(dir, ec);

	REQUIRE_FALSE(bare.hasValue());
	REQUIRE(bare.error().find("not found") != std::string::npos);

	// Naming the file by path is still allowed: nothing is searched for in that case.
	REQUIRE(explicitPath.hasValue());
	REQUIRE(explicitPath.value().exitCode == 0);
}
#endif

TEST_CASE("GitCliHistoryProvider treats pathspec globs and magic prefixes literally", "[git][integration][security]") {
	const TempGitRepo repo{"literal_pathspecs"};

	repo.writeFile("a0.cpp", "int a0() { return 0; }\n");
	repo.runGitOk({"add", "--", "a0.cpp"});
	repo.commitAs("add a0", "Alice", "alice@example.com", "2021-02-01T12:00:00+00:00");

	repo.writeFile("a[0].cpp", "int aBracket() { return 1; }\n");
	repo.runGitOk({"--literal-pathspecs", "add", "--", "a[0].cpp"});
	repo.commitAs("add a bracket", "Bob", "bob@example.com", "2024-06-15T12:00:00+00:00");

	repo.writeFile("b0.cpp", "int b0() { return 0; }\n");
	repo.runGitOk({"add", "--", "b0.cpp"});
	repo.commitAs("add b0", "Carol", "carol@example.com", "2020-03-10T12:00:00+00:00");

	repo.writeFile("b[0].cpp", "int bBracket() { return 2; }\n");

	for (const bool followRenames : {true, false}) {
		DYNAMIC_SECTION("cross-platform followRenames=" << followRenames) {
			auto providerRes = rightstamp::git::GitCliHistoryProvider::create(repo.path, followRenames);
			REQUIRE(providerRes.hasValue());
			const auto& provider = *providerRes.value();

			const auto aBracket = provider.fileHistory("a[0].cpp");
			REQUIRE(aBracket.hasValue());
			REQUIRE(aBracket.value().firstCommitYear == 2024);
			REQUIRE(aBracket.value().lastCommitYear == 2024);
			REQUIRE(aBracket.value().authors == std::vector<std::string>{"Bob"});
			REQUIRE_FALSE(aBracket.value().hasLocalChanges);

			const auto bBracket = provider.fileHistory("b[0].cpp");
			REQUIRE(bBracket.hasValue());
			REQUIRE_FALSE(bBracket.value().firstCommitYear.has_value());
			REQUIRE_FALSE(bBracket.value().lastCommitYear.has_value());
			REQUIRE(bBracket.value().authors.empty());
			REQUIRE(bBracket.value().hasLocalChanges);

			const auto excludeMagic = provider.fileHistory(":!x.c");
			REQUIRE(excludeMagic.hasValue());
			REQUIRE_FALSE(excludeMagic.value().firstCommitYear.has_value());
			REQUIRE_FALSE(excludeMagic.value().lastCommitYear.has_value());
			REQUIRE(excludeMagic.value().authors.empty());

			const auto starGlob = provider.fileHistory("*.cpp");
			REQUIRE(starGlob.hasValue());
			REQUIRE_FALSE(starGlob.value().firstCommitYear.has_value());
			REQUIRE_FALSE(starGlob.value().lastCommitYear.has_value());
			REQUIRE(starGlob.value().authors.empty());
		}
	}

#ifndef _WIN32
	repo.writeFile("other.c", "int other(void) { return 0; }\n");
	repo.runGitOk({"add", "--", "other.c"});
	repo.commitAs("add other", "Frank", "frank@example.com", "2019-04-01T12:00:00+00:00");

	repo.writeFile(":!x.c", "int magic(void) { return 1; }\n");
	repo.runGitOk({"--literal-pathspecs", "add", "--", ":!x.c"});
	repo.commitAs("add magic", "Dana", "dana@example.com", "2023-07-01T12:00:00+00:00");

	repo.writeFile("*.c", "int star(void) { return 2; }\n");
	repo.runGitOk({"--literal-pathspecs", "add", "--", "*.c"});
	repo.commitAs("add star", "Eve", "eve@example.com", "2025-08-01T12:00:00+00:00");

	for (const bool followRenames : {true, false}) {
		DYNAMIC_SECTION("posix followRenames=" << followRenames) {
			auto providerRes = rightstamp::git::GitCliHistoryProvider::create(repo.path, followRenames);
			REQUIRE(providerRes.hasValue());
			const auto& provider = *providerRes.value();

			const auto magic = provider.fileHistory(":!x.c");
			REQUIRE(magic.hasValue());
			REQUIRE(magic.value().firstCommitYear == 2023);
			REQUIRE(magic.value().lastCommitYear == 2023);
			REQUIRE(magic.value().authors == std::vector<std::string>{"Dana"});

			const auto star = provider.fileHistory("*.c");
			REQUIRE(star.hasValue());
			REQUIRE(star.value().firstCommitYear == 2025);
			REQUIRE(star.value().lastCommitYear == 2025);
			REQUIRE(star.value().authors == std::vector<std::string>{"Eve"});
		}
	}
#endif
}

TEST_CASE("GitCliHistoryProvider agrees between bulk and single-file parsing for 0x1E/0x1F/0x1D delimiters",
    "[git][integration][security]") {
	const TempGitRepo repo{"nul_delimited_log"};
	const std::string craftedAuthor = "Real\x1E"
	                                  "1999-01-01T00:00:00+00:00\x1F"
	                                  "Forged\x1D"
	                                  "Author";

	repo.writeFile("a.cpp", "int a() { return 1; }\n");
	repo.runGitOk({"add", "--", "a.cpp"});
	repo.commitAs("crafted author", craftedAuthor, "real@example.com", "2025-04-10T12:00:00+00:00");

	// Empty commit must not break framing for adjacent commits.
	repo.runGitOk({"commit", "--allow-empty", "--no-gpg-sign", "-m", "empty"},
	    {
	        {"GIT_AUTHOR_NAME", "Empty Committer"},
	        {"GIT_AUTHOR_EMAIL", "empty@example.com"},
	        {"GIT_AUTHOR_DATE", "2025-05-01T12:00:00+00:00"},
	        {"GIT_COMMITTER_NAME", "Empty Committer"},
	        {"GIT_COMMITTER_EMAIL", "empty@example.com"},
	        {"GIT_COMMITTER_DATE", "2025-05-01T12:00:00+00:00"},
	    });

#ifndef _WIN32
	const std::string rsFilename = "odd\x1E"
	                               "name.cpp";
	repo.writeFile(rsFilename, "int odd() { return 2; }\n");
	repo.runGitOk({"--literal-pathspecs", "add", "--", rsFilename});
	repo.commitAs("rs filename", "Bob", "bob@example.com", "2024-03-01T12:00:00+00:00");
#endif

	for (const bool followRenames : {true, false}) {
		DYNAMIC_SECTION("followRenames=" << followRenames) {
			auto providerRes = rightstamp::git::GitCliHistoryProvider::create(repo.path, followRenames);
			REQUIRE(providerRes.hasValue());
			auto& provider = *providerRes.value();

			const auto single = provider.fileHistory("a.cpp");
			REQUIRE(single.hasValue());
			REQUIRE(single.value().firstCommitYear == 2025);
			REQUIRE(single.value().lastCommitYear == 2025);
			REQUIRE(single.value().authors == std::vector<std::string>{craftedAuthor});

#ifndef _WIN32
			const auto singleOdd = provider.fileHistory(rsFilename);
			REQUIRE(singleOdd.hasValue());
			REQUIRE(singleOdd.value().firstCommitYear == 2024);
			REQUIRE(singleOdd.value().lastCommitYear == 2024);
			REQUIRE(singleOdd.value().authors == std::vector<std::string>{"Bob"});
#endif

			REQUIRE(provider.preloadAll().hasValue());
			const auto bulk = provider.fileHistory("a.cpp");
			REQUIRE(bulk.hasValue());
			REQUIRE(bulk.value().firstCommitYear == 2025);
			REQUIRE(bulk.value().lastCommitYear == 2025);
			REQUIRE(bulk.value().authors == std::vector<std::string>{craftedAuthor});

#ifndef _WIN32
			const auto bulkOdd = provider.fileHistory(rsFilename);
			REQUIRE(bulkOdd.hasValue());
			REQUIRE(bulkOdd.value().firstCommitYear == 2024);
			REQUIRE(bulkOdd.value().lastCommitYear == 2024);
			REQUIRE(bulkOdd.value().authors == std::vector<std::string>{"Bob"});
#endif
		}
	}
}
