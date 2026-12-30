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

#include "engine/pipeline.hpp"

#include "config/configLoader.hpp"
#include "engine/atomicFileWriter.hpp"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDir {
	std::filesystem::path path;

	explicit TempDir(std::string_view suffix) {
		path = std::filesystem::temp_directory_path() / ("rightstamp_engine_" + std::string{suffix});
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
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
};

class MapHistoryProvider final : public rightstamp::git::HistoryProvider {
  public:
	bool shallow = false;
	bool preloadCalled = false;
	std::optional<std::string> user = std::string{"Sam"};
	std::map<std::string, rightstamp::git::FileHistory, std::less<>> entries;

	[[nodiscard]] rightstamp::util::Result<rightstamp::git::FileHistory, std::string> fileHistory(
	    std::string_view repoRelativePath) const override {
		if (const auto it = entries.find(repoRelativePath); it != entries.end()) {
			return rightstamp::util::Result<rightstamp::git::FileHistory, std::string>::ok(it->second);
		}
		return rightstamp::util::Result<rightstamp::git::FileHistory, std::string>::ok(
		    rightstamp::git::FileHistory{std::nullopt, std::nullopt, {}, true});
	}

	[[nodiscard]] rightstamp::util::Result<bool, std::string> isShallowRepository() const override {
		return rightstamp::util::Result<bool, std::string>::ok(shallow);
	}

	[[nodiscard]] std::optional<std::string> currentUserName() const override {
		return user;
	}

	[[nodiscard]] rightstamp::util::Result<bool, std::string> preloadAll() override {
		preloadCalled = true;
		return rightstamp::util::Result<bool, std::string>::ok(true);
	}
};

rightstamp::config::Config loadSimpleConfig() {
	constexpr std::string_view tomlText = R"toml(
excludes = ["vendor/**"]

[props]
owner = "Itergen Systems Ltd."

[[license]]
name = "proprietary"
includes = ["**/*"]
text = "Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }}"
)toml";
	auto loaded = rightstamp::config::loadConfigFromString(tomlText);
	REQUIRE(loaded.hasValue());
	return std::move(loaded).value();
}

} // namespace

TEST_CASE("atomicWriteFile replaces file contents cleanly with no leftover temp files", "[engine]") {
	const TempDir dir{"atomic_write"};
	dir.writeFile("a.txt", "before");

	const auto res = rightstamp::engine::atomicWriteFile(dir.path / "a.txt", "after-updated");
	REQUIRE(res.hasValue());
	REQUIRE(dir.readFile("a.txt") == "after-updated");

	std::size_t fileCount = 0;
	for (const auto& entry : std::filesystem::directory_iterator(dir.path)) {
		(void)entry;
		++fileCount;
	}
	REQUIRE(fileCount == 1);
}

TEST_CASE("runPipeline enforces shallow clone guard and clean empty-separator no-op", "[engine]") {
	const TempDir dir{"shallow_and_noop"};
	const auto cfg = loadSimpleConfig();
	MapHistoryProvider history;
	history.shallow = true;

	rightstamp::engine::PipelineOptions opts;
	opts.repoRoot = dir.path;
	opts.workingDir = dir.path;
	opts.mode = rightstamp::engine::RunMode::Check;
	opts.currentYearOverride = 2026;

	const auto blocked = rightstamp::engine::runPipeline(cfg, history, opts, {});
	REQUIRE_FALSE(blocked.hasValue());
	REQUIRE(blocked.error().find("fetch-depth: 0") != std::string::npos);

	opts.allowShallow = true;
	opts.hasExplicitSeparator = true;
	const auto allowed = rightstamp::engine::runPipeline(cfg, history, opts, {});
	REQUIRE(allowed.hasValue());
	REQUIRE(allowed.value().reports.empty());
}

