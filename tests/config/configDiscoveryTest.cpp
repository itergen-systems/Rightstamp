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

#include "config/configDiscovery.hpp"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

struct TempDir {
	std::filesystem::path path;

	explicit TempDir(std::string_view suffix) {
		path = std::filesystem::temp_directory_path() / ("rightstamp_disc_" + std::string{suffix});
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

void touchFile(const std::filesystem::path& filePath, std::string_view content = "") {
	std::filesystem::create_directories(filePath.parent_path());
	std::ofstream out(filePath, std::ios::binary);
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

} // namespace

TEST_CASE("findGitRoot walks upward to .git directory or file", "[config][discovery]") {
	SECTION("finds .git directory from nested subdirectory") {
		const TempDir repo{"git_dir"};
		std::filesystem::create_directories(repo.path / ".git");
		const auto nested = repo.path / "src" / "config";
		std::filesystem::create_directories(nested);

		const auto root = rightstamp::config::findGitRoot(nested);
		REQUIRE(root.has_value());
		REQUIRE(*root == std::filesystem::weakly_canonical(repo.path));
	}

	SECTION("finds .git file (worktree/submodule) from nested subdirectory") {
		const TempDir repo{"git_file"};
		touchFile(repo.path / ".git", "gitdir: ../main/.git/worktrees/wt\n");
		const auto nested = repo.path / "a" / "b";
		std::filesystem::create_directories(nested);

		const auto root = rightstamp::config::findGitRoot(nested);
		REQUIRE(root.has_value());
		REQUIRE(*root == std::filesystem::weakly_canonical(repo.path));
	}
}

TEST_CASE("discoverConfig prefers rightstamp.toml over .rightstamp.toml in repo root", "[config][discovery]") {
	const TempDir repo{"prefer_order"};
	std::filesystem::create_directories(repo.path / ".git");
	const auto subDir = repo.path / "src" / "sub";
	std::filesystem::create_directories(subDir);

	SECTION("returns error when no config exists") {
		const auto result = rightstamp::config::discoverConfig(subDir);
		REQUIRE_FALSE(result.hasValue());
	}

	SECTION("finds .rightstamp.toml when rightstamp.toml is absent") {
		touchFile(repo.path / ".rightstamp.toml");
		const auto result = rightstamp::config::discoverConfig(subDir);
		REQUIRE(result.hasValue());
		REQUIRE(result.value().configPath == std::filesystem::weakly_canonical(repo.path / ".rightstamp.toml"));
		REQUIRE(result.value().rootDir == std::filesystem::weakly_canonical(repo.path));
	}

	SECTION("prefers rightstamp.toml when both exist") {
		touchFile(repo.path / ".rightstamp.toml");
		touchFile(repo.path / "rightstamp.toml");
		const auto result = rightstamp::config::discoverConfig(subDir);
		REQUIRE(result.hasValue());
		REQUIRE(result.value().configPath == std::filesystem::weakly_canonical(repo.path / "rightstamp.toml"));
	}

	SECTION("supports explicit config path and rejects missing path") {
		touchFile(repo.path / "custom" / "my.toml");
		const auto ok = rightstamp::config::discoverConfig(repo.path, std::filesystem::path{"custom/my.toml"});
		REQUIRE(ok.hasValue());
		REQUIRE(ok.value().configPath == std::filesystem::weakly_canonical(repo.path / "custom" / "my.toml"));
		REQUIRE(ok.value().rootDir == std::filesystem::weakly_canonical(repo.path));

		const auto missing = rightstamp::config::discoverConfig(repo.path, std::filesystem::path{"nope.toml"});
		REQUIRE_FALSE(missing.hasValue());
		REQUIRE(missing.error().find("not found") != std::string::npos);

		const auto directory = rightstamp::config::discoverConfig(repo.path, std::filesystem::path{"custom"});
		REQUIRE_FALSE(directory.hasValue());
		REQUIRE(directory.error().find("regular file") != std::string::npos);
	}
}
