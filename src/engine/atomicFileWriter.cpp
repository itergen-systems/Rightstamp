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

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#endif

namespace rightstamp::engine {

namespace {

std::uint64_t nextTempId() noexcept {
	static std::atomic<std::uint64_t> counter{0};
	return counter.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t currentProcessId() noexcept {
#ifdef _WIN32
	return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
	return static_cast<std::uint64_t>(::getpid());
#endif
}

} // namespace

util::Result<bool, std::string> atomicWriteFile(const std::filesystem::path& targetPath, std::string_view content) {
	std::error_code ec;
	std::optional<std::filesystem::perms> originalPerms;
	if (const auto st = std::filesystem::symlink_status(targetPath, ec); !ec && std::filesystem::exists(st)) {
		originalPerms = st.permissions();
	}

	const std::filesystem::path parentDir = targetPath.parent_path();
	const std::string tempName = targetPath.filename().string() + ".rightstamp.tmp." +
	    std::to_string(currentProcessId()) + "." + std::to_string(nextTempId());
	const std::filesystem::path tempPath = parentDir.empty() ? std::filesystem::path{tempName} : (parentDir / tempName);

	const auto cleanupTemp = [&]() {
		std::error_code removeEc;
		std::filesystem::remove(tempPath, removeEc);
	};

	{
		std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) {
			return util::Result<bool, std::string>::err("failed to create temporary file '" + tempPath.string() + "'");
		}
		if (!content.empty()) {
			out.write(content.data(), static_cast<std::streamsize>(content.size()));
		}
		out.flush();
		if (!out.good()) {
			out.close();
			cleanupTemp();
			return util::Result<bool, std::string>::err("failed to write temporary file '" + tempPath.string() + "'");
		}
	}

	if (originalPerms.has_value()) {
		std::error_code permEc;
		std::filesystem::permissions(tempPath, *originalPerms, permEc);
	}

#ifdef _WIN32
	const std::wstring tempWide = tempPath.wstring();
	const std::wstring targetWide = targetPath.wstring();
	if (MoveFileExW(tempWide.c_str(), targetWide.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
		const DWORD err = GetLastError();
		cleanupTemp();
		return util::Result<bool, std::string>::err(
		    "failed to replace '" + targetPath.string() + "' (Win32 error " + std::to_string(err) + ")");
	}
#else
	if (std::rename(tempPath.c_str(), targetPath.c_str()) != 0) {
		const int err = errno;
		cleanupTemp();
		return util::Result<bool, std::string>::err(
		    "failed to replace '" + targetPath.string() + "': " + std::strerror(err));
	}
#endif

	return util::Result<bool, std::string>::ok(true);
}

} // namespace rightstamp::engine
