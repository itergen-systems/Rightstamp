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

#include "engine/atomicFileWriter.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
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
#include <unistd.h>
#endif

namespace {

struct TempDir {
	std::filesystem::path path;

	explicit TempDir(std::string_view suffix) {
		path = std::filesystem::temp_directory_path() / ("rightstamp_atomic_writer_" + std::string{suffix});
		clearReadOnlyRecursive(path);
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
		std::filesystem::create_directories(path);
	}

	~TempDir() {
		clearReadOnlyRecursive(path);
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}

	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;
	TempDir(TempDir&&) = delete;
	TempDir& operator=(TempDir&&) = delete;

	static void clearReadOnlyRecursive(const std::filesystem::path& root) noexcept {
#ifdef _WIN32
		std::error_code ec;
		if (!std::filesystem::exists(root, ec)) {
			return;
		}
		for (const auto& entry : std::filesystem::recursive_directory_iterator(
		         root, std::filesystem::directory_options::skip_permission_denied, ec)) {
			if (ec) {
				break;
			}
			const auto st = entry.symlink_status(ec);
			if (ec) {
				ec.clear();
				continue;
			}
			if (!std::filesystem::is_symlink(st) && std::filesystem::is_regular_file(st)) {
				(void)SetFileAttributesW(entry.path().c_str(), FILE_ATTRIBUTE_NORMAL);
			}
		}
#else
		(void)root;
#endif
	}

	void writeFile(std::string_view relPath, std::string_view content) const {
		const std::filesystem::path full = path / std::filesystem::path{relPath};
		std::filesystem::create_directories(full.parent_path());
		std::ofstream out(full, std::ios::binary | std::ios::trunc);
		out.write(content.data(), static_cast<std::streamsize>(content.size()));
	}

	[[nodiscard]] std::string readFile(std::string_view relPath) const {
		std::ifstream in(path / std::filesystem::path{relPath}, std::ios::binary);
		std::ostringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}
};

std::uint64_t currentPid() noexcept {
#ifdef _WIN32
	return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
	return static_cast<std::uint64_t>(::getpid());
#endif
}

bool tryCreateSymlink(const std::filesystem::path& target, const std::filesystem::path& linkPath) {
	std::error_code ec;
	std::filesystem::create_symlink(target, linkPath, ec);
#ifdef _WIN32
	return !ec;
#else
	REQUIRE_FALSE(ec);
	return true;
#endif
}

std::size_t countDirectoryEntries(const std::filesystem::path& dirPath) {
	std::size_t count = 0U;
	for (const auto& entry : std::filesystem::directory_iterator(dirPath)) {
		(void)entry;
		++count;
	}
	return count;
}

#ifndef _WIN32
mode_t readModeBits(const std::filesystem::path& filePath) {
	struct stat st{};
	REQUIRE(::lstat(filePath.c_str(), &st) == 0);
	return static_cast<mode_t>(st.st_mode & static_cast<mode_t>(0777));
}
#endif

} // namespace

TEST_CASE("generateRandomTempName produces unique hidden .tmp names", "[engine][atomicFileWriter]") {
	constexpr std::string_view prefix = ".rightstamp.";
	constexpr std::string_view suffix = ".tmp";
	const auto first = rightstamp::engine::detail::generateRandomTempName();
	const auto second = rightstamp::engine::detail::generateRandomTempName();
	REQUIRE(first.hasValue());
	REQUIRE(second.hasValue());
	REQUIRE(first.value() != second.value());

	for (const std::string& name : {first.value(), second.value()}) {
		REQUIRE(name.starts_with(prefix));
		REQUIRE(name.ends_with(suffix));
		const std::string_view token =
		    std::string_view{name}.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
		REQUIRE(token.size() == 32U);
		for (const char ch : token) {
			const bool isLowerHex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
			REQUIRE(isLowerHex);
		}
	}
}

TEST_CASE("atomicWriteFile creates new files and writes empty content without leftover temp files",
    "[engine][atomicFileWriter]") {
	const TempDir dir{"new_and_empty"};
	const std::filesystem::path target = dir.path / "created.txt";

	const auto createdRes = rightstamp::engine::atomicWriteFile(target, "hello");
	REQUIRE(createdRes.hasValue());
	REQUIRE(dir.readFile("created.txt") == "hello");
	REQUIRE(countDirectoryEntries(dir.path) == 1U);

	const auto emptyRes = rightstamp::engine::atomicWriteFile(target, "");
	REQUIRE(emptyRes.hasValue());
	REQUIRE(dir.readFile("created.txt").empty());
	REQUIRE(countDirectoryEntries(dir.path) == 1U);
}

