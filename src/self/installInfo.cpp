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

#include "self/installInfo.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <toml++/toml.hpp>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
// clang-format on
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace rightstamp::self {

namespace {

constexpr std::size_t maxReceiptFileBytes = 65536U;

#ifdef _WIN32
constexpr DWORD reparseTagNameSurrogateBit = 0x20000000UL;
constexpr DWORD shareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

class HandleGuard {
  public:
	explicit HandleGuard(HANDLE raw = INVALID_HANDLE_VALUE) noexcept : handle(raw) {}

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

class CoTaskMemGuard {
  public:
	explicit CoTaskMemGuard(PWSTR ptr = nullptr) noexcept : raw(ptr) {}

	~CoTaskMemGuard() {
		if (raw != nullptr) {
			CoTaskMemFree(raw);
		}
	}

	CoTaskMemGuard(const CoTaskMemGuard&) = delete;
	CoTaskMemGuard& operator=(const CoTaskMemGuard&) = delete;
	CoTaskMemGuard(CoTaskMemGuard&&) = delete;
	CoTaskMemGuard& operator=(CoTaskMemGuard&&) = delete;

	[[nodiscard]] const wchar_t* get() const noexcept {
		return raw;
	}

  private:
	PWSTR raw = nullptr;
};

std::string wideToUtf8(std::wstring_view wide) {
	if (wide.empty()) {
		return {};
	}
	const int utf8Len =
	    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
	if (utf8Len <= 0) {
		return {};
	}
	std::string utf8(static_cast<std::size_t>(utf8Len), '\0');
	WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), utf8Len, nullptr, nullptr);
	return utf8;
}

std::string readKnownFolderUtf8(REFKNOWNFOLDERID folderId) {
	PWSTR raw = nullptr;
	if (FAILED(SHGetKnownFolderPath(folderId, KF_FLAG_DEFAULT, nullptr, &raw)) || raw == nullptr) {
		return {};
	}
	const CoTaskMemGuard guard{raw};
	return wideToUtf8(guard.get());
}

bool isNameSurrogateReparsePoint(const FILE_ATTRIBUTE_TAG_INFO& tagInfo) noexcept {
	return (tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0UL &&
	    (tagInfo.ReparseTag & reparseTagNameSurrogateBit) != 0UL;
}
#else
class FdGuard {
  public:
	explicit FdGuard(int raw = -1) noexcept : fd(raw) {}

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

	[[nodiscard]] bool isValid() const noexcept {
		return fd >= 0;
	}

	[[nodiscard]] int get() const noexcept {
		return fd;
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
#endif

std::string readEnvVar(const char* name) {
#ifdef _WIN32
	const int wideLen = MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
	if (wideLen <= 1) {
		return {};
	}
	std::wstring wideName(static_cast<std::size_t>(wideLen - 1), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, name, -1, wideName.data(), wideLen);

	DWORD needed = GetEnvironmentVariableW(wideName.c_str(), nullptr, 0);
	if (needed == 0) {
		return {};
	}
	std::wstring wideVal(static_cast<std::size_t>(needed), L'\0');
	const DWORD written = GetEnvironmentVariableW(wideName.c_str(), wideVal.data(), needed);
	if (written == 0 || written >= needed) {
		return {};
	}
	wideVal.resize(static_cast<std::size_t>(written));

	return wideToUtf8(wideVal);
#else
	const char* raw = std::getenv(name);
	return raw != nullptr ? std::string{raw} : std::string{};
#endif
}

std::string normalizeForCompare(std::string_view raw, bool caseInsensitive) {
	std::string out;
	out.reserve(raw.size());
	bool prevSlash = false;
	for (const char ch : raw) {
		char c = (ch == '\\') ? '/' : ch;
		if (caseInsensitive) {
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		if (c == '/') {
			if (prevSlash && out.size() > 1) {
				continue;
			}
			prevSlash = true;
		} else {
			prevSlash = false;
		}
		out.push_back(c);
	}
	while (out.size() > 1 && out.back() == '/') {
		out.pop_back();
	}
	return out;
}

std::string joinPosixStyle(std::string_view base, std::string_view suffix) {
	std::string result{base};
	while (!result.empty() && (result.back() == '/' || result.back() == '\\')) {
		result.pop_back();
	}
	if (!result.empty()) {
		result.push_back('/');
	}
	result.append(suffix);
	return result;
}

std::string escapeTomlBasicString(std::string_view raw) {
	std::string escaped;
	escaped.reserve(raw.size() + 8);
	for (const char ch : raw) {
		switch (ch) {
			case '\\':
				escaped.append("\\\\");
				break;
			case '"':
				escaped.append("\\\"");
				break;
			case '\n':
				escaped.append("\\n");
				break;
			case '\r':
				escaped.append("\\r");
				break;
			case '\t':
				escaped.append("\\t");
				break;
			default:
				escaped.push_back(ch);
				break;
		}
	}
	return escaped;
}

std::string_view scopeToString(InstallScope scope) noexcept {
	switch (scope) {
		case InstallScope::User:
			return "user";
		case InstallScope::System:
			return "system";
		case InstallScope::Custom:
			return "custom";
	}
	return "user";
}

std::optional<InstallScope> parseScope(std::string_view raw) noexcept {
	if (raw == "user") {
		return InstallScope::User;
	}
	if (raw == "system") {
		return InstallScope::System;
	}
	if (raw == "custom") {
		return InstallScope::Custom;
	}
	return std::nullopt;
}

enum class ReceiptProbeStatus : std::uint8_t {
	NotFound,
	Ok,
	Error,
};

struct ReceiptProbeResult {
	ReceiptProbeStatus status = ReceiptProbeStatus::NotFound;
	std::string content;
	std::string error;
};

bool hasControlChars(std::string_view raw) noexcept {
	return std::ranges::any_of(raw, [](char ch) {
		const auto byte = static_cast<unsigned char>(ch);
		return byte < 0x20U || byte == 0x7FU;
	});
}

bool isAsciiAlpha(char ch) noexcept {
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

bool isPathSeparator(char ch, HostPlatform platform) noexcept {
	return ch == '/' || (platform == HostPlatform::Windows && ch == '\\');
}

std::string toLowerAscii(std::string_view raw) {
	std::string out;
	out.reserve(raw.size());
	for (const char ch : raw) {
		out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
	}
	return out;
}

bool initRootComponent(
    std::string_view raw, HostPlatform platform, std::vector<std::string>& segments, std::size_t& cursor) {
	if (platform == HostPlatform::Windows) {
		if (raw.size() < 3U || !isAsciiAlpha(raw[0]) || raw[1] != ':' || !isPathSeparator(raw[2], platform)) {
			return false;
		}
		if (raw.find(':', 2U) != std::string_view::npos) {
			return false;
		}
		std::string drive;
		drive.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(raw[0]))));
		drive.push_back(':');
		segments.push_back(std::move(drive));
		cursor = 3U;
		return true;
	}
	if (raw.front() != '/' || (raw.size() >= 2U && raw[1] == '/')) {
		return false;
	}
	segments.emplace_back("/");
	cursor = 1U;
	return true;
}

std::optional<std::vector<std::string>> splitNormalizedComponents(std::string_view raw, HostPlatform platform) {
	if (raw.empty() || hasControlChars(raw)) {
		return std::nullopt;
	}

	std::vector<std::string> segments;
	std::size_t cursor = 0;
	if (!initRootComponent(raw, platform, segments, cursor)) {
		return std::nullopt;
	}

	while (cursor < raw.size()) {
		while (cursor < raw.size() && isPathSeparator(raw[cursor], platform)) {
			++cursor;
		}
		if (cursor >= raw.size()) {
			break;
		}
		const std::size_t start = cursor;
		while (cursor < raw.size() && !isPathSeparator(raw[cursor], platform)) {
			++cursor;
		}
		const std::string_view part = raw.substr(start, cursor - start);
		if (part == "." || part == "..") {
			return std::nullopt;
		}
		segments.push_back(platform == HostPlatform::Windows ? toLowerAscii(part) : std::string{part});
	}
	return segments;
}

std::vector<std::string> parentComponents(const std::vector<std::string>& components) {
	if (components.size() <= 1U) {
		return {};
	}
	return std::vector<std::string>{components.begin(), components.end() - 1};
}

std::vector<std::string> appendComponent(
    const std::vector<std::string>& components, std::string_view child, HostPlatform platform) {
	std::vector<std::string> result = components;
	result.push_back(platform == HostPlatform::Windows ? toLowerAscii(child) : std::string{child});
	return result;
}

bool hasVendorAppSuffix(const std::vector<std::string>& appComponents, HostPlatform platform) {
	if (appComponents.size() < 3U) {
		return false;
	}
	const std::string& vendor = appComponents[appComponents.size() - 2U];
	const std::string& app = appComponents[appComponents.size() - 1U];
	switch (platform) {
		case HostPlatform::Linux:
			return vendor == "itergen-systems" && app == "rightstamp";
		case HostPlatform::MacOS:
			return vendor == "Itergen Systems" && app == "Rightstamp";
		case HostPlatform::Windows:
			return vendor == "itergen systems" && app == "rightstamp";
	}
	return false;
}

std::optional<std::vector<std::string>> canonicalSystemAppComponents(
    const PathEnvironment& env, HostPlatform platform) {
	switch (platform) {
		case HostPlatform::Linux:
			return splitNormalizedComponents("/opt/itergen-systems/rightstamp", platform);
		case HostPlatform::MacOS:
			return splitNormalizedComponents("/Library/Application Support/Itergen Systems/Rightstamp", platform);
		case HostPlatform::Windows: {
			const std::string progFiles =
			    !env.programFiles.empty() ? env.programFiles : std::string{"C:/Program Files"};
			return splitNormalizedComponents(joinPosixStyle(progFiles, "Itergen Systems/Rightstamp"), platform);
		}
	}
	return std::nullopt;
}

std::string resolveXdgDir(std::string_view explicitDir, std::string_view home, std::string_view fallbackRel) {
	if (!explicitDir.empty()) {
		return std::string{explicitDir};
	}
	if (!home.empty()) {
		return joinPosixStyle(home, fallbackRel);
	}
	return {};
}

std::optional<std::vector<std::string>> canonicalUserSymlinkComponents(
    const PathEnvironment& env, HostPlatform platform) {
	switch (platform) {
		case HostPlatform::Linux: {
			const std::string binDir = resolveXdgDir(env.xdgBinHome, env.home, ".local/bin");
			if (binDir.empty()) {
				return std::nullopt;
			}
			return splitNormalizedComponents(joinPosixStyle(binDir, "rightstamp"), platform);
		}
		case HostPlatform::MacOS: {
			if (env.home.empty()) {
				return std::nullopt;
			}
			return splitNormalizedComponents(joinPosixStyle(env.home, ".local/bin/rightstamp"), platform);
		}
		case HostPlatform::Windows:
			return std::nullopt;
	}
	return std::nullopt;
}

std::string_view expectedExeNameForPlatform(HostPlatform platform) noexcept {
	return platform == HostPlatform::Windows ? "rightstamp.exe" : "rightstamp";
}

ReceiptProbeResult readRegularFileNoFollow(const std::filesystem::path& path) {
#ifdef _WIN32
	const std::wstring pathWide = path.wstring();
	const HandleGuard probeHandle{CreateFileW(pathWide.c_str(), FILE_GENERIC_READ, shareAll, nullptr, OPEN_EXISTING,
	    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
	if (!probeHandle.isValid()) {
		const DWORD err = GetLastError();
		if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
			return ReceiptProbeResult{.status = ReceiptProbeStatus::NotFound, .content = {}, .error = {}};
		}
		if (detail::isSymlinkOrReparsePoint(path)) {
			return ReceiptProbeResult{
			    .status = ReceiptProbeStatus::Error,
			    .content = {},
			    .error = "install receipt '" + path.string() + "' must not be a symbolic link or reparse point",
			};
		}
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error = "failed to open install receipt '" + path.string() + "' (Win32 error " + std::to_string(err) + ")",
		};
	}

	if (GetFileType(probeHandle.get()) != FILE_TYPE_DISK) {
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error = "install receipt '" + path.string() + "' is not a regular file",
		};
	}

	FILE_ATTRIBUTE_TAG_INFO tagInfo{};
	if (GetFileInformationByHandleEx(probeHandle.get(), FileAttributeTagInfo, &tagInfo, sizeof(tagInfo)) == FALSE) {
		const DWORD err = GetLastError();
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error =
		        "failed to inspect install receipt '" + path.string() + "' (Win32 error " + std::to_string(err) + ")",
		};
	}
	if (isNameSurrogateReparsePoint(tagInfo)) {
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error = "install receipt '" + path.string() + "' must not be a symbolic link or reparse point",
		};
	}
	if ((tagInfo.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0UL) {
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error = "install receipt '" + path.string() + "' is a directory, not a regular file",
		};
	}

	std::string content;
	std::array<char, 4096U> chunk{};
	while (true) {
		DWORD bytesRead = 0U;
		if (ReadFile(probeHandle.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &bytesRead, nullptr) == FALSE) {
			const DWORD err = GetLastError();
			return ReceiptProbeResult{
			    .status = ReceiptProbeStatus::Error,
			    .content = {},
			    .error =
			        "failed to read install receipt '" + path.string() + "' (Win32 error " + std::to_string(err) + ")",
			};
		}
		if (bytesRead == 0U) {
			break;
		}
		if (content.size() + static_cast<std::size_t>(bytesRead) > maxReceiptFileBytes) {
			return ReceiptProbeResult{
			    .status = ReceiptProbeStatus::Error,
			    .content = {},
			    .error = "install receipt '" + path.string() + "' exceeds maximum allowed size",
			};
		}
		content.append(chunk.data(), static_cast<std::size_t>(bytesRead));
	}
	return ReceiptProbeResult{.status = ReceiptProbeStatus::Ok, .content = std::move(content), .error = {}};
#else
	const std::string pathStr = path.string();
	const FdGuard fd{openNoIntr(pathStr.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)};
	if (!fd.isValid()) {
		const int err = errno;
		if (err == ENOENT || err == ENOTDIR) {
			return ReceiptProbeResult{.status = ReceiptProbeStatus::NotFound, .content = {}, .error = {}};
		}
		if (err == ELOOP) {
			return ReceiptProbeResult{
			    .status = ReceiptProbeStatus::Error,
			    .content = {},
			    .error = "install receipt '" + pathStr + "' must not be a symbolic link",
			};
		}
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error = "failed to open install receipt '" + pathStr + "': " + std::strerror(err),
		};
	}

	struct stat st{};
	if (::fstat(fd.get(), &st) != 0) {
		const int err = errno;
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error = "failed to stat install receipt '" + pathStr + "': " + std::strerror(err),
		};
	}
	if (!S_ISREG(st.st_mode)) {
		return ReceiptProbeResult{
		    .status = ReceiptProbeStatus::Error,
		    .content = {},
		    .error = "install receipt '" + pathStr + "' is not a regular file",
		};
	}

	std::string content;
	std::array<char, 4096U> chunk{};
	while (true) {
		const ssize_t count = ::read(fd.get(), chunk.data(), chunk.size());
		if (count < 0) {
			if (errno == EINTR) {
				continue;
			}
			const int err = errno;
			return ReceiptProbeResult{
			    .status = ReceiptProbeStatus::Error,
			    .content = {},
			    .error = "failed to read install receipt '" + pathStr + "': " + std::strerror(err),
			};
		}
		if (count == 0) {
			break;
		}
		if (content.size() + static_cast<std::size_t>(count) > maxReceiptFileBytes) {
			return ReceiptProbeResult{
			    .status = ReceiptProbeStatus::Error,
			    .content = {},
			    .error = "install receipt '" + pathStr + "' exceeds maximum allowed size",
			};
		}
		content.append(chunk.data(), static_cast<std::size_t>(count));
	}
	return ReceiptProbeResult{.status = ReceiptProbeStatus::Ok, .content = std::move(content), .error = {}};