TEST_CASE("runPipeline applies migration ForceCurrentOnWrite, dry-run, and error continuation", "[engine]") {
	const TempDir dir{"migration_and_errors"};
	const auto cfg = loadSimpleConfig();

	// Clean tracked file (2023-2024) ALREADY having a valid 2023-2024 header -> must stay Unchanged!
	dir.writeFile("src/compliant.cpp",
	    "/*\n"
	    " * Copyright (c) 2023-2024 Itergen Systems Ltd.\n"
	    " */\n"
	    "\n"
	    "int ok() { return 1; }\n");

	// Clean tracked file (2023-2024) MISSING a header (initial migration) -> fix must write 2023-2026!
	dir.writeFile("src/migrate.cpp", "int migrate() { return 2; }\n");

	MapHistoryProvider history;
	history.entries["src/compliant.cpp"] = rightstamp::git::FileHistory{2023, 2024, {"Alice"}, false};
	history.entries["src/migrate.cpp"] = rightstamp::git::FileHistory{2023, 2024, {"Alice"}, false};

	const std::vector<std::string> repoFiles{"src/compliant.cpp", "src/migrate.cpp"};

	SECTION("fix --dry-run detects needed updates without modifying disk") {
		rightstamp::engine::PipelineOptions opts;
		opts.repoRoot = dir.path;
		opts.workingDir = dir.path;
		opts.mode = rightstamp::engine::RunMode::FixDryRun;
		opts.currentYearOverride = 2026;

		const auto res = rightstamp::engine::runPipeline(cfg, history, opts, repoFiles);
		REQUIRE(res.hasValue());
		REQUIRE(history.preloadCalled);
		REQUIRE(res.value().unchanged == 1);
		REQUIRE(res.value().needsUpdate == 1);
		REQUIRE(res.value().updated == 0);
		REQUIRE(dir.readFile("src/migrate.cpp") == "int migrate() { return 2; }\n");
	}

	SECTION("fix writes 2023-2026 on migrated clean file while leaving compliant 2023-2024 untouched") {
		rightstamp::engine::PipelineOptions opts;
		opts.repoRoot = dir.path;
		opts.workingDir = dir.path;
		opts.mode = rightstamp::engine::RunMode::Fix;
		opts.currentYearOverride = 2026;

		const auto res = rightstamp::engine::runPipeline(cfg, history, opts, repoFiles);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().unchanged == 1);
		REQUIRE(res.value().updated == 1);
		REQUIRE(dir.readFile("src/compliant.cpp").find("2023-2024") != std::string::npos);
		REQUIRE(dir.readFile("src/migrate.cpp").find("2023-2026") != std::string::npos);
	}

	SECTION("continues processing remaining files when one explicit path is missing or outside repo") {
		rightstamp::engine::PipelineOptions opts;
		opts.repoRoot = dir.path;
		opts.workingDir = dir.path;
		opts.mode = rightstamp::engine::RunMode::Fix;
		opts.explicitPaths = {"src/doesNotExist.cpp", "src/migrate.cpp"};
		opts.currentYearOverride = 2026;

		const auto res = rightstamp::engine::runPipeline(cfg, history, opts, {});
		REQUIRE(res.hasValue());
		REQUIRE(res.value().errors == 1);
		REQUIRE(res.value().updated == 1);
		REQUIRE(dir.readFile("src/migrate.cpp").find("2023-2026") != std::string::npos);
	}

	SECTION("skips Git LFS pointer files and leaves them untouched on disk in fix mode") {
		constexpr std::string_view lfsPointer =
		    "version https://git-lfs.github.com/spec/v1\n"
		    "oid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\n"
		    "size 4096\n";
		dir.writeFile("assets/icon.xml", lfsPointer);

		rightstamp::engine::PipelineOptions opts;
		opts.repoRoot = dir.path;
		opts.workingDir = dir.path;
		opts.mode = rightstamp::engine::RunMode::Fix;
		opts.currentYearOverride = 2026;

		const std::vector<std::string> files{"assets/icon.xml"};
		const auto res = rightstamp::engine::runPipeline(cfg, history, opts, files);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().skipped == 1);
		REQUIRE(res.value().updated == 0);
		REQUIRE(res.value().needsUpdate == 0);
		REQUIRE(res.value().reports.size() == 1);
		REQUIRE(res.value().reports[0].status == rightstamp::engine::FileStatus::SkippedLfsPointer);
		REQUIRE(rightstamp::engine::skipReasonLabel(res.value().reports[0].status) == "git lfs pointer");
		REQUIRE(dir.readFile("assets/icon.xml") == lfsPointer);
	}
}