TEST_CASE("atomicWriteFile ignores legacy predictable temp-file symlinks", "[engine][atomicFileWriter]") {
	const TempDir dir{"legacy_symlinks"};
	const TempDir outside{"legacy_symlinks_outside"};

	const std::filesystem::path target = dir.path / "target.txt";
	const std::filesystem::path secret = outside.path / "secret.txt";
	const std::filesystem::path missing = outside.path / "missing.txt";

	dir.writeFile("target.txt", "original");
	outside.writeFile("secret.txt", "sensitive-content");
#ifndef _WIN32
	REQUIRE(::chmod(secret.c_str(), 0600) == 0);
#endif

	const std::string pidStr = std::to_string(currentPid());
	const std::filesystem::path live0 = dir.path / ("target.txt.rightstamp.tmp." + pidStr + ".0");
	const std::filesystem::path live1 = dir.path / ("target.txt.rightstamp.tmp." + pidStr + ".1");
	const std::filesystem::path live2 = dir.path / ("target.txt.rightstamp.tmp." + pidStr + ".2");
	const std::filesystem::path dangling3 = dir.path / ("target.txt.rightstamp.tmp." + pidStr + ".3");

	if (!tryCreateSymlink(secret, live0)) {
		SKIP("creating symbolic links is not permitted in this Windows environment");
	}
	REQUIRE(tryCreateSymlink(secret, live1));
	REQUIRE(tryCreateSymlink(secret, live2));
	REQUIRE(tryCreateSymlink(missing, dangling3));

	const auto res = rightstamp::engine::atomicWriteFile(target, "stamped");
	REQUIRE(res.hasValue());

	std::error_code ec;
	const auto targetStatus = std::filesystem::symlink_status(target, ec);
	REQUIRE_FALSE(ec);
	REQUIRE_FALSE(std::filesystem::is_symlink(targetStatus));
	REQUIRE(std::filesystem::is_regular_file(targetStatus));
	REQUIRE(dir.readFile("target.txt") == "stamped");

	REQUIRE(outside.readFile("secret.txt") == "sensitive-content");
#ifndef _WIN32
	REQUIRE(readModeBits(secret) == 0600);
#endif
	REQUIRE_FALSE(std::filesystem::exists(std::filesystem::symlink_status(missing, ec)));

	REQUIRE(std::filesystem::is_symlink(std::filesystem::symlink_status(live0, ec)));
	REQUIRE(std::filesystem::is_symlink(std::filesystem::symlink_status(live1, ec)));
	REQUIRE(std::filesystem::is_symlink(std::filesystem::symlink_status(live2, ec)));
	REQUIRE(std::filesystem::is_symlink(std::filesystem::symlink_status(dangling3, ec)));
}

TEST_CASE("atomicWriteFile refuses colliding live symlink, dangling symlink, and regular file",
    "[engine][atomicFileWriter]") {
	const TempDir dir{"collision_symlinks"};
	const TempDir outside{"collision_symlinks_outside"};

	const std::filesystem::path target = dir.path / "target.txt";
	const std::filesystem::path secret = outside.path / "secret.txt";
	const std::filesystem::path danglingTarget = outside.path / "created-via-dangling.txt";
	const std::filesystem::path collideLive = dir.path / "collide-live";
	const std::filesystem::path collideDangling = dir.path / "collide-dangling";
	const std::filesystem::path collideRegular = dir.path / "collide-regular";
	const std::filesystem::path freshTemp = dir.path / "fresh-temp";

	dir.writeFile("target.txt", "before");
	dir.writeFile("collide-regular", "keep-me");
	outside.writeFile("secret.txt", "untouched-secret");
#ifndef _WIN32
	REQUIRE(::chmod(secret.c_str(), 0600) == 0);
#endif

	if (!tryCreateSymlink(secret, collideLive)) {
		SKIP("creating symbolic links is not permitted in this Windows environment");
	}
	REQUIRE(tryCreateSymlink(danglingTarget, collideDangling));

	const std::vector<std::string> sequence{"collide-live", "collide-dangling", "collide-regular", "fresh-temp"};
	std::size_t nextIndex = 0U;
	const auto generator = [&]() -> rightstamp::util::Result<std::string, std::string> {
		if (nextIndex >= sequence.size()) {
			return rightstamp::util::Result<std::string, std::string>::err("exhausted test temp names");
		}
		return rightstamp::util::Result<std::string, std::string>::ok(sequence[nextIndex++]);
	};

	const auto res = rightstamp::engine::detail::atomicWriteFileWithNameGenerator(target, "after", generator);
	REQUIRE(res.hasValue());
	REQUIRE(nextIndex == sequence.size());

	std::error_code ec;
	const auto targetStatus = std::filesystem::symlink_status(target, ec);
	REQUIRE_FALSE(ec);
	REQUIRE_FALSE(std::filesystem::is_symlink(targetStatus));
	REQUIRE(std::filesystem::is_regular_file(targetStatus));
	REQUIRE(dir.readFile("target.txt") == "after");

	REQUIRE(outside.readFile("secret.txt") == "untouched-secret");
#ifndef _WIN32
	REQUIRE(readModeBits(secret) == 0600);
#endif
	REQUIRE_FALSE(std::filesystem::exists(std::filesystem::symlink_status(danglingTarget, ec)));
	REQUIRE(dir.readFile("collide-regular") == "keep-me");
	REQUIRE(std::filesystem::is_symlink(std::filesystem::symlink_status(collideLive, ec)));
	REQUIRE(std::filesystem::is_symlink(std::filesystem::symlink_status(collideDangling, ec)));
	REQUIRE_FALSE(std::filesystem::exists(std::filesystem::symlink_status(freshTemp, ec)));
}