#endif
}

std::optional<InstallReceipt> inferLinuxStandaloneReceipt(std::string_view normalizedExe, const PathEnvironment& env) {
	const std::string dataRoot = resolveXdgDir(env.xdgDataHome, env.home, ".local/share");
	if (!dataRoot.empty()) {
		const std::string userApp = joinPosixStyle(dataRoot, "itergen-systems/rightstamp");
		const std::string userBin = joinPosixStyle(userApp, "bin");
		const std::string userExe = joinPosixStyle(userBin, "rightstamp");
		if (normalizedExe == normalizeForCompare(userExe, false)) {
			const std::string symlinkDir = resolveXdgDir(env.xdgBinHome, env.home, ".local/bin");
			InstallReceipt receipt;
			receipt.scope = InstallScope::User;
			receipt.modifyPath = false;
			receipt.appDir = std::filesystem::path{userApp};
			receipt.binDir = std::filesystem::path{userBin};
			if (!symlinkDir.empty()) {
				receipt.symlinkPath = std::filesystem::path{joinPosixStyle(symlinkDir, "rightstamp")};
			}
			receipt.receiptPath = receipt.appDir / "install.toml";
			return receipt;
		}
	}

	if (normalizedExe == "/opt/itergen-systems/rightstamp/bin/rightstamp") {
		InstallReceipt receipt;
		receipt.scope = InstallScope::System;
		receipt.modifyPath = false;
		receipt.appDir = "/opt/itergen-systems/rightstamp";
		receipt.binDir = "/opt/itergen-systems/rightstamp/bin";
		receipt.symlinkPath = "/usr/local/bin/rightstamp";
		receipt.receiptPath = receipt.appDir / "install.toml";
		return receipt;
	}
	return std::nullopt;
}

