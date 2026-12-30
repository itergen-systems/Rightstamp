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