TEST_CASE("atomicWriteFile retries past colliding regular file and succeeds", "[engine][atomicFileWriter]") {
	const TempDir dir{"collision_regular"};
	const std::filesystem::path target = dir.path / "target.txt";
	dir.writeFile("target.txt", "before");
	dir.writeFile("existing-temp", "preserve-existing");

	const std::vector<std::string> sequence{"existing-temp", "fresh-temp"};
	std::size_t nextIndex = 0U;
	const auto generator = [&]() -> rightstamp::util::Result<std::string, std::string> {
		if (nextIndex >= sequence.size()) {
			return rightstamp::util::Result<std::string, std::string>::err("exhausted test temp names");
		}
		return rightstamp::util::Result<std::string, std::string>::ok(sequence[nextIndex++]);
	};

	const auto res = rightstamp::engine::detail::atomicWriteFileWithNameGenerator(target, "after", generator);
	REQUIRE(res.hasValue());
	REQUIRE(nextIndex == sequence.size());
	REQUIRE(dir.readFile("target.txt") == "after");
	REQUIRE(dir.readFile("existing-temp") == "preserve-existing");
	REQUIRE_FALSE(std::filesystem::exists(dir.path / "fresh-temp"));
}

TEST_CASE("atomicWriteFile fails cleanly when temp-name retries are exhausted", "[engine][atomicFileWriter]") {
	const TempDir dir{"retry_exhausted"};
	const std::filesystem::path target = dir.path / "target.txt";
	dir.writeFile("target.txt", "before");
	dir.writeFile("always-exists", "do-not-delete");

	const auto generator = []() -> rightstamp::util::Result<std::string, std::string> {
		return rightstamp::util::Result<std::string, std::string>::ok("always-exists");
	};

	const auto res = rightstamp::engine::detail::atomicWriteFileWithNameGenerator(target, "after", generator);
	REQUIRE_FALSE(res.hasValue());
	REQUIRE(dir.readFile("target.txt") == "before");
	REQUIRE(dir.readFile("always-exists") == "do-not-delete");
}

#ifndef _WIN32
TEST_CASE(
    "atomicWriteFile preserves regular file modes via fchmod and ignores symlink mode", "[engine][atomicFileWriter]") {
	const TempDir dir{"posix_modes"};
	const TempDir outside{"posix_modes_outside"};

	for (const mode_t mode : {static_cast<mode_t>(0600), static_cast<mode_t>(0755), static_cast<mode_t>(0444)}) {
		const std::string name = "mode_" + std::to_string(static_cast<unsigned int>(mode)) + ".txt";
		const std::filesystem::path file = dir.path / name;
		dir.writeFile(name, "before");
		REQUIRE(::chmod(file.c_str(), mode) == 0);

		const auto res = rightstamp::engine::atomicWriteFile(file, "after");
		REQUIRE(res.hasValue());
		REQUIRE(dir.readFile(name) == "after");
		REQUIRE(readModeBits(file) == mode);
	}

	const std::filesystem::path targetLink = dir.path / "link-target.txt";
	const std::filesystem::path externalFile = outside.path / "external.txt";
	outside.writeFile("external.txt", "keep-external");
	REQUIRE(::chmod(externalFile.c_str(), 0600) == 0);
	REQUIRE(tryCreateSymlink(externalFile, targetLink));

	const auto linkRes = rightstamp::engine::atomicWriteFile(targetLink, "regular-replacement");
	REQUIRE(linkRes.hasValue());
	std::error_code ec;
	const auto st = std::filesystem::symlink_status(targetLink, ec);
	REQUIRE_FALSE(ec);
	REQUIRE_FALSE(std::filesystem::is_symlink(st));
	REQUIRE(std::filesystem::is_regular_file(st));
	REQUIRE(dir.readFile("link-target.txt") == "regular-replacement");
	REQUIRE(readModeBits(targetLink) != 0777);
	REQUIRE(outside.readFile("external.txt") == "keep-external");
	REQUIRE(readModeBits(externalFile) == 0600);
}
#endif

#ifdef _WIN32
TEST_CASE("atomicWriteFile cleans up read-only temp file when replacing read-only target fails",
    "[engine][atomicFileWriter]") {
	const TempDir dir{"win_readonly_cleanup"};
	const std::filesystem::path target = dir.path / "readonly.txt";
	dir.writeFile("readonly.txt", "original");
	REQUIRE(SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_READONLY) != 0);

	const auto res = rightstamp::engine::atomicWriteFile(target, "updated");
	REQUIRE_FALSE(res.hasValue());
	REQUIRE(dir.readFile("readonly.txt") == "original");
	REQUIRE(countDirectoryEntries(dir.path) == 1U);

	REQUIRE(SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL) != 0);
}
#endif