std::optional<InstallReceipt> inferMacOsStandaloneReceipt(std::string_view normalizedExe, const PathEnvironment& env) {
	if (!env.home.empty()) {
		const std::string userApp = joinPosixStyle(env.home, "Library/Application Support/Itergen Systems/Rightstamp");
		const std::string userBin = joinPosixStyle(userApp, "bin");
		const std::string userExe = joinPosixStyle(userBin, "rightstamp");
		if (normalizedExe == normalizeForCompare(userExe, false)) {
			InstallReceipt receipt;
			receipt.scope = InstallScope::User;
			receipt.modifyPath = false;
			receipt.appDir = std::filesystem::path{userApp};
			receipt.binDir = std::filesystem::path{userBin};
			receipt.symlinkPath = std::filesystem::path{joinPosixStyle(env.home, ".local/bin/rightstamp")};
			receipt.receiptPath = receipt.appDir / "install.toml";
			return receipt;
		}
	}

	if (normalizedExe == "/Library/Application Support/Itergen Systems/Rightstamp/bin/rightstamp") {
		InstallReceipt receipt;
		receipt.scope = InstallScope::System;
		receipt.modifyPath = false;
		receipt.appDir = "/Library/Application Support/Itergen Systems/Rightstamp";
		receipt.binDir = "/Library/Application Support/Itergen Systems/Rightstamp/bin";
		receipt.symlinkPath = "/usr/local/bin/rightstamp";
		receipt.receiptPath = receipt.appDir / "install.toml";
		return receipt;
	}
	return std::nullopt;
}

