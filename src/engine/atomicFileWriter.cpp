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

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <bcrypt.h>
// clang-format on
#else
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/random.h>
#endif
#endif

namespace rightstamp::engine {

namespace {

constexpr std::size_t randomTokenBytes = 16U;
constexpr int maxTempCreateAttempts = 64;

#ifdef _WIN32

constexpr std::size_t maxWindowsWriteChunk = 64U * 1024U * 1024U;

class HandleGuard {
  public:
	explicit HandleGuard(HANDLE rawHandle = INVALID_HANDLE_VALUE) noexcept : handle(rawHandle) {}

	~HandleGuard() {
		if (isValid()) {
			(void)CloseHandle(handle);
		}
	}

	HandleGuard(const HandleGuard&) = delete;
	HandleGuard& operator=(const HandleGuard&) = delete;

	HandleGuard(HandleGuard&& other) noexcept : handle(std::exchange(other.handle, INVALID_HANDLE_VALUE)) {}

	HandleGuard& operator=(HandleGuard&& other) noexcept {
		if (this != &other) {
			if (isValid()) {
				(void)CloseHandle(handle);
			}
			handle = std::exchange(other.handle, INVALID_HANDLE_VALUE);
		}
		return *this;
	}

	[[nodiscard]] bool isValid() const noexcept {
		return handle != INVALID_HANDLE_VALUE && handle != nullptr;
	}

	[[nodiscard]] HANDLE get() const noexcept {
		return handle;
	}

	[[nodiscard]] DWORD closeAndCheck() noexcept {
		if (!isValid()) {
			return ERROR_SUCCESS;
		}
		const HANDLE toClose = std::exchange(handle, INVALID_HANDLE_VALUE);
		if (CloseHandle(toClose) == 0) {
			return GetLastError();
		}
		return ERROR_SUCCESS;
	}