TEST_CASE(
    "runPipeline blocks comment breakout and control characters via authors and templates", "[engine][security]") {
	const TempDir dir{"comment_breakout_security"};

	const auto runWithConfig = [&](std::string_view tomlText, std::string_view relPath, std::string_view content,
	                               std::vector<std::string> authors) {
		dir.writeFile(relPath, content);
		auto loaded = rightstamp::config::loadConfigFromString(tomlText);
		REQUIRE(loaded.hasValue());

		MapHistoryProvider history;
		history.entries[std::string{relPath}] = rightstamp::git::FileHistory{2026, 2026, std::move(authors), false};

		rightstamp::engine::PipelineOptions opts;
		opts.repoRoot = dir.path;
		opts.workingDir = dir.path;
		opts.mode = rightstamp::engine::RunMode::Fix;
		opts.currentYearOverride = 2026;

		const std::vector<std::string> files{std::string{relPath}};
		auto res = rightstamp::engine::runPipeline(loaded.value(), history, opts, files);
		REQUIRE(res.hasValue());
		return std::move(res).value();
	};

	SECTION("rejects ?> in PHP line comments for both .php and extensionless <?php scripts") {
		constexpr std::string_view tomlText = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"

[[style]]
extensions = ["php"]
filenames = ["console"]
style = "doubleslash"
)toml";
		constexpr std::string_view phpFile = "<?php\n$secret = 'pw';\n";
		const auto phpRes = runWithConfig(tomlText, "src/index.php", phpFile, {"Eve ?>"});
		REQUIRE(phpRes.errors == 1);
		REQUIRE(phpRes.updated == 0);
		REQUIRE(dir.readFile("src/index.php") == phpFile);

		constexpr std::string_view cliFile = "#!/usr/bin/env php\n<?php\necho 'secret';\n";
		const auto cliRes = runWithConfig(tomlText, "bin/console", cliFile, {"Eve ?>"});
		REQUIRE(cliRes.errors == 1);
		REQUIRE(cliRes.updated == 0);
		REQUIRE(dir.readFile("bin/console") == cliFile);
	}

	SECTION("rejects /* in Rust block comments while allowing it in Rust doubleslash") {
		constexpr std::string_view rsFile = "fn main() {}\n";

		constexpr std::string_view slashstarToml = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"
)toml";
		const auto slashRes = runWithConfig(slashstarToml, "src/main.rs", rsFile, {"Eve /*"});
		REQUIRE(slashRes.errors == 1);
		REQUIRE(slashRes.updated == 0);
		REQUIRE(dir.readFile("src/main.rs") == rsFile);

		constexpr std::string_view javadocToml = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"

[[style]]
extensions = ["rs"]
style = "javadoc"
)toml";
		const auto javadocRes = runWithConfig(javadocToml, "src/lib.rs", rsFile, {"Eve /*"});
		REQUIRE(javadocRes.errors == 1);
		REQUIRE(javadocRes.updated == 0);
		REQUIRE(dir.readFile("src/lib.rs") == rsFile);

		constexpr std::string_view lineToml = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"