std::optional<InstallReceipt> inferWindowsStandaloneReceipt(
    std::string_view normalizedExe, const PathEnvironment& env) {
	if (!env.localAppData.empty()) {
		const std::string userApp = joinPosixStyle(env.localAppData, "Programs/Itergen Systems/Rightstamp");
		const std::string userBin = joinPosixStyle(userApp, "bin");
		const std::string userExe = joinPosixStyle(userBin, "rightstamp.exe");
		if (normalizedExe == normalizeForCompare(userExe, true)) {
			InstallReceipt receipt;
			receipt.scope = InstallScope::User;
			receipt.modifyPath = true;
			receipt.appDir = std::filesystem::path{userApp}.make_preferred();
			receipt.binDir = std::filesystem::path{userBin}.make_preferred();
			receipt.receiptPath = receipt.appDir / "install.toml";
			return receipt;
		}
	}

	const std::string progFiles = !env.programFiles.empty() ? env.programFiles : std::string{"C:/Program Files"};
	const std::string sysApp = joinPosixStyle(progFiles, "Itergen Systems/Rightstamp");
	const std::string sysBin = joinPosixStyle(sysApp, "bin");
	const std::string sysExe = joinPosixStyle(sysBin, "rightstamp.exe");
	if (normalizedExe == normalizeForCompare(sysExe, true)) {
		InstallReceipt receipt;
		receipt.scope = InstallScope::System;
		receipt.modifyPath = true;
		receipt.appDir = std::filesystem::path{sysApp}.make_preferred();
		receipt.binDir = std::filesystem::path{sysBin}.make_preferred();
		receipt.receiptPath = receipt.appDir / "install.toml";
		return receipt;
	}
	return std::nullopt;
}

