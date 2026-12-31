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

#include "util/confinedFileReader.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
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
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace rightstamp::util {

namespace {

constexpr std::size_t readChunkSize = 16384U;

bool hasTrailingSeparator(std::string_view path) noexcept {
	if (path.empty()) {
		return false;
	}
#ifdef _WIN32
	return path.back() == '/' || path.back() == '\\';
#else
	return path.back() == '/';
#endif
}

Result<std::vector<std::filesystem::path>, std::string> extractRelativeComponents(std::string_view relativePath) {
	if (relativePath.empty()) {
		return Result<std::vector<std::filesystem::path>, std::string>::err("template file path cannot be empty");
	}
	if (relativePath.find('\0') != std::string_view::npos) {
		return Result<std::vector<std::filesystem::path>, std::string>::err(
		    "template file path must not contain NUL bytes");
	}

	const std::filesystem::path rawPath{relativePath};
	if (rawPath.is_absolute() || rawPath.has_root_name() || rawPath.has_root_directory()) {
		return Result<std::vector<std::filesystem::path>, std::string>::err(
		    "template file path must be relative to the configuration directory: '" + std::string{relativePath} + "'");
	}
	if (hasTrailingSeparator(relativePath)) {
		return Result<std::vector<std::filesystem::path>, std::string>::err(
		    "template file path must refer to a regular file, not a directory: '" + std::string{relativePath} + "'");
	}

	std::vector<std::filesystem::path> components;
	for (const std::filesystem::path& part : rawPath) {
		if (part.empty()) {
			continue;
		}
#ifdef _WIN32
		if (part.wstring().find(L':') != std::wstring::npos) {
			return Result<std::vector<std::filesystem::path>, std::string>::err(
			    "template file path must not contain ':' (alternate data streams and drive prefixes are not allowed): "
			    "'" +
			    std::string{relativePath} + "'");
		}
#endif
		components.push_back(part);
	}

	if (components.empty()) {
		return Result<std::vector<std::filesystem::path>, std::string>::err("template file path cannot be empty");
	}

	std::size_t depth = 0U;
	for (const std::filesystem::path& part : components) {
		if (part == ".") {
			continue;
		}
		if (part == "..") {
			if (depth == 0U) {
				return Result<std::vector<std::filesystem::path>, std::string>::err(
				    "template file path escapes configuration directory: '" + std::string{relativePath} + "'");
			}
			--depth;
		} else {
			++depth;
		}
	}

	if (components.back() == "." || components.back() == "..") {
		return Result<std::vector<std::filesystem::path>, std::string>::err(
		    "template file path must refer to a regular file, not a directory: '" + std::string{relativePath} + "'");
	}

	return Result<std::vector<std::filesystem::path>, std::string>::ok(std::move(components));
}

std::filesystem::path buildResolvedPath(const std::filesystem::path& base,
    const std::vector<std::filesystem::path>& segments, const std::filesystem::path& leaf) {
	std::filesystem::path result = base;
	for (const std::filesystem::path& segment : segments) {
		result /= segment;
	}
	result /= leaf;
	return result;
}

#ifdef _WIN32

constexpr DWORD reparseTagNameSurrogateBit = 0x20000000UL;
constexpr DWORD shareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

bool isNameSurrogateReparseTag(DWORD reparseTag) noexcept {
	return (reparseTag & reparseTagNameSurrogateBit) != 0UL;
}

bool isNameSurrogateReparsePoint(const FILE_ATTRIBUTE_TAG_INFO& tagInfo) noexcept {
	return (tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0UL &&
	    isNameSurrogateReparseTag(tagInfo.ReparseTag);
}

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

  private:
	HANDLE handle = INVALID_HANDLE_VALUE;
};

Result<FILE_ATTRIBUTE_TAG_INFO, std::string> queryAttributeTagInfo(
    HANDLE handle, const std::filesystem::path& displayPath) {
	FILE_ATTRIBUTE_TAG_INFO tagInfo{};
	if (GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tagInfo, sizeof(tagInfo)) == 0) {
		const DWORD err = GetLastError();
		return Result<FILE_ATTRIBUTE_TAG_INFO, std::string>::err("failed to inspect file attributes for '" +
		    displayPath.string() + "' (Win32 error " + std::to_string(err) + ")");
	}
	return Result<FILE_ATTRIBUTE_TAG_INFO, std::string>::ok(tagInfo);
}

Result<std::wstring, std::string> getFinalPathNT(HANDLE handle, const std::filesystem::path& displayPath) {
	constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_NT;
	DWORD needed = GetFinalPathNameByHandleW(handle, nullptr, 0U, flags);
	if (needed == 0U) {
		const DWORD err = GetLastError();
		return Result<std::wstring, std::string>::err("failed to resolve final path for '" + displayPath.string() +
		    "' (Win32 error " + std::to_string(err) + ")");
	}

	while (true) {
		std::wstring buffer(static_cast<std::size_t>(needed), L'\0');
		const DWORD written = GetFinalPathNameByHandleW(handle, buffer.data(), needed, flags);
		if (written == 0U) {
			const DWORD err = GetLastError();
			return Result<std::wstring, std::string>::err("failed to resolve final path for '" + displayPath.string() +
			    "' (Win32 error " + std::to_string(err) + ")");
		}
		if (written < needed) {
			buffer.resize(static_cast<std::size_t>(written));
			return Result<std::wstring, std::string>::ok(std::move(buffer));
		}
		needed = written + 1U;
	}
}

bool isStrictlyInsideDirectoryNT(std::wstring_view candidateFinal, std::wstring_view baseDirFinal) {
	std::wstring prefix{baseDirFinal};
	if (!prefix.empty() && prefix.back() != L'\\') {
		prefix.push_back(L'\\');
	}
	return candidateFinal.size() > prefix.size() && candidateFinal.starts_with(prefix);
}

Result<std::string, std::string> readAllFromHandle(HANDLE handle, const std::filesystem::path& displayPath) {
	std::string content;
	std::array<char, readChunkSize> chunk{};

	while (true) {
		DWORD bytesRead = 0U;
		if (ReadFile(handle, chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead, nullptr) == 0) {
			const DWORD err = GetLastError();
			return Result<std::string, std::string>::err(
			    "failed to read file '" + displayPath.string() + "' (Win32 error " + std::to_string(err) + ")");
		}
		if (bytesRead == 0U) {
			break;
		}
		content.append(chunk.data(), static_cast<std::size_t>(bytesRead));
	}

	return Result<std::string, std::string>::ok(std::move(content));
}

std::optional<std::string> classifyAccessDeniedLeaf(
    const std::filesystem::path& candidate, std::string_view symlinkMessagePrefix) {
	const std::wstring candidateWide = candidate.wstring();
	const HandleGuard probe{CreateFileW(candidateWide.c_str(), FILE_READ_ATTRIBUTES, shareAll, nullptr, OPEN_EXISTING,
	    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
	if (!probe.isValid()) {
		return std::nullopt;
	}

	const auto tagRes = queryAttributeTagInfo(probe.get(), candidate);
	if (!tagRes) {
		return std::nullopt;
	}
	if (isNameSurrogateReparsePoint(tagRes.value())) {
		return std::string{symlinkMessagePrefix} + "'" + candidate.string() + "'";
	}
	if ((tagRes.value().FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0UL) {
		return "path is not a regular file: '" + candidate.string() + "'";
	}
	return std::nullopt;
}

Result<std::wstring, std::string> openAndVerifyBaseDirNT(const std::filesystem::path& canonicalBaseDir) {
	const std::wstring baseWide = canonicalBaseDir.wstring();
	const HandleGuard baseHandle{CreateFileW(
	    baseWide.c_str(), FILE_READ_ATTRIBUTES, shareAll, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr)};
	if (!baseHandle.isValid()) {
		const DWORD err = GetLastError();
		return Result<std::wstring, std::string>::err("failed to open configuration base directory '" +
		    canonicalBaseDir.string() + "' (Win32 error " + std::to_string(err) + ")");
	}

	const auto tagRes = queryAttributeTagInfo(baseHandle.get(), canonicalBaseDir);
	if (!tagRes) {
		return Result<std::wstring, std::string>::err(tagRes.error());
	}
	if ((tagRes.value().FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0UL) {
		return Result<std::wstring, std::string>::err(
		    "configuration base path is not a directory: '" + canonicalBaseDir.string() + "'");
	}
	return getFinalPathNT(baseHandle.get(), canonicalBaseDir);
}

std::optional<std::string> verifyIntermediateDirectoryWindows(
    const std::filesystem::path& candidate, std::wstring_view baseDirFinal) {
	const std::wstring candidateWide = candidate.wstring();
	const HandleGuard dirHandle{CreateFileW(candidateWide.c_str(), FILE_READ_ATTRIBUTES, shareAll, nullptr,
	    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
	if (!dirHandle.isValid()) {
		const DWORD err = GetLastError();
		if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
			return "file does not exist: '" + candidate.string() + "'";
		}
		return "failed to open directory '" + candidate.string() + "' (Win32 error " + std::to_string(err) + ")";
	}

	const auto tagRes = queryAttributeTagInfo(dirHandle.get(), candidate);
	if (!tagRes) {
		return tagRes.error();
	}
	if (isNameSurrogateReparsePoint(tagRes.value())) {
		return "symbolic links are not allowed in template file path: '" + candidate.string() + "'";
	}
	if ((tagRes.value().FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0UL) {
		return "path component is not a directory: '" + candidate.string() + "'";
	}

	const auto finalRes = getFinalPathNT(dirHandle.get(), candidate);
	if (!finalRes) {
		return finalRes.error();
	}
	if (!isStrictlyInsideDirectoryNT(finalRes.value(), baseDirFinal)) {
		return "template file path escapes configuration directory: '" + candidate.string() + "'";
	}
	return std::nullopt;
}

Result<HandleGuard, std::string> reopenNonSurrogateFileWindows(const std::filesystem::path& resolvedPath,
    std::wstring_view expectedFinalPath, std::string_view symlinkMessagePrefix, std::string_view changedMessagePrefix) {
	const std::wstring pathWide = resolvedPath.wstring();
	HandleGuard reopened{CreateFileW(
	    pathWide.c_str(), FILE_GENERIC_READ, shareAll, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
	if (!reopened.isValid()) {
		const DWORD err = GetLastError();
		return Result<HandleGuard, std::string>::err(
		    "failed to reopen file '" + resolvedPath.string() + "' (Win32 error " + std::to_string(err) + ")");
	}
	if (GetFileType(reopened.get()) != FILE_TYPE_DISK) {
		return Result<HandleGuard, std::string>::err("path is not a regular file: '" + resolvedPath.string() + "'");
	}
	const auto tagRes = queryAttributeTagInfo(reopened.get(), resolvedPath);
	if (!tagRes) {
		return Result<HandleGuard, std::string>::err(tagRes.error());
	}
	if (isNameSurrogateReparsePoint(tagRes.value())) {
		return Result<HandleGuard, std::string>::err(
		    std::string{symlinkMessagePrefix} + "'" + resolvedPath.string() + "'");
	}
	if ((tagRes.value().FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0UL) {
		return Result<HandleGuard, std::string>::err("path is not a regular file: '" + resolvedPath.string() + "'");
	}
	const auto finalRes = getFinalPathNT(reopened.get(), resolvedPath);
	if (!finalRes) {
		return Result<HandleGuard, std::string>::err(finalRes.error());
	}
	if (finalRes.value() != expectedFinalPath) {
		return Result<HandleGuard, std::string>::err(
		    std::string{changedMessagePrefix} + "'" + resolvedPath.string() + "'");
	}
	return Result<HandleGuard, std::string>::ok(std::move(reopened));
}

Result<ConfinedFile, std::string> openAndReadLeafWindows(
    const std::filesystem::path& resolvedPath, std::wstring_view baseDirFinal) {
	constexpr std::string_view symlinkPrefix = "symbolic links are not allowed in template file path: ";
	constexpr std::string_view changedPrefix = "template file path changed during open: ";
	const std::wstring pathWide = resolvedPath.wstring();
	HandleGuard fileHandle{CreateFileW(pathWide.c_str(), FILE_GENERIC_READ, shareAll, nullptr, OPEN_EXISTING,
	    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
	if (!fileHandle.isValid()) {
		const DWORD err = GetLastError();
		if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
			return Result<ConfinedFile, std::string>::err("file does not exist: '" + resolvedPath.string() + "'");
		}
		if (err == ERROR_ACCESS_DENIED) {
			if (auto specific = classifyAccessDeniedLeaf(resolvedPath, symlinkPrefix); specific.has_value()) {
				return Result<ConfinedFile, std::string>::err(*specific);
			}
		}
		return Result<ConfinedFile, std::string>::err(
		    "failed to open file '" + resolvedPath.string() + "' (Win32 error " + std::to_string(err) + ")");
	}

	if (GetFileType(fileHandle.get()) != FILE_TYPE_DISK) {
		return Result<ConfinedFile, std::string>::err("path is not a regular file: '" + resolvedPath.string() + "'");
	}

	const auto tagRes = queryAttributeTagInfo(fileHandle.get(), resolvedPath);
	if (!tagRes) {
		return Result<ConfinedFile, std::string>::err(tagRes.error());
	}
	if (isNameSurrogateReparsePoint(tagRes.value())) {
		return Result<ConfinedFile, std::string>::err(std::string{symlinkPrefix} + "'" + resolvedPath.string() + "'");
	}
	if ((tagRes.value().FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0UL) {
		return Result<ConfinedFile, std::string>::err("path is not a regular file: '" + resolvedPath.string() + "'");
	}

	const auto fileFinalRes = getFinalPathNT(fileHandle.get(), resolvedPath);
	if (!fileFinalRes) {
		return Result<ConfinedFile, std::string>::err(fileFinalRes.error());
	}
	if (!isStrictlyInsideDirectoryNT(fileFinalRes.value(), baseDirFinal)) {
		return Result<ConfinedFile, std::string>::err(
		    "template file path escapes configuration directory: '" + resolvedPath.string() + "'");
	}

	if ((tagRes.value().FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0UL) {
		auto reopenedRes =
		    reopenNonSurrogateFileWindows(resolvedPath, fileFinalRes.value(), symlinkPrefix, changedPrefix);
		if (!reopenedRes) {
			return Result<ConfinedFile, std::string>::err(reopenedRes.error());
		}
		fileHandle = std::move(reopenedRes).value();
	}

	auto contentRes = readAllFromHandle(fileHandle.get(), resolvedPath);
	if (!contentRes) {
		return Result<ConfinedFile, std::string>::err(contentRes.error());
	}

	return Result<ConfinedFile, std::string>::ok(
	    ConfinedFile{.resolvedPath = resolvedPath, .content = std::move(contentRes).value()});
}

Result<std::string, std::string> readRegularFileWindows(const std::filesystem::path& path, bool followSymlinks) {
	constexpr std::string_view symlinkPrefix = "path is a symbolic link: ";
	constexpr std::string_view changedPrefix = "file path changed during open: ";
	const DWORD flags =
	    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS | (followSymlinks ? 0UL : FILE_FLAG_OPEN_REPARSE_POINT);
	const std::wstring pathWide = path.wstring();
	HandleGuard fileHandle{
	    CreateFileW(pathWide.c_str(), FILE_GENERIC_READ, shareAll, nullptr, OPEN_EXISTING, flags, nullptr)};
	if (!fileHandle.isValid()) {
		const DWORD err = GetLastError();
		if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
			return Result<std::string, std::string>::err("file does not exist: '" + path.string() + "'");
		}
		if (!followSymlinks && err == ERROR_ACCESS_DENIED) {
			if (auto specific = classifyAccessDeniedLeaf(path, symlinkPrefix); specific.has_value()) {
				return Result<std::string, std::string>::err(*specific);
			}
		}
		return Result<std::string, std::string>::err(
		    "failed to open file '" + path.string() + "' (Win32 error " + std::to_string(err) + ")");
	}

	if (GetFileType(fileHandle.get()) != FILE_TYPE_DISK) {
		return Result<std::string, std::string>::err("path is not a regular file: '" + path.string() + "'");
	}

	const auto tagRes = queryAttributeTagInfo(fileHandle.get(), path);
	if (!tagRes) {
		return Result<std::string, std::string>::err(tagRes.error());
	}
	if (!followSymlinks && isNameSurrogateReparsePoint(tagRes.value())) {
		return Result<std::string, std::string>::err(std::string{symlinkPrefix} + "'" + path.string() + "'");
	}
	if ((tagRes.value().FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0UL) {
		return Result<std::string, std::string>::err("path is not a regular file: '" + path.string() + "'");
	}

	if (!followSymlinks && (tagRes.value().FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0UL) {
		const auto fileFinalRes = getFinalPathNT(fileHandle.get(), path);
		if (!fileFinalRes) {
			return Result<std::string, std::string>::err(fileFinalRes.error());
		}
		auto reopenedRes = reopenNonSurrogateFileWindows(path, fileFinalRes.value(), symlinkPrefix, changedPrefix);
		if (!reopenedRes) {
			return Result<std::string, std::string>::err(reopenedRes.error());
		}
		fileHandle = std::move(reopenedRes).value();
	}

	return readAllFromHandle(fileHandle.get(), path);
}

Result<ConfinedFile, std::string> readConfinedWindows(const std::filesystem::path& canonicalBaseDir,
    const std::vector<std::filesystem::path>& components, std::string_view relativePath) {
	const auto baseFinalRes = openAndVerifyBaseDirNT(canonicalBaseDir);
	if (!baseFinalRes) {
		return Result<ConfinedFile, std::string>::err(baseFinalRes.error());
	}
	const std::wstring& baseDirFinal = baseFinalRes.value();

	std::vector<std::filesystem::path> relSegments;
	for (std::size_t i = 0U; i + 1U < components.size(); ++i) {
		const std::filesystem::path& comp = components[i];
		if (comp == ".") {
			continue;
		}
		if (comp == "..") {
			if (relSegments.empty()) {
				return Result<ConfinedFile, std::string>::err(
				    "template file path escapes configuration directory: '" + std::string{relativePath} + "'");
			}
			relSegments.pop_back();
			continue;
		}

		const std::filesystem::path candidate = buildResolvedPath(canonicalBaseDir, relSegments, comp);
		if (auto dirErr = verifyIntermediateDirectoryWindows(candidate, baseDirFinal); dirErr.has_value()) {
			return Result<ConfinedFile, std::string>::err(*dirErr);
		}
		relSegments.push_back(comp);
	}

	const std::filesystem::path resolvedPath = buildResolvedPath(canonicalBaseDir, relSegments, components.back());
	return openAndReadLeafWindows(resolvedPath, baseDirFinal);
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

	[[nodiscard]] bool isValid() const noexcept {
		return fd >= 0;
	}

  private:
	int fd = -1;
};

int openNoIntr(const char* path, int flags) noexcept {
	while (true) {
		const int fd = ::open(path, flags);
		if (fd >= 0 || errno != EINTR) {
			return fd;
		}
	}
}

int openatNoIntr(int dirFd, const char* name, int flags) noexcept {
	while (true) {
		const int fd = ::openat(dirFd, name, flags);
		if (fd >= 0 || errno != EINTR) {
			return fd;
		}
	}
}

bool isSymlinkAt(int dirFd, const char* name) noexcept {
	struct stat st{};
	if (::fstatat(dirFd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		return false;
	}
	return S_ISLNK(st.st_mode);
}

Result<std::string, std::string> readAllFromFd(int fd, const std::filesystem::path& displayPath) {
	std::string content;
	std::array<char, readChunkSize> chunk{};

	while (true) {
		const ssize_t count = ::read(fd, chunk.data(), chunk.size());
		if (count < 0) {
			if (errno == EINTR) {
				continue;
			}
			const int err = errno;
			return Result<std::string, std::string>::err(
			    "failed to read file '" + displayPath.string() + "': " + std::strerror(err));
		}
		if (count == 0) {
			break;
		}
		content.append(chunk.data(), static_cast<std::size_t>(count));
	}

	return Result<std::string, std::string>::ok(std::move(content));
}

std::string formatPosixOpenError(
    int dirFd, const std::string& entryName, const std::filesystem::path& displayPath, int err, bool expectDirectory) {
	if (err == ELOOP || isSymlinkAt(dirFd, entryName.c_str())) {
		return "symbolic links are not allowed in template file path: '" + displayPath.string() + "'";
	}
	if (err == ENOENT) {
		return "file does not exist: '" + displayPath.string() + "'";
	}
	if (expectDirectory && err == ENOTDIR) {
		return "path component is not a directory: '" + displayPath.string() + "'";
	}
	return "failed to open '" + displayPath.string() + "': " + std::strerror(err);
}

Result<ConfinedFile, std::string> readConfinedPosix(const std::filesystem::path& canonicalBaseDir,
    const std::vector<std::filesystem::path>& components, std::string_view relativePath) {
	const std::string basePathStr = canonicalBaseDir.string();
	FdGuard baseFd{openNoIntr(basePathStr.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
	if (!baseFd.isValid()) {
		const int err = errno;
		return Result<ConfinedFile, std::string>::err(
		    "failed to open configuration base directory '" + basePathStr + "': " + std::strerror(err));
	}

	std::vector<FdGuard> dirStack;
	dirStack.push_back(std::move(baseFd));
	std::vector<std::filesystem::path> relSegments;

	for (std::size_t i = 0U; i + 1U < components.size(); ++i) {
		const std::filesystem::path& comp = components[i];
		if (comp == ".") {
			continue;
		}
		if (comp == "..") {
			if (dirStack.size() <= 1U) {
				return Result<ConfinedFile, std::string>::err(
				    "template file path escapes configuration directory: '" + std::string{relativePath} + "'");
			}
			dirStack.pop_back();
			relSegments.pop_back();
			continue;
		}

		const std::filesystem::path candidate = buildResolvedPath(canonicalBaseDir, relSegments, comp);
		const std::string compStr = comp.string();
		FdGuard nextDir{
		    openatNoIntr(dirStack.back().get(), compStr.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
		if (!nextDir.isValid()) {
			const int err = errno;
			return Result<ConfinedFile, std::string>::err(
			    formatPosixOpenError(dirStack.back().get(), compStr, candidate, err, true));
		}
		dirStack.push_back(std::move(nextDir));
		relSegments.push_back(comp);
	}

	const std::filesystem::path& leaf = components.back();
	const std::filesystem::path resolvedPath = buildResolvedPath(canonicalBaseDir, relSegments, leaf);
	const std::string leafStr = leaf.string();
	const FdGuard fileFd{
	    openatNoIntr(dirStack.back().get(), leafStr.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)};
	if (!fileFd.isValid()) {
		const int err = errno;
		return Result<ConfinedFile, std::string>::err(
		    formatPosixOpenError(dirStack.back().get(), leafStr, resolvedPath, err, false));
	}

	struct stat st{};
	if (::fstat(fileFd.get(), &st) != 0) {
		const int err = errno;
		return Result<ConfinedFile, std::string>::err(
		    "failed to stat file '" + resolvedPath.string() + "': " + std::strerror(err));
	}
	if (!S_ISREG(st.st_mode)) {
		return Result<ConfinedFile, std::string>::err("path is not a regular file: '" + resolvedPath.string() + "'");
	}

	auto contentRes = readAllFromFd(fileFd.get(), resolvedPath);
	if (!contentRes) {
		return Result<ConfinedFile, std::string>::err(contentRes.error());
	}

	return Result<ConfinedFile, std::string>::ok(
	    ConfinedFile{.resolvedPath = resolvedPath, .content = std::move(contentRes).value()});
}

Result<std::string, std::string> readRegularFilePosix(const std::filesystem::path& path, bool followSymlinks) {
	int flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
	if (!followSymlinks) {
		flags |= O_NOFOLLOW;
	}
	const std::string pathStr = path.string();
	const FdGuard fileFd{openNoIntr(pathStr.c_str(), flags)};
	if (!fileFd.isValid()) {
		const int err = errno;
		if (!followSymlinks && err == ELOOP) {
			return Result<std::string, std::string>::err("path is a symbolic link: '" + pathStr + "'");
		}
		if (err == ENOENT) {
			return Result<std::string, std::string>::err("file does not exist: '" + pathStr + "'");
		}
		return Result<std::string, std::string>::err("failed to open file '" + pathStr + "': " + std::strerror(err));
	}

	struct stat st{};
	if (::fstat(fileFd.get(), &st) != 0) {
		const int err = errno;
		return Result<std::string, std::string>::err("failed to stat file '" + pathStr + "': " + std::strerror(err));
	}
	if (!S_ISREG(st.st_mode)) {
		return Result<std::string, std::string>::err("path is not a regular file: '" + pathStr + "'");
	}

	return readAllFromFd(fileFd.get(), path);
}

#endif

} // namespace

std::optional<std::string> validateConfinedRelativePath(std::string_view relativePath) {
	const auto components = extractRelativeComponents(relativePath);
	if (!components) {
		return components.error();
	}
	return std::nullopt;
}

Result<ConfinedFile, std::string> readConfinedTextFile(
    const std::filesystem::path& baseDir, std::string_view relativePath) {
	const auto componentsRes = extractRelativeComponents(relativePath);
	if (!componentsRes) {
		return Result<ConfinedFile, std::string>::err(componentsRes.error());
	}

	const std::filesystem::path effectiveBaseDir = baseDir.empty() ? std::filesystem::path{"."} : baseDir;
	std::error_code ec;
	const std::filesystem::path canonicalBaseDir = std::filesystem::canonical(effectiveBaseDir, ec);
	if (ec) {
		return Result<ConfinedFile, std::string>::err(
		    "configuration base directory does not exist: '" + effectiveBaseDir.string() + "'");
	}

#ifdef _WIN32
	return readConfinedWindows(canonicalBaseDir, componentsRes.value(), relativePath);
#else
	return readConfinedPosix(canonicalBaseDir, componentsRes.value(), relativePath);
#endif
}

Result<std::string, std::string> readRegularFile(const std::filesystem::path& path, bool followSymlinks) {
#ifdef _WIN32
	return readRegularFileWindows(path, followSymlinks);
#else
	return readRegularFilePosix(path, followSymlinks);
#endif
}

} // namespace rightstamp::util