[[style]]
extensions = ["rs"]
style = "doubleslash"
)toml";
		const auto lineRes = runWithConfig(lineToml, "src/ok.rs", rsFile, {"Eve /*"});
		REQUIRE(lineRes.errors == 0);
		REQUIRE(lineRes.updated == 1);
	}

	SECTION("HTML restricts --!> and <!-- while allowing --- dividers; XML and <?xml files ban --") {
		constexpr std::string_view authorToml = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"
)toml";
		constexpr std::string_view dividerToml = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026\n---\n{{ authors }}"
)toml";

		constexpr std::string_view htmlFile = "<!DOCTYPE html>\n<html></html>\n";
		const auto bangRes = runWithConfig(authorToml, "web/bang.html", htmlFile, {"Eve --!><script>"});
		REQUIRE(bangRes.errors == 1);
		REQUIRE(bangRes.updated == 0);
		REQUIRE(dir.readFile("web/bang.html") == htmlFile);

		const auto openRes = runWithConfig(authorToml, "web/open.html", htmlFile, {"Eve <!--"});
		REQUIRE(openRes.errors == 1);
		REQUIRE(openRes.updated == 0);
		REQUIRE(dir.readFile("web/open.html") == htmlFile);

		const auto dividerOk = runWithConfig(dividerToml, "web/ok.html", htmlFile, {"Alice"});
		REQUIRE(dividerOk.errors == 0);
		REQUIRE(dividerOk.updated == 1);

		constexpr std::string_view xmlFile = "<root/>\n";
		const auto xmlDividerRes = runWithConfig(dividerToml, "config/bad.xml", xmlFile, {"Alice"});
		REQUIRE(xmlDividerRes.errors == 1);
		REQUIRE(xmlDividerRes.updated == 0);
		REQUIRE(dir.readFile("config/bad.xml") == xmlFile);

		const auto xmlAuthorRes = runWithConfig(authorToml, "config/author.xml", xmlFile, {"Eve --"});
		REQUIRE(xmlAuthorRes.errors == 1);
		REQUIRE(xmlAuthorRes.updated == 0);
		REQUIRE(dir.readFile("config/author.xml") == xmlFile);

		constexpr std::string_view xmlPreambleHtml = "<?xml version=\"1.0\"?>\n<html></html>\n";
		const auto xmlPreambleRes = runWithConfig(dividerToml, "web/xhtml.html", xmlPreambleHtml, {"Alice"});
		REQUIRE(xmlPreambleRes.errors == 1);
		REQUIRE(xmlPreambleRes.updated == 0);
		REQUIRE(dir.readFile("web/xhtml.html") == xmlPreambleHtml);
	}

	SECTION("rejects \\u in Java block and line comments") {
		constexpr std::string_view javaFile = "class Main {}\n";
		constexpr std::string_view blockToml = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"
)toml";
		const auto blockRes = runWithConfig(blockToml, "src/Main.java", javaFile, {R"(Eve \u000a System.exit(0);)"});
		REQUIRE(blockRes.errors == 1);
		REQUIRE(blockRes.updated == 0);
		REQUIRE(dir.readFile("src/Main.java") == javaFile);

		constexpr std::string_view lineToml = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"

[[style]]
extensions = ["java"]
style = "doubleslash"
)toml";
		const auto lineRes = runWithConfig(lineToml, "src/Line.java", javaFile, {R"(Eve \u000a System.exit(0);)"});
		REQUIRE(lineRes.errors == 1);
		REQUIRE(lineRes.updated == 0);
		REQUIRE(dir.readFile("src/Line.java") == javaFile);
	}

	SECTION("rejects ESC and bidi control characters in author names") {
		constexpr std::string_view tomlText = R"toml(
[[license]]
name = "default"
includes = ["**/*"]
text = "Copyright (c) 2026 {{ authors }}"
)toml";
		constexpr std::string_view cppFile = "int x = 0;\n";
		const auto escRes = runWithConfig(tomlText, "src/esc.cpp", cppFile, {"\x1B[31mEve"});
		REQUIRE(escRes.errors == 1);
		REQUIRE(escRes.updated == 0);
		REQUIRE(dir.readFile("src/esc.cpp") == cppFile);

		const auto bidiRes = runWithConfig(tomlText, "src/bidi.cpp", cppFile,
		    {"\xE2\x80\xAE"
		     "Eve"});
		REQUIRE(bidiRes.errors == 1);
		REQUIRE(bidiRes.updated == 0);
		REQUIRE(dir.readFile("src/bidi.cpp") == cppFile);
	}
}