std::optional<InstallReceipt> inferStandaloneReceiptFromPath(
    const std::filesystem::path& executablePath, const PathEnvironment& env, HostPlatform platform) {
	const bool caseInsensitive = (platform == HostPlatform::Windows);
	const std::string normalizedExe = normalizeForCompare(executablePath.generic_string(), caseInsensitive);

	switch (platform) {
		case HostPlatform::Linux:
			return inferLinuxStandaloneReceipt(normalizedExe, env);
		case HostPlatform::MacOS:
			return inferMacOsStandaloneReceipt(normalizedExe, env);
		case HostPlatform::Windows:
			return inferWindowsStandaloneReceipt(normalizedExe, env);
	}
	return std::nullopt;
}

InstallMethod detectPackageManagerFromPath(
    const std::filesystem::path& executablePath, const PathEnvironment& env, HostPlatform platform) {
	const std::string lowered = normalizeForCompare(executablePath.generic_string(), true);

	if (platform == HostPlatform::Windows) {
		if (lowered.find("/scoop/apps/rightstamp/") != std::string::npos ||
		    lowered.find("/scoop/shims/") != std::string::npos) {
			return InstallMethod::Scoop;
		}
		if (lowered.find("/microsoft/winget/packages/itergensystems.rightstamp") != std::string::npos ||
		    lowered.find("/microsoft/winget/links/") != std::string::npos) {
			return InstallMethod::Winget;
		}
		if (lowered.find("/chocolatey/lib/rightstamp/") != std::string::npos ||
		    lowered.find("/chocolatey/bin/") != std::string::npos) {
			return InstallMethod::Chocolatey;
		}
		return InstallMethod::Unknown;
	}

	if (lowered.starts_with("/opt/homebrew/") || lowered.find("/cellar/rightstamp/") != std::string::npos ||
	    lowered.find("/homebrew/opt/rightstamp/") != std::string::npos ||
	    lowered.starts_with("/home/linuxbrew/.linuxbrew/")) {
		return InstallMethod::Homebrew;
	}

	if (platform == HostPlatform::Linux && lowered == "/usr/bin/rightstamp") {
		return env.hasAptSourceList ? InstallMethod::Apt : InstallMethod::SystemPackage;
	}

	return InstallMethod::Unknown;
}

} // namespace

util::Result<std::filesystem::path, std::string> currentExecutablePath() {
#ifdef _WIN32
	std::vector<wchar_t> buffer(512U, L'\0');
	while (true) {
		const DWORD copied = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
		if (copied == 0) {
			return util::Result<std::filesystem::path, std::string>::err(
			    "failed to determine running executable path (Win32 error " + std::to_string(GetLastError()) + ")");
		}
		if (copied < buffer.size() - 1U) {
			std::filesystem::path raw{std::wstring{buffer.data(), static_cast<std::size_t>(copied)}};
			std::error_code ec;
			auto resolved = std::filesystem::weakly_canonical(raw, ec);
			return util::Result<std::filesystem::path, std::string>::ok(ec ? raw : resolved);
		}
		if (buffer.size() >= 32768U) {
			return util::Result<std::filesystem::path, std::string>::err(
			    "running executable path exceeds maximum length");
		}
		buffer.resize(buffer.size() * 2U, L'\0');
	}
#elif defined(__APPLE__)
	std::uint32_t size = 0;
	(void)_NSGetExecutablePath(nullptr, &size);
	if (size == 0) {
		return util::Result<std::filesystem::path, std::string>::err("failed to determine running executable path");
	}
	std::string buffer(size, '\0');
	if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
		return util::Result<std::filesystem::path, std::string>::err("failed to read running executable path");
	}
	std::filesystem::path raw{buffer.c_str()};
	std::error_code ec;
	auto resolved = std::filesystem::canonical(raw, ec);
	return util::Result<std::filesystem::path, std::string>::ok(ec ? raw : resolved);
#else
	std::error_code ec;
	auto resolved = std::filesystem::canonical("/proc/self/exe", ec);
	if (ec) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "failed to resolve /proc/self/exe: " + ec.message());
	}
	return util::Result<std::filesystem::path, std::string>::ok(std::move(resolved));
#endif
}

PathEnvironment currentPathEnvironment() {
	PathEnvironment env;
	env.home = readEnvVar("HOME");
	env.xdgDataHome = readEnvVar("XDG_DATA_HOME");
	env.xdgBinHome = readEnvVar("XDG_BIN_HOME");
#ifdef _WIN32
	env.localAppData = readKnownFolderUtf8(FOLDERID_LocalAppData);
	if (env.localAppData.empty()) {
		env.localAppData = readEnvVar("LOCALAPPDATA");
	}
	env.programFiles = readKnownFolderUtf8(FOLDERID_ProgramFiles);
	if (env.programFiles.empty()) {
		env.programFiles = readEnvVar("PROGRAMFILES");
	}
#else
	env.localAppData = readEnvVar("LOCALAPPDATA");
	env.programFiles = readEnvVar("PROGRAMFILES");
#endif
#if !defined(_WIN32) && !defined(__APPLE__)
	std::error_code ec;
	env.hasAptSourceList = std::filesystem::exists("/etc/apt/sources.list.d/itergen-systems.list", ec) && !ec;
#endif
	return env;
}