  private:
	HANDLE handle = INVALID_HANDLE_VALUE;
};

void clearReadOnlyOnHandleNoFollow(const std::wstring& pathWide) noexcept {
	HandleGuard guard{CreateFileW(pathWide.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING,
	    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
	if (!guard.isValid()) {
		return;
	}
	FILE_BASIC_INFO basicInfo{};
	basicInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL;
	(void)SetFileInformationByHandle(guard.get(), FileBasicInfo, &basicInfo, sizeof(basicInfo));
}

class WindowsTempFileCleanupGuard {
  public:
	explicit WindowsTempFileCleanupGuard(std::wstring pathWide) : tempWide(std::move(pathWide)) {}

	~WindowsTempFileCleanupGuard() {
		if (!armed || tempWide.empty()) {
			return;
		}
		if (markedReadOnly) {
			clearReadOnlyOnHandleNoFollow(tempWide);
		}
		(void)DeleteFileW(tempWide.c_str());
	}

	WindowsTempFileCleanupGuard(const WindowsTempFileCleanupGuard&) = delete;
	WindowsTempFileCleanupGuard& operator=(const WindowsTempFileCleanupGuard&) = delete;
	WindowsTempFileCleanupGuard(WindowsTempFileCleanupGuard&&) = delete;
	WindowsTempFileCleanupGuard& operator=(WindowsTempFileCleanupGuard&&) = delete;

	void setMarkedReadOnly() noexcept {
		markedReadOnly = true;
	}

	void disarm() noexcept {
		armed = false;
	}

  private:
	std::wstring tempWide;
	bool markedReadOnly = false;
	bool armed = true;
};

util::Result<bool, std::string> fillRandomBytes(std::array<std::uint8_t, randomTokenBytes>& bytes) {
	const NTSTATUS status =
	    BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	if (status < 0) {
		return util::Result<bool, std::string>::err(
		    "failed to generate cryptographic random bytes for temporary file (NTSTATUS " +
		    std::to_string(static_cast<long>(status)) + ")");
	}
	return util::Result<bool, std::string>::ok(true);
}

bool targetIsReadOnlyRegularFile(const std::wstring& targetWide) noexcept {
	const DWORD attrs = GetFileAttributesW(targetWide.c_str());
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		return false;
	}
	if ((attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0U) {
		return false;
	}
	return (attrs & FILE_ATTRIBUTE_READONLY) != 0U;
}

struct CreatedTempFile {
	std::filesystem::path path;
	std::wstring widePath;
	HandleGuard handle;
};

util::Result<CreatedTempFile, std::string> createExclusiveTempFile(
    const std::filesystem::path& parentDir, const detail::TempNameGenerator& generateTempName) {
	for (int attempt = 0; attempt < maxTempCreateAttempts; ++attempt) {
		auto nameRes = generateTempName();
		if (!nameRes) {
			return util::Result<CreatedTempFile, std::string>::err(nameRes.error());
		}
		if (nameRes.value().empty()) {
			return util::Result<CreatedTempFile, std::string>::err("temporary file name generator returned empty name");
		}

		const std::filesystem::path candidate =
		    parentDir.empty() ? std::filesystem::path{nameRes.value()} : (parentDir / nameRes.value());
		std::wstring candidateWide = candidate.wstring();
		// FILE_FLAG_OPEN_REPARSE_POINT ensures CREATE_NEW refuses dangling symlinks/reparse points too.
		const HANDLE rawHandle = CreateFileW(candidateWide.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
		    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (rawHandle != INVALID_HANDLE_VALUE) {
			return util::Result<CreatedTempFile, std::string>::ok(CreatedTempFile{
			    .path = candidate, .widePath = std::move(candidateWide), .handle = HandleGuard{rawHandle}});
		}

		const DWORD err = GetLastError();
		if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) {
			continue;
		}
		return util::Result<CreatedTempFile, std::string>::err(
		    "failed to create temporary file '" + candidate.string() + "' (Win32 error " + std::to_string(err) + ")");
	}

	return util::Result<CreatedTempFile, std::string>::err(
	    "failed to create unique temporary file after " + std::to_string(maxTempCreateAttempts) + " attempts");
}

util::Result<bool, std::string> writeAllWindows(
    HANDLE handle, std::string_view content, const std::filesystem::path& tempPath) {
	std::size_t written = 0U;
	while (written < content.size()) {
		const std::string_view remaining = content.substr(written);
		const std::size_t chunkSize = remaining.size() > maxWindowsWriteChunk ? maxWindowsWriteChunk : remaining.size();
		DWORD bytesWritten = 0;
		if (WriteFile(handle, remaining.data(), static_cast<DWORD>(chunkSize), &bytesWritten, nullptr) == 0) {
			const DWORD err = GetLastError();
			return util::Result<bool, std::string>::err(
			    "failed to write temporary file '" + tempPath.string() + "' (Win32 error " + std::to_string(err) + ")");
		}
		if (bytesWritten == 0) {
			return util::Result<bool, std::string>::err(
			    "failed to write temporary file '" + tempPath.string() + "' (short write of 0 bytes)");
		}
		written += static_cast<std::size_t>(bytesWritten);
	}
	return util::Result<bool, std::string>::ok(true);
}

#else

class FdGuard {
  public:
	explicit FdGuard(int rawFd = -1) noexcept : fd(rawFd) {}

	~FdGuard() {
		if (fd >= 0) {
			(void)::close(fd);
		}
	}

	FdGuard(const FdGuard&) = delete;
	FdGuard& operator=(const FdGuard&) = delete;

	FdGuard(FdGuard&& other) noexcept : fd(std::exchange(other.fd, -1)) {}

	FdGuard& operator=(FdGuard&& other) noexcept {
		if (this != &other) {
			if (fd >= 0) {
				(void)::close(fd);
			}
			fd = std::exchange(other.fd, -1);
		}
		return *this;
	}

	[[nodiscard]] int get() const noexcept {
		return fd;
	}

	[[nodiscard]] int closeAndCheck() noexcept {
		if (fd < 0) {
			return 0;
		}
		const int toClose = std::exchange(fd, -1);
		if (::close(toClose) != 0) {
			const int err = errno;
			if (err == EINTR) {
				return 0;
			}
			return err;
		}
		return 0;
	}

  private:
	int fd = -1;
};

class PosixTempFileCleanupGuard {
  public:
	explicit PosixTempFileCleanupGuard(std::filesystem::path path) : tempPath(std::move(path)) {}

	~PosixTempFileCleanupGuard() {
		if (armed && !tempPath.empty()) {
			(void)::unlink(tempPath.c_str());
		}
	}

	PosixTempFileCleanupGuard(const PosixTempFileCleanupGuard&) = delete;
	PosixTempFileCleanupGuard& operator=(const PosixTempFileCleanupGuard&) = delete;
	PosixTempFileCleanupGuard(PosixTempFileCleanupGuard&&) = delete;
	PosixTempFileCleanupGuard& operator=(PosixTempFileCleanupGuard&&) = delete;

	void disarm() noexcept {
		armed = false;
	}

  private:
	std::filesystem::path tempPath;
	bool armed = true;
};

#ifndef __APPLE__
int openReadOnlyNoIntr(const char* path) noexcept {
	while (true) {
		const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
		if (fd >= 0 || errno != EINTR) {
			return fd;
		}
	}
}

util::Result<bool, std::string> fillRandomBytesFromUrandom(std::array<std::uint8_t, randomTokenBytes>& bytes) {
	const int rawFd = openReadOnlyNoIntr("/dev/urandom");
	if (rawFd < 0) {
		const int err = errno;
		return util::Result<bool, std::string>::err(std::string{"failed to open /dev/urandom: "} + std::strerror(err));
	}
	const FdGuard fdGuard{rawFd};
	const std::span<std::uint8_t> allBytes{bytes};
	std::size_t offset = 0U;
	while (offset < allBytes.size()) {
		const std::span<std::uint8_t> remaining = allBytes.subspan(offset);
		const ssize_t readCount = ::read(fdGuard.get(), remaining.data(), remaining.size());
		if (readCount < 0) {
			if (errno == EINTR) {
				continue;
			}
			const int err = errno;
			return util::Result<bool, std::string>::err(
			    std::string{"failed to read /dev/urandom: "} + std::strerror(err));
		}
		if (readCount == 0) {
			return util::Result<bool, std::string>::err("unexpected EOF while reading /dev/urandom");
		}
		offset += static_cast<std::size_t>(readCount);
	}
	return util::Result<bool, std::string>::ok(true);
}
#endif

util::Result<bool, std::string> fillRandomBytes(std::array<std::uint8_t, randomTokenBytes>& bytes) {
#ifdef __APPLE__
	::arc4random_buf(bytes.data(), bytes.size());
	return util::Result<bool, std::string>::ok(true);
#elif defined(__linux__)
	const std::span<std::uint8_t> allBytes{bytes};
	std::size_t offset = 0U;
	while (offset < allBytes.size()) {
		const std::span<std::uint8_t> remaining = allBytes.subspan(offset);
		const ssize_t got = ::getrandom(remaining.data(), remaining.size(), 0);
		if (got < 0) {
			if (errno == EINTR) {
				continue;
			}
			if (errno == ENOSYS) {
				return fillRandomBytesFromUrandom(bytes);
			}
			const int err = errno;
			return util::Result<bool, std::string>::err(
			    std::string{"failed to generate cryptographic random bytes via getrandom: "} + std::strerror(err));
		}
		if (got == 0) {
			return util::Result<bool, std::string>::err("getrandom returned 0 bytes unexpectedly");
		}
		offset += static_cast<std::size_t>(got);
	}
	return util::Result<bool, std::string>::ok(true);
#else
	return fillRandomBytesFromUrandom(bytes);
#endif
}

std::optional<mode_t> readRegularFileMode(const std::filesystem::path& targetPath) noexcept {
	struct stat st{};
	if (::lstat(targetPath.c_str(), &st) != 0) {
		return std::nullopt;
	}
	if (!S_ISREG(st.st_mode)) {
		return std::nullopt;
	}
	return static_cast<mode_t>(st.st_mode & static_cast<mode_t>(0777));
}

struct CreatedTempFile {
	std::filesystem::path path;
	FdGuard fd;
};

int openExclusiveNoIntr(const char* path, mode_t createMode) noexcept {
	while (true) {
		const int fd = ::open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, createMode);
		if (fd >= 0 || errno != EINTR) {
			return fd;
		}
	}
}

util::Result<CreatedTempFile, std::string> createExclusiveTempFile(
    const std::filesystem::path& parentDir, mode_t createMode, const detail::TempNameGenerator& generateTempName) {
	for (int attempt = 0; attempt < maxTempCreateAttempts; ++attempt) {
		auto nameRes = generateTempName();
		if (!nameRes) {
			return util::Result<CreatedTempFile, std::string>::err(nameRes.error());
		}
		if (nameRes.value().empty()) {
			return util::Result<CreatedTempFile, std::string>::err("temporary file name generator returned empty name");
		}

		const std::filesystem::path candidate =
		    parentDir.empty() ? std::filesystem::path{nameRes.value()} : (parentDir / nameRes.value());
		const int rawFd = openExclusiveNoIntr(candidate.c_str(), createMode);
		if (rawFd >= 0) {
			return util::Result<CreatedTempFile, std::string>::ok(
			    CreatedTempFile{.path = candidate, .fd = FdGuard{rawFd}});
		}

		const int err = errno;
		if (err == EEXIST || err == ELOOP) {
			continue;
		}
		return util::Result<CreatedTempFile, std::string>::err(
		    "failed to create temporary file '" + candidate.string() + "': " + std::strerror(err));
	}

	return util::Result<CreatedTempFile, std::string>::err(
	    "failed to create unique temporary file after " + std::to_string(maxTempCreateAttempts) + " attempts");
}

util::Result<bool, std::string> writeAllPosix(int fd, std::string_view content, const std::filesystem::path& tempPath) {
	std::size_t written = 0U;
	while (written < content.size()) {
		const std::string_view remaining = content.substr(written);
		const ssize_t count = ::write(fd, remaining.data(), remaining.size());
		if (count < 0) {
			if (errno == EINTR) {
				continue;
			}
			const int err = errno;
			return util::Result<bool, std::string>::err(
			    "failed to write temporary file '" + tempPath.string() + "': " + std::strerror(err));
		}
		if (count == 0) {
			return util::Result<bool, std::string>::err(
			    "failed to write temporary file '" + tempPath.string() + "' (short write of 0 bytes)");
		}
		written += static_cast<std::size_t>(count);
	}
	return util::Result<bool, std::string>::ok(true);
}

util::Result<bool, std::string> applyModePosix(int fd, mode_t mode, const std::filesystem::path& tempPath) {
	while (true) {
		if (::fchmod(fd, mode) == 0) {
			return util::Result<bool, std::string>::ok(true);
		}
		if (errno != EINTR) {
			break;
		}
	}

	const int err = errno;
#if defined(EOPNOTSUPP) && (EOPNOTSUPP != ENOTSUP)
	if (err == EPERM || err == ENOTSUP || err == EOPNOTSUPP || err == ENOSYS) {
		return util::Result<bool, std::string>::ok(true);
	}
#else
	if (err == EPERM || err == ENOTSUP || err == ENOSYS) {
		return util::Result<bool, std::string>::ok(true);
	}
#endif
	return util::Result<bool, std::string>::err(
	    "failed to set permissions on temporary file '" + tempPath.string() + "': " + std::strerror(err));
}

#endif

} // namespace

namespace detail {

util::Result<std::string, std::string> generateRandomTempName() {
	std::array<std::uint8_t, randomTokenBytes> bytes{};
	auto rngRes = fillRandomBytes(bytes);
	if (!rngRes) {
		return util::Result<std::string, std::string>::err(rngRes.error());
	}

	constexpr std::string_view prefix = ".rightstamp.";
	constexpr std::string_view suffix = ".tmp";
	constexpr std::string_view hexDigits = "0123456789abcdef";
	std::string name;
	name.reserve(prefix.size() + (bytes.size() * 2U) + suffix.size());
	name.append(prefix);
	for (const std::uint8_t byte : bytes) {
		const auto value = static_cast<unsigned int>(byte);
		name.push_back(hexDigits[(value >> 4U) & 0x0FU]);
		name.push_back(hexDigits[value & 0x0FU]);
	}
	name.append(suffix);
	return util::Result<std::string, std::string>::ok(std::move(name));
}

util::Result<bool, std::string> atomicWriteFileWithNameGenerator(
    const std::filesystem::path& targetPath, std::string_view content, const TempNameGenerator& generateTempName) {
	if (!generateTempName) {
		return util::Result<bool, std::string>::err("temporary file name generator is missing");
	}

#ifdef _WIN32
	const std::wstring targetWide = targetPath.wstring();
	const bool preserveReadOnly = targetIsReadOnlyRegularFile(targetWide);

	auto createdRes = createExclusiveTempFile(targetPath.parent_path(), generateTempName);
	if (!createdRes) {
		return util::Result<bool, std::string>::err(createdRes.error());
	}

	const std::filesystem::path tempPath = std::move(createdRes.value().path);
	const std::wstring tempWide = std::move(createdRes.value().widePath);
	// Declare cleanupGuard before fileHandle so fileHandle closes before cleanup runs on error.
	WindowsTempFileCleanupGuard cleanupGuard{tempWide};
	HandleGuard fileHandle = std::move(createdRes.value().handle);

	if (auto writeRes = writeAllWindows(fileHandle.get(), content, tempPath); !writeRes) {
		return writeRes;
	}

	if (preserveReadOnly) {
		FILE_BASIC_INFO basicInfo{};
		basicInfo.FileAttributes = FILE_ATTRIBUTE_READONLY;
		if (SetFileInformationByHandle(fileHandle.get(), FileBasicInfo, &basicInfo, sizeof(basicInfo)) != 0) {
			cleanupGuard.setMarkedReadOnly();
		}
	}

	if (const DWORD closeErr = fileHandle.closeAndCheck(); closeErr != ERROR_SUCCESS) {
		return util::Result<bool, std::string>::err("failed to close temporary file '" + tempPath.string() +
		    "' (Win32 error " + std::to_string(closeErr) + ")");
	}

	if (MoveFileExW(tempWide.c_str(), targetWide.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
		const DWORD err = GetLastError();
		return util::Result<bool, std::string>::err(
		    "failed to replace '" + targetPath.string() + "' (Win32 error " + std::to_string(err) + ")");
	}

	cleanupGuard.disarm();
	return util::Result<bool, std::string>::ok(true);
#else
	const std::optional<mode_t> originalMode = readRegularFileMode(targetPath);
	const mode_t createMode = originalMode.has_value()
	    ? static_cast<mode_t>(S_IRUSR | S_IWUSR)
	    : static_cast<mode_t>(S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH);

	auto createdRes = createExclusiveTempFile(targetPath.parent_path(), createMode, generateTempName);
	if (!createdRes) {
		return util::Result<bool, std::string>::err(createdRes.error());
	}

	const std::filesystem::path tempPath = std::move(createdRes.value().path);
	// Declare cleanupGuard before fd so fd closes before unlink runs on error.
	PosixTempFileCleanupGuard cleanupGuard{tempPath};
	FdGuard fd = std::move(createdRes.value().fd);

	if (auto writeRes = writeAllPosix(fd.get(), content, tempPath); !writeRes) {
		return writeRes;
	}

	if (originalMode.has_value()) {
		if (auto modeRes = applyModePosix(fd.get(), *originalMode, tempPath); !modeRes) {
			return modeRes;
		}
	}

	if (const int closeErr = fd.closeAndCheck(); closeErr != 0) {
		return util::Result<bool, std::string>::err(
		    "failed to close temporary file '" + tempPath.string() + "': " + std::strerror(closeErr));
	}

	if (std::rename(tempPath.c_str(), targetPath.c_str()) != 0) {
		const int err = errno;
		return util::Result<bool, std::string>::err(
		    "failed to replace '" + targetPath.string() + "': " + std::strerror(err));
	}

	cleanupGuard.disarm();
	return util::Result<bool, std::string>::ok(true);
#endif
}

} // namespace detail

util::Result<bool, std::string> atomicWriteFile(const std::filesystem::path& targetPath, std::string_view content) {
	return detail::atomicWriteFileWithNameGenerator(targetPath, content, detail::generateRandomTempName);
}

} // namespace rightstamp::engine