util::Result<InstallReceipt, std::string> parseInstallReceipt(
    std::string_view tomlContent, const std::filesystem::path& receiptPath) {
	toml::table root;
	try {
		root = toml::parse(tomlContent);
	} catch (const toml::parse_error& err) {
		return util::Result<InstallReceipt, std::string>::err(
		    "failed to parse install receipt '" + receiptPath.string() + "': " + std::string{err.description()});
	}

	const auto* methodNode = root.get_as<std::string>("install_method");
	if (methodNode == nullptr || methodNode->get() != "standalone") {
		return util::Result<InstallReceipt, std::string>::err(
		    "install receipt '" + receiptPath.string() + "' does not describe a standalone installation");
	}

	const auto* scopeNode = root.get_as<std::string>("scope");
	if (scopeNode == nullptr) {
		return util::Result<InstallReceipt, std::string>::err(
		    "install receipt '" + receiptPath.string() + "' is missing 'scope'");
	}
	const auto parsedScope = parseScope(scopeNode->get());
	if (!parsedScope.has_value()) {
		return util::Result<InstallReceipt, std::string>::err(
		    "install receipt '" + receiptPath.string() + "' has invalid scope '" + scopeNode->get() + "'");
	}

	const auto* binDirNode = root.get_as<std::string>("bin_dir");
	if (binDirNode == nullptr || binDirNode->get().empty()) {
		return util::Result<InstallReceipt, std::string>::err(
		    "install receipt '" + receiptPath.string() + "' is missing 'bin_dir'");
	}

	InstallReceipt receipt;
	if (const auto* schemaNode = root.get_as<std::int64_t>("schema_version"); schemaNode != nullptr) {
		if (schemaNode->get() != 1) {
			return util::Result<InstallReceipt, std::string>::err("install receipt '" + receiptPath.string() +
			    "' has unsupported schema_version " + std::to_string(schemaNode->get()));
		}
		receipt.schemaVersion = 1;
	} else if (root.contains("schema_version")) {
		return util::Result<InstallReceipt, std::string>::err(
		    "install receipt '" + receiptPath.string() + "' has invalid 'schema_version'");
	}
	receipt.scope = *parsedScope;
	if (const auto* modifyPathNode = root.get_as<bool>("modify_path"); modifyPathNode != nullptr) {
		receipt.modifyPath = modifyPathNode->get();
	}
	receipt.binDir = std::filesystem::path{binDirNode->get()};
	if (const auto* appDirNode = root.get_as<std::string>("app_dir");
	    appDirNode != nullptr && !appDirNode->get().empty()) {
		receipt.appDir = std::filesystem::path{appDirNode->get()};
	} else if (receipt.scope != InstallScope::Custom && receiptPath.filename() == "install.toml") {
		receipt.appDir = receiptPath.parent_path();
	}
	if (const auto* symlinkNode = root.get_as<std::string>("symlink_path");
	    symlinkNode != nullptr && !symlinkNode->get().empty()) {
		receipt.symlinkPath = std::filesystem::path{symlinkNode->get()};
	}
	receipt.receiptPath = receiptPath;
	return util::Result<InstallReceipt, std::string>::ok(std::move(receipt));
}

std::optional<std::string> validateCustomReceipt(const InstallReceipt& receipt,
    const std::vector<std::string>& exeDirComponents, const std::vector<std::string>& receiptComponents,
    HostPlatform platform) {
	if (!receipt.appDir.empty()) {
		return "custom install receipt must not specify 'app_dir'";
	}
	if (receipt.symlinkPath.has_value() && !receipt.symlinkPath->empty()) {
		return "custom install receipt must not specify 'symlink_path'";
	}
	if (receipt.modifyPath) {
		return "custom install receipt must not set 'modify_path = true'";
	}
	const auto expectedReceipt = appendComponent(exeDirComponents, ".rightstamp-install.toml", platform);
	if (receiptComponents != expectedReceipt) {
		return "custom install receipt path ('" + receipt.receiptPath.string() +
		    "') does not match executable directory";
	}
	return std::nullopt;
}

std::optional<std::string> validateVendorSymlinkPath(
    const InstallReceipt& receipt, const PathEnvironment& env, HostPlatform platform) {
	if (!receipt.symlinkPath.has_value() || receipt.symlinkPath->empty()) {
		return std::nullopt;
	}
	if (platform == HostPlatform::Windows) {
		return "Windows install receipt must not specify 'symlink_path'";
	}
	const auto symlinkComponents = splitNormalizedComponents(receipt.symlinkPath->generic_string(), platform);
	if (!symlinkComponents.has_value()) {
		return "install receipt 'symlink_path' ('" + receipt.symlinkPath->string() + "') is not a valid absolute path";
	}
	if (receipt.scope == InstallScope::System) {
		const auto expectedSysSymlink = splitNormalizedComponents("/usr/local/bin/rightstamp", platform);
		if (!expectedSysSymlink.has_value() || *symlinkComponents != *expectedSysSymlink) {
			return "system-scoped install receipt 'symlink_path' ('" + receipt.symlinkPath->string() +
			    "') must be '/usr/local/bin/rightstamp'";
		}
		return std::nullopt;
	}
	const auto expectedUserSymlink = canonicalUserSymlinkComponents(env, platform);
	if (!expectedUserSymlink.has_value() || *symlinkComponents != *expectedUserSymlink) {
		return "user-scoped install receipt 'symlink_path' ('" + receipt.symlinkPath->string() +
		    "') does not match the canonical user bin directory";
	}
	return std::nullopt;
}

std::optional<std::string> validateVendorScopeAndAppDir(const InstallReceipt& receipt,
    const std::vector<std::string>& exeDirComponents, const std::vector<std::string>& receiptComponents,
    const PathEnvironment& env, HostPlatform platform) {
	if (exeDirComponents.size() < 2U || exeDirComponents.back() != "bin") {
		return "vendor install executable must reside in a 'bin' subdirectory";
	}
	if (receipt.appDir.empty()) {
		return "vendor install receipt is missing 'app_dir'";
	}
	const auto appDirComponents = splitNormalizedComponents(receipt.appDir.generic_string(), platform);
	if (!appDirComponents.has_value()) {
		return "install receipt 'app_dir' ('" + receipt.appDir.string() + "') is not a valid absolute path";
	}
	if (*appDirComponents != parentComponents(exeDirComponents)) {
		return "install receipt 'app_dir' ('" + receipt.appDir.string() +
		    "') does not match executable parent directory";
	}
	if (!hasVendorAppSuffix(*appDirComponents, platform)) {
		return "install receipt 'app_dir' ('" + receipt.appDir.string() +
		    "') does not end with the expected Rightstamp vendor/app directory";
	}
	const auto expectedVendorReceipt = appendComponent(*appDirComponents, "install.toml", platform);
	if (receiptComponents != expectedVendorReceipt) {
		return "vendor install receipt path ('" + receipt.receiptPath.string() +
		    "') does not match 'app_dir/install.toml'";
	}
	const auto sysAppComponents = canonicalSystemAppComponents(env, platform);
	if (receipt.scope == InstallScope::System) {
		if (!sysAppComponents.has_value() || *appDirComponents != *sysAppComponents) {
			return "system-scoped install receipt 'app_dir' ('" + receipt.appDir.string() +
			    "') does not match the canonical system installation directory";
		}
	} else if (sysAppComponents.has_value() && *appDirComponents == *sysAppComponents) {
		return "user-scoped install receipt cannot point to the canonical system installation directory";
	}
	return std::nullopt;
}

std::optional<std::string> validateInstallReceipt(const InstallReceipt& receipt,
    const std::filesystem::path& executablePath, const PathEnvironment& env, HostPlatform platform) {
	if (receipt.schemaVersion != 1) {
		return "unsupported install receipt schema_version " + std::to_string(receipt.schemaVersion);
	}

	const auto exeComponents = splitNormalizedComponents(executablePath.generic_string(), platform);
	if (!exeComponents.has_value() || exeComponents->size() < 2U) {
		return "running executable path '" + executablePath.string() + "' is not a valid absolute path";
	}
	if (exeComponents->back() != expectedExeNameForPlatform(platform)) {
		return "running executable '" + executablePath.string() + "' does not match expected binary name '" +
		    std::string{expectedExeNameForPlatform(platform)} + "'";
	}

	const auto exeDirComponents = parentComponents(*exeComponents);
	const auto binDirComponents = splitNormalizedComponents(receipt.binDir.generic_string(), platform);
	if (!binDirComponents.has_value()) {
		return "install receipt 'bin_dir' ('" + receipt.binDir.string() + "') is not a valid absolute path";
	}
	if (*binDirComponents != exeDirComponents) {
		return "install receipt 'bin_dir' ('" + receipt.binDir.string() + "') does not match executable directory ('" +
		    executablePath.parent_path().string() + "')";
	}

	const auto receiptComponents = splitNormalizedComponents(receipt.receiptPath.generic_string(), platform);
	if (!receiptComponents.has_value()) {
		return "install receipt path ('" + receipt.receiptPath.string() + "') is not a valid absolute path";
	}

	if (receipt.scope == InstallScope::Custom) {
		return validateCustomReceipt(receipt, exeDirComponents, *receiptComponents, platform);
	}
	if (auto err = validateVendorScopeAndAppDir(receipt, exeDirComponents, *receiptComponents, env, platform);
	    err.has_value()) {
		return err;
	}
	return validateVendorSymlinkPath(receipt, env, platform);
}

namespace detail {

bool isSymlinkOrReparsePoint(const std::filesystem::path& path) noexcept {
	if (path.empty()) {
		return false;
	}
#ifdef _WIN32
	const std::wstring pathWide = path.wstring();
	const HandleGuard handle{CreateFileW(pathWide.c_str(), FILE_READ_ATTRIBUTES, shareAll, nullptr, OPEN_EXISTING,
	    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
	if (handle.isValid()) {
		FILE_ATTRIBUTE_TAG_INFO tagInfo{};
		if (GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &tagInfo, sizeof(tagInfo)) != FALSE) {
			return isNameSurrogateReparsePoint(tagInfo);
		}
		return false;
	}
	const DWORD err = GetLastError();
	if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
		return false;
	}
	const DWORD attrs = GetFileAttributesW(pathWide.c_str());
	return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0UL;
#else
	struct stat st{};
	if (::lstat(path.c_str(), &st) != 0) {
		return false;
	}
	return S_ISLNK(st.st_mode);
#endif
}

} // namespace detail

std::string serializeInstallReceipt(const InstallReceipt& receipt) {
	std::ostringstream out;
	out << "schema_version = " << receipt.schemaVersion << "\n";
	out << "install_method = \"standalone\"\n";
	out << "scope = \"" << scopeToString(receipt.scope) << "\"\n";
	out << "modify_path = " << (receipt.modifyPath ? "true" : "false") << "\n";
	if (!receipt.appDir.empty()) {
		out << "app_dir = \"" << escapeTomlBasicString(receipt.appDir.string()) << "\"\n";
	}
	out << "bin_dir = \"" << escapeTomlBasicString(receipt.binDir.string()) << "\"\n";
	if (receipt.symlinkPath.has_value() && !receipt.symlinkPath->empty()) {
		out << "symlink_path = \"" << escapeTomlBasicString(receipt.symlinkPath->string()) << "\"\n";
	}
	return out.str();
}

InstallInspection inspectInstallation(
    const std::filesystem::path& executablePath, const PathEnvironment& env, HostPlatform platform) {
	InstallInspection inspection;
	inspection.platform = platform;
	inspection.executablePath = executablePath;
	inspection.pathEnv = env;

	const std::filesystem::path exeDir = executablePath.parent_path();
	const std::filesystem::path vendorReceipt = exeDir.parent_path() / "install.toml";
	const std::filesystem::path customReceipt = exeDir / ".rightstamp-install.toml";

	for (const std::filesystem::path& candidate : {vendorReceipt, customReceipt}) {
		const ReceiptProbeResult probe = readRegularFileNoFollow(candidate);
		if (probe.status == ReceiptProbeStatus::NotFound) {
			continue;
		}
		if (probe.status == ReceiptProbeStatus::Error) {
			inspection.receiptError = probe.error;
			return inspection;
		}

		auto parsed = parseInstallReceipt(probe.content, candidate);
		if (!parsed.hasValue()) {
			inspection.receiptError = std::move(parsed).error();
			return inspection;
		}

		if (auto validationErr = validateInstallReceipt(parsed.value(), executablePath, env, platform);
		    validationErr.has_value()) {
			inspection.receiptError = std::move(*validationErr);
			return inspection;
		}

		const InstallReceipt& receipt = parsed.value();
		if (platform == currentHostPlatform()) {
			if (detail::isSymlinkOrReparsePoint(receipt.binDir)) {
				inspection.receiptError =
				    "install directory '" + receipt.binDir.string() + "' must not be a symbolic link or reparse point";
				return inspection;
			}
			if (!receipt.appDir.empty() && detail::isSymlinkOrReparsePoint(receipt.appDir)) {
				inspection.receiptError =
				    "install directory '" + receipt.appDir.string() + "' must not be a symbolic link or reparse point";
				return inspection;
			}
		}

		inspection.method = InstallMethod::Standalone;
		inspection.receipt = std::move(parsed).value();
		inspection.inferredFromPath = false;
		return inspection;
	}

	if (auto inferred = inferStandaloneReceiptFromPath(executablePath, env, platform); inferred.has_value()) {
		inspection.method = InstallMethod::Standalone;
		inspection.receipt = std::move(*inferred);
		inspection.inferredFromPath = true;
		return inspection;
	}

	inspection.method = detectPackageManagerFromPath(executablePath, env, platform);
	return inspection;
}

std::string_view installMethodName(InstallMethod method) noexcept {
	switch (method) {
		case InstallMethod::Standalone:
			return "standalone installer";
		case InstallMethod::Homebrew:
			return "Homebrew";
		case InstallMethod::Scoop:
			return "Scoop";
		case InstallMethod::Apt:
			return "APT";
		case InstallMethod::SystemPackage:
			return "the system package manager";
		case InstallMethod::Winget:
			return "Winget";
		case InstallMethod::Chocolatey:
			return "Chocolatey";
		case InstallMethod::Unknown:
			return "an unmanaged location";
	}
	return "an unmanaged location";
}

std::string packageManagerUpgradeHint(InstallMethod method) {
	switch (method) {
		case InstallMethod::Homebrew:
			return "brew upgrade rightstamp";
		case InstallMethod::Scoop:
			return "scoop update rightstamp";
		case InstallMethod::Apt:
			return "sudo apt update && sudo apt upgrade rightstamp";
		case InstallMethod::SystemPackage:
			return "your system package manager (e.g. 'sudo apt update && sudo apt upgrade rightstamp' or 'sudo dnf "
			       "upgrade rightstamp')";
		case InstallMethod::Winget:
			return "winget upgrade ItergenSystems.Rightstamp";
		case InstallMethod::Chocolatey:
			return "choco upgrade rightstamp";
		case InstallMethod::Standalone:
			return "rightstamp self update";
		case InstallMethod::Unknown:
			return {};
	}
	return {};
}

std::string packageManagerUninstallHint(InstallMethod method) {
	switch (method) {
		case InstallMethod::Homebrew:
			return "brew uninstall rightstamp";
		case InstallMethod::Scoop:
			return "scoop uninstall rightstamp";
		case InstallMethod::Apt:
			return "sudo apt remove rightstamp";
		case InstallMethod::SystemPackage:
			return "your system package manager (e.g. 'sudo apt remove rightstamp' or 'sudo dnf remove rightstamp')";
		case InstallMethod::Winget:
			return "winget uninstall ItergenSystems.Rightstamp";
		case InstallMethod::Chocolatey:
			return "choco uninstall rightstamp";
		case InstallMethod::Standalone:
			return "rightstamp self uninstall";
		case InstallMethod::Unknown:
			return {};
	}
	return {};
}

} // namespace rightstamp::self
