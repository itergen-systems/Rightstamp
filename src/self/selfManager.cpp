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

#include "self/selfManager.hpp"

#include "util/processRunner.hpp"
#include "util/semver.hpp"
#include "util/sha256.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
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
#include <bcrypt.h>
#include <io.h>
#include <sddl.h>
// clang-format on
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/random.h>
#endif
#endif

namespace rightstamp::self {

namespace {

constexpr std::string_view kReleaseRepo = "itergen-systems/Rightstamp";
constexpr std::size_t kRandomTokenBytes = 16U;
constexpr int kMaxDirCreateAttempts = 64;
constexpr std::string_view kWindowsAdminOnlySddl = "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";

std::string trimWhitespace(std::string_view text) {
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
		text.remove_prefix(1);
	}
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
		text.remove_suffix(1);
	}
	return std::string{text};
}

std::string toLowerAscii(std::string_view text) {
	std::string out;
	out.reserve(text.size());
	for (const char ch : text) {
		out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
	}
	return out;
}

std::string trimTrailingSeparators(std::string_view raw) {
	while (!raw.empty() && (raw.back() == '\\' || raw.back() == '/')) {
		raw.remove_suffix(1);
	}
	return std::string{raw};
}

bool isHex64(std::string_view digest) {
	if (digest.size() != 64U) {
		return false;
	}
	return std::ranges::all_of(digest, [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)) != 0; });
}

std::string bytesToHex(const std::array<std::uint8_t, kRandomTokenBytes>& bytes) {
	constexpr std::string_view hex = "0123456789abcdef";
	std::string out;
	out.reserve(bytes.size() * 2U);
	for (const std::uint8_t b : bytes) {
		out.push_back(hex[static_cast<std::size_t>((b >> 4U) & 0xFU)]);
		out.push_back(hex[static_cast<std::size_t>(b & 0xFU)]);
	}
	return out;
}

#ifdef _WIN32
constexpr std::size_t kMaxStatusPipeBytes = 16384U;

std::wstring utf8ToWide(std::string_view utf8) {
	if (utf8.empty()) {
		return {};
	}
	const int wideLen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
	if (wideLen <= 0) {
		return {};
	}
	std::wstring wide(static_cast<std::size_t>(wideLen), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), wideLen);
	return wide;
}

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

class HandleGuard {
  public:
	explicit HandleGuard(HANDLE raw = INVALID_HANDLE_VALUE) noexcept : handle(raw) {}

	~HandleGuard() {
		reset();
	}

	HandleGuard(const HandleGuard&) = delete;
	HandleGuard& operator=(const HandleGuard&) = delete;
	HandleGuard(HandleGuard&& other) noexcept : handle(std::exchange(other.handle, INVALID_HANDLE_VALUE)) {}
	HandleGuard& operator=(HandleGuard&& other) noexcept {
		if (this != &other) {
			reset(std::exchange(other.handle, INVALID_HANDLE_VALUE));
		}
		return *this;
	}

	void reset(HANDLE replacement = INVALID_HANDLE_VALUE) noexcept {
		if (isValid()) {
			(void)CloseHandle(handle);
		}
		handle = replacement;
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

class LocalFreeGuard {
  public:
	explicit LocalFreeGuard(HLOCAL raw = nullptr) noexcept : ptr(raw) {}

	~LocalFreeGuard() {
		if (ptr != nullptr) {
			(void)LocalFree(ptr);
		}
	}

	LocalFreeGuard(const LocalFreeGuard&) = delete;
	LocalFreeGuard& operator=(const LocalFreeGuard&) = delete;
	LocalFreeGuard(LocalFreeGuard&&) = delete;
	LocalFreeGuard& operator=(LocalFreeGuard&&) = delete;

	[[nodiscard]] HLOCAL get() const noexcept {
		return ptr;
	}

  private:
	HLOCAL ptr = nullptr;
};

class RegKeyGuard {
  public:
	explicit RegKeyGuard(HKEY raw = nullptr) noexcept : key(raw) {}

	~RegKeyGuard() {
		if (key != nullptr) {
			(void)RegCloseKey(key);
		}
	}

	RegKeyGuard(const RegKeyGuard&) = delete;
	RegKeyGuard& operator=(const RegKeyGuard&) = delete;
	RegKeyGuard(RegKeyGuard&&) = delete;
	RegKeyGuard& operator=(RegKeyGuard&&) = delete;

	[[nodiscard]] HKEY get() const noexcept {
		return key;
	}

  private:
	HKEY key = nullptr;
};
#endif

std::string readEnvString(const char* name) {
#ifdef _WIN32
	const std::wstring wideName = utf8ToWide(name);
	if (wideName.empty()) {
		return {};
	}
	const DWORD needed = GetEnvironmentVariableW(wideName.c_str(), nullptr, 0);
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

util::Result<std::string, std::string> randomHexToken() {
	std::array<std::uint8_t, kRandomTokenBytes> bytes{};
#ifdef _WIN32
	const NTSTATUS status =
	    BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	if (status < 0) {
		return util::Result<std::string, std::string>::err("failed to generate cryptographic random bytes (NTSTATUS " +
		    std::to_string(static_cast<long>(status)) + ")");
	}
#elif defined(__APPLE__)
	::arc4random_buf(bytes.data(), bytes.size());
#else
	std::span<std::uint8_t> remaining{bytes};
#ifdef __linux__
	while (!remaining.empty()) {
		const ssize_t got = ::getrandom(remaining.data(), remaining.size(), 0);
		if (got > 0) {
			remaining = remaining.subspan(static_cast<std::size_t>(got));
			continue;
		}
		if (got < 0 && errno == EINTR) {
			continue;
		}
		break;
	}
	if (remaining.empty()) {
		return util::Result<std::string, std::string>::ok(bytesToHex(bytes));
	}
#endif
	const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		const int err = errno;
		return util::Result<std::string, std::string>::err(
		    std::string{"failed to open /dev/urandom: "} + std::strerror(err));
	}
	while (!remaining.empty()) {
		const ssize_t got = ::read(fd, remaining.data(), remaining.size());
		if (got > 0) {
			remaining = remaining.subspan(static_cast<std::size_t>(got));
			continue;
		}
		if (got < 0 && errno == EINTR) {
			continue;
		}
		const int err = errno;
		(void)::close(fd);
		return util::Result<std::string, std::string>::err(
		    std::string{"failed to read /dev/urandom: "} + std::strerror(err));
	}
	(void)::close(fd);
#endif
	return util::Result<std::string, std::string>::ok(bytesToHex(bytes));
}

class TempDirGuard {
  public:
	explicit TempDirGuard(std::filesystem::path dir) : dirPath(std::move(dir)) {}

	~TempDirGuard() {
		if (!dirPath.empty()) {
			std::error_code ec;
			std::filesystem::remove_all(dirPath, ec);
		}
	}

	TempDirGuard(const TempDirGuard&) = delete;
	TempDirGuard& operator=(const TempDirGuard&) = delete;
	TempDirGuard(TempDirGuard&&) = delete;
	TempDirGuard& operator=(TempDirGuard&&) = delete;

	[[nodiscard]] const std::filesystem::path& path() const noexcept {
		return dirPath;
	}

  private:
	std::filesystem::path dirPath;
};

util::Result<std::string, std::string> readTextFile(const std::filesystem::path& path) {
	std::ifstream stream(path, std::ios::binary);
	if (!stream.is_open()) {
		return util::Result<std::string, std::string>::err("failed to open file '" + path.string() + "'");
	}
	std::ostringstream buffer;
	buffer << stream.rdbuf();
	if (stream.bad()) {
		return util::Result<std::string, std::string>::err("failed to read file '" + path.string() + "'");
	}
	return util::Result<std::string, std::string>::ok(buffer.str());
}

util::Result<void, std::string> writeTextFile(const std::filesystem::path& path, std::string_view content) {
	if (detail::isSymlinkOrReparsePoint(path)) {
		return util::Result<void, std::string>::err("refusing to write through symbolic link '" + path.string() + "'");
	}
	std::error_code ec;
	if (path.has_parent_path()) {
		if (detail::isSymlinkOrReparsePoint(path.parent_path())) {
			return util::Result<void, std::string>::err(
			    "refusing to write into symbolic link directory '" + path.parent_path().string() + "'");
		}
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to create directory for '" + path.string() + "': " + ec.message());
		}
	}
	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	if (!stream.is_open()) {
		return util::Result<void, std::string>::err("failed to write file '" + path.string() + "'");
	}
	stream.write(content.data(), static_cast<std::streamsize>(content.size()));
	if (!stream.good()) {
		return util::Result<void, std::string>::err("failed to flush file '" + path.string() + "'");
	}
	return util::Result<void, std::string>::ok();
}

std::string summarizeProcessFailure(std::string_view action, const util::ProcessOutput& output) {
	const std::string errText = trimWhitespace(output.stderrData);
	if (!errText.empty()) {
		return std::string{action} + " failed (exit " + std::to_string(output.exitCode) + "): " + errText;
	}
	return std::string{action} + " failed with exit code " + std::to_string(output.exitCode);
}

void appendVerbosityFlag(std::vector<std::string>& args, cli::Verbosity verbosity) {
	if (verbosity == cli::Verbosity::Quiet) {
		args.emplace_back("-q");
	} else if (verbosity == cli::Verbosity::Verbose) {
		args.emplace_back("-v");
	}
}

bool pathsReferToSameTarget(const std::filesystem::path& lhs, const std::filesystem::path& rhs) {
	std::error_code ec1;
	std::error_code ec2;
	const std::filesystem::path canonLhs = std::filesystem::weakly_canonical(lhs, ec1);
	const std::filesystem::path canonRhs = std::filesystem::weakly_canonical(rhs, ec2);
	if (!ec1 && !ec2) {
		return canonLhs == canonRhs;
	}
	return lhs.lexically_normal() == rhs.lexically_normal();
}

#ifndef _WIN32
bool symlinkPointsToTarget(const std::filesystem::path& symlinkPath, const std::filesystem::path& targetExe) {
	std::error_code ec;
	const std::filesystem::path rawTarget = std::filesystem::read_symlink(symlinkPath, ec);
	if (ec || rawTarget.empty()) {
		return false;
	}
	const std::filesystem::path resolvedTarget =
	    rawTarget.is_relative() ? (symlinkPath.parent_path() / rawTarget) : rawTarget;
	if (resolvedTarget.lexically_normal() == targetExe.lexically_normal()) {
		return true;
	}
	return pathsReferToSameTarget(resolvedTarget, targetExe);
}

util::Result<void, std::string> ensureUnixSymlinkSafe(
    const std::filesystem::path& symlinkPath, const std::filesystem::path& targetExe) {
	const std::filesystem::path symlinkDir = symlinkPath.parent_path();
	if (detail::isSymlinkOrReparsePoint(symlinkDir)) {
		return util::Result<void, std::string>::err(
		    "refusing to manage symlink inside symbolic link directory '" + symlinkDir.string() + "'");
	}
	std::error_code ec;
	std::filesystem::create_directories(symlinkDir, ec);
	if (ec) {
		return util::Result<void, std::string>::err(
		    "failed to create symlink directory '" + symlinkDir.string() + "': " + ec.message());
	}
	const auto status = std::filesystem::symlink_status(symlinkPath, ec);
	if (!ec && status.type() != std::filesystem::file_type::not_found) {
		if (status.type() != std::filesystem::file_type::symlink) {
			return util::Result<void, std::string>::err(
			    "refusing to overwrite non-symlink at '" + symlinkPath.string() + "'");
		}
		if (!symlinkPointsToTarget(symlinkPath, targetExe)) {
			return util::Result<void, std::string>::err(
			    "refusing to overwrite symlink pointing elsewhere at '" + symlinkPath.string() + "'");
		}
		return util::Result<void, std::string>::ok();
	}
	ec.clear();
	std::filesystem::create_symlink(targetExe, symlinkPath, ec);
	if (ec) {
		return util::Result<void, std::string>::err(
		    "failed to create symlink '" + symlinkPath.string() + "': " + ec.message());
	}
	return util::Result<void, std::string>::ok();
}

util::Result<void, std::string> removeMatchingUnixSymlink(
    const std::optional<std::filesystem::path>& symlinkPath, const std::filesystem::path& targetExe) {
	if (!symlinkPath.has_value() || symlinkPath->empty()) {
		return util::Result<void, std::string>::ok();
	}
	if (detail::isSymlinkOrReparsePoint(*symlinkPath) && symlinkPointsToTarget(*symlinkPath, targetExe)) {
		std::error_code ec;
		std::filesystem::remove(*symlinkPath, ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to remove symlink '" + symlinkPath->string() + "': " + ec.message());
		}
	}
	return util::Result<void, std::string>::ok();
}
#endif

util::Result<void, std::string> removeKnownFileNoFollow(
    const std::filesystem::path& filePath, std::string_view label, bool rejectSymlink) {
	if (filePath.empty()) {
		return util::Result<void, std::string>::ok();
	}
	if (detail::isSymlinkOrReparsePoint(filePath)) {
		if (rejectSymlink) {
			return util::Result<void, std::string>::err(
			    "refusing to remove symbolic link " + std::string{label} + " '" + filePath.string() + "'");
		}
		return util::Result<void, std::string>::ok();
	}
	std::error_code ec;
	if (std::filesystem::exists(filePath, ec) && !ec) {
		std::filesystem::remove(filePath, ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to remove " + std::string{label} + " '" + filePath.string() + "': " + ec.message());
		}
	}
	return util::Result<void, std::string>::ok();
}

void removeDirIfEmptyNoFollow(const std::filesystem::path& dir) noexcept {
	if (dir.empty() || detail::isSymlinkOrReparsePoint(dir)) {
		return;
	}
	std::error_code ec;
	if (!std::filesystem::is_directory(dir, ec) || ec) {
		return;
	}
	ec.clear();
	if (std::filesystem::is_empty(dir, ec) && !ec) {
		std::filesystem::remove(dir, ec);
	}
}

#ifdef _WIN32
bool isRunningAsWindowsAdmin() {
	SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
	PSID adminGroup = nullptr;
	if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0,
	        0, &adminGroup) == FALSE) {
		return false;
	}
	BOOL isMember = FALSE;
	const BOOL checked = CheckTokenMembership(nullptr, adminGroup, &isMember);
	FreeSid(adminGroup);
	return checked != FALSE && isMember != FALSE;
}

std::filesystem::path resolvePowerShellExecutable() {
	const std::string systemRoot = readEnvString("SystemRoot");
	if (!systemRoot.empty()) {
		const std::filesystem::path candidate =
		    std::filesystem::path{systemRoot} / "System32" / "WindowsPowerShell" / "v1.0" / "powershell.exe";
		std::error_code ec;
		if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
			return candidate;
		}
	}
	return std::filesystem::path{"powershell.exe"};
}

util::Result<std::filesystem::path, std::string> windowsSystemTempRoot() {
	std::vector<wchar_t> buffer(MAX_PATH, L'\0');
	while (true) {
		const UINT copied = GetWindowsDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
		if (copied == 0U) {
			return util::Result<std::filesystem::path, std::string>::err(
			    "failed to resolve Windows directory (Win32 error " + std::to_string(GetLastError()) + ")");
		}
		if (copied < buffer.size()) {
			const std::filesystem::path winDir{std::wstring{buffer.data(), static_cast<std::size_t>(copied)}};
			const std::filesystem::path tempRoot = winDir / "Temp";
			std::error_code ec;
			if (!std::filesystem::is_directory(tempRoot, ec) || ec) {
				return util::Result<std::filesystem::path, std::string>::err(
				    "Windows system Temp directory does not exist: '" + tempRoot.string() + "'");
			}
			if (detail::isSymlinkOrReparsePoint(tempRoot)) {
				return util::Result<std::filesystem::path, std::string>::err(
				    "Windows system Temp directory must not be a reparse point: '" + tempRoot.string() + "'");
			}
			return util::Result<std::filesystem::path, std::string>::ok(tempRoot);
		}
		if (buffer.size() >= 32768U) {
			return util::Result<std::filesystem::path, std::string>::err("Windows directory path exceeds max length");
		}
		buffer.resize(buffer.size() * 2U, L'\0');
	}
}

util::Result<std::filesystem::path, std::string> createWindowsAdminOnlyDirectory(
    const std::filesystem::path& parentRoot, std::string_view prefix) {
	std::error_code ec;
	if (!std::filesystem::is_directory(parentRoot, ec) || ec) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "staging parent directory does not exist: '" + parentRoot.string() + "'");
	}
	if (detail::isSymlinkOrReparsePoint(parentRoot)) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "staging parent directory must not be a symbolic link or reparse point: '" + parentRoot.string() + "'");
	}

	const std::wstring sddlWide = utf8ToWide(kWindowsAdminOnlySddl);
	PSECURITY_DESCRIPTOR rawSd = nullptr;
	if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddlWide.c_str(), SDDL_REVISION_1, &rawSd, nullptr) ==
	        FALSE ||
	    rawSd == nullptr) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "failed to construct protected DACL (Win32 error " + std::to_string(GetLastError()) + ")");
	}
	const LocalFreeGuard sdGuard{rawSd};

	SECURITY_ATTRIBUTES sa{};
	sa.nLength = sizeof(SECURITY_ATTRIBUTES);
	sa.lpSecurityDescriptor = rawSd;
	sa.bInheritHandle = FALSE;

	for (int attempt = 0; attempt < kMaxDirCreateAttempts; ++attempt) {
		auto tokenRes = randomHexToken();
		if (!tokenRes) {
			return util::Result<std::filesystem::path, std::string>::err(tokenRes.error());
		}
		const std::filesystem::path candidate = parentRoot / (std::string{prefix} + tokenRes.value());
		const std::wstring candidateWide = candidate.wstring();
		if (CreateDirectoryW(candidateWide.c_str(), &sa) != FALSE) {
			return util::Result<std::filesystem::path, std::string>::ok(candidate);
		}
		const DWORD err = GetLastError();
		if (err == ERROR_ALREADY_EXISTS) {
			continue;
		}
		return util::Result<std::filesystem::path, std::string>::err("failed to create restricted staging directory '" +
		    candidate.string() + "' (Win32 error " + std::to_string(err) + ")");
	}

	return util::Result<std::filesystem::path, std::string>::err(
	    "failed to create unique restricted staging directory after repeated collisions");
}

class ElevatedStatusPipeServer {
  public:
	ElevatedStatusPipeServer() = default;

	~ElevatedStatusPipeServer() {
		(void)stopAndCollect();
	}

	ElevatedStatusPipeServer(const ElevatedStatusPipeServer&) = delete;
	ElevatedStatusPipeServer& operator=(const ElevatedStatusPipeServer&) = delete;
	ElevatedStatusPipeServer(ElevatedStatusPipeServer&&) = delete;
	ElevatedStatusPipeServer& operator=(ElevatedStatusPipeServer&&) = delete;

	[[nodiscard]] util::Result<void, std::string> start() {
		auto tokenRes = randomHexToken();
		if (!tokenRes) {
			return util::Result<void, std::string>::err(tokenRes.error());
		}
		pipeToken = std::move(tokenRes).value();
		const std::wstring pipeName = utf8ToWide(R"(\\.\pipe\rightstamp-elev-)" + pipeToken);

		pipeHandle.reset(CreateNamedPipeW(pipeName.c_str(),
		    PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
		    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1U, 0U,
		    static_cast<DWORD>(kMaxStatusPipeBytes), 0U, nullptr));
		if (!pipeHandle.isValid()) {
			return util::Result<void, std::string>::err(
			    "failed to create status named pipe (Win32 error " + std::to_string(GetLastError()) + ")");
		}

		stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
		if (!stopEvent.isValid()) {
			return util::Result<void, std::string>::err(
			    "failed to create pipe stop event (Win32 error " + std::to_string(GetLastError()) + ")");
		}

		ovEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
		if (!ovEvent.isValid()) {
			return util::Result<void, std::string>::err(
			    "failed to create pipe I/O event (Win32 error " + std::to_string(GetLastError()) + ")");
		}

		readerThread = std::thread([this]() { readLoop(); });
		return util::Result<void, std::string>::ok();
	}

	[[nodiscard]] const std::string& token() const noexcept {
		return pipeToken;
	}

	[[nodiscard]] std::string stopAndCollect() {
		if (stopEvent.isValid()) {
			(void)SetEvent(stopEvent.get());
		}
		if (readerThread.joinable()) {
			readerThread.join();
		}
		pipeHandle.reset();
		ovEvent.reset();
		stopEvent.reset();
		return trimWhitespace(received);
	}

  private:
	bool waitForOverlapped(OVERLAPPED& ov, DWORD& transferred) {
		std::array<HANDLE, 2> waits{stopEvent.get(), ovEvent.get()};
		const DWORD waitRes = WaitForMultipleObjects(static_cast<DWORD>(waits.size()), waits.data(), FALSE, INFINITE);
		if (waitRes == WAIT_OBJECT_0) {
			(void)CancelIoEx(pipeHandle.get(), &ov);
			(void)GetOverlappedResult(pipeHandle.get(), &ov, &transferred, TRUE);
			return false;
		}
		if (waitRes != WAIT_OBJECT_0 + 1U) {
			return false;
		}
		return GetOverlappedResult(pipeHandle.get(), &ov, &transferred, FALSE) != FALSE;
	}

	bool waitForClientConnect() {
		OVERLAPPED connectOv{};
		connectOv.hEvent = ovEvent.get();
		(void)ResetEvent(ovEvent.get());
		if (ConnectNamedPipe(pipeHandle.get(), &connectOv) != FALSE) {
			return true;
		}
		const DWORD err = GetLastError();
		if (err == ERROR_PIPE_CONNECTED) {
			return true;
		}
		if (err != ERROR_IO_PENDING) {
			return false;
		}
		DWORD dummy = 0U;
		return waitForOverlapped(connectOv, dummy);
	}

	void readLoop() {
		if (!waitForClientConnect()) {
			return;
		}

		std::array<char, 4096U> chunk{};
		while (received.size() < kMaxStatusPipeBytes) {
			OVERLAPPED readOv{};
			readOv.hEvent = ovEvent.get();
			(void)ResetEvent(ovEvent.get());

			const std::size_t remaining = kMaxStatusPipeBytes - received.size();
			const auto toRead = static_cast<DWORD>(std::min(remaining, chunk.size()));
			DWORD bytesRead = 0U;
			const BOOL ok = ReadFile(pipeHandle.get(), chunk.data(), toRead, &bytesRead, &readOv);
			if (ok == FALSE) {
				if (GetLastError() != ERROR_IO_PENDING || !waitForOverlapped(readOv, bytesRead)) {
					break;
				}
			}
			if (bytesRead == 0U) {
				break;
			}
			received.append(chunk.data(), static_cast<std::size_t>(bytesRead));
		}
	}

	std::string pipeToken;
	std::string received;
	HandleGuard pipeHandle;
	HandleGuard stopEvent;
	HandleGuard ovEvent;
	std::thread readerThread;
};

void sendElevatedStatusMessage(std::string_view token, std::string_view message) {
	if (!detail::isValidStatusPipeToken(token) || message.empty()) {
		return;
	}
	const std::wstring pipeName = utf8ToWide(R"(\\.\pipe\rightstamp-elev-)" + std::string{token});
	const HandleGuard client{CreateFileW(pipeName.c_str(), GENERIC_WRITE, 0U, nullptr, OPEN_EXISTING,
	    SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr)};
	if (!client.isValid()) {
		return;
	}
	const std::size_t toSend = std::min(message.size(), kMaxStatusPipeBytes);
	DWORD written = 0U;
	(void)WriteFile(client.get(), message.data(), static_cast<DWORD>(toSend), &written, nullptr);
}

void removeBinDirFromWindowsRegistryPath(const std::filesystem::path& binDir, InstallScope scope) {
	const HKEY rootKey = (scope == InstallScope::System) ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
	const wchar_t* subKey = (scope == InstallScope::System)
	    ? L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment"
	    : L"Environment";

	HKEY rawKey = nullptr;
	if (RegOpenKeyExW(rootKey, subKey, 0U, KEY_QUERY_VALUE | KEY_SET_VALUE, &rawKey) != ERROR_SUCCESS ||
	    rawKey == nullptr) {
		return;
	}
	const RegKeyGuard keyGuard{rawKey};

	DWORD valueType = 0U;
	DWORD byteSize = 0U;
	if (RegQueryValueExW(keyGuard.get(), L"Path", nullptr, &valueType, nullptr, &byteSize) != ERROR_SUCCESS) {
		return;
	}
	if ((valueType != REG_SZ && valueType != REG_EXPAND_SZ) || byteSize < sizeof(wchar_t)) {
		return;
	}

	std::vector<BYTE> buffer(static_cast<std::size_t>(byteSize), 0U);
	if (RegQueryValueExW(keyGuard.get(), L"Path", nullptr, &valueType, buffer.data(), &byteSize) != ERROR_SUCCESS) {
		return;
	}

	const std::size_t wcharCount = static_cast<std::size_t>(byteSize) / sizeof(wchar_t);
	std::wstring currentWide(wcharCount, L'\0');
	std::memcpy(currentWide.data(), buffer.data(), wcharCount * sizeof(wchar_t));
	while (!currentWide.empty() && currentWide.back() == L'\0') {
		currentWide.pop_back();
	}

	const auto updatedUtf8 = detail::removeWindowsPathEntry(wideToUtf8(currentWide), binDir.string());
	if (!updatedUtf8.has_value()) {
		return;
	}

	std::wstring updatedWide = utf8ToWide(*updatedUtf8);
	updatedWide.push_back(L'\0');
	const std::size_t writeBytes = updatedWide.size() * sizeof(wchar_t);
	std::vector<BYTE> outBuffer(writeBytes, 0U);
	std::memcpy(outBuffer.data(), updatedWide.data(), writeBytes);

	if (RegSetValueExW(keyGuard.get(), L"Path", 0U, valueType, outBuffer.data(), static_cast<DWORD>(writeBytes)) ==
	    ERROR_SUCCESS) {
		DWORD_PTR broadcastResult = 0U;
		const wchar_t* envName = L"Environment";
		(void)SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0U, std::bit_cast<LPARAM>(envName),
		    SMTO_ABORTIFHUNG, 2000U, &broadcastResult);
	}
}

void waitForProcessExit(std::uint32_t pid) noexcept {
	if (pid == 0U) {
		return;
	}
	const HandleGuard proc{OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid))};
	if (proc.isValid()) {
		(void)WaitForSingleObject(proc.get(), 15000U);
	}
}

void scheduleWindowsHelperCleanup(const std::filesystem::path& helperExe) {
	const std::filesystem::path helperDir = helperExe.parent_path();
	const std::string dirName = helperDir.filename().string();
	if (!dirName.starts_with("rightstamp-uninstall-")) {
		return;
	}
	if (isRunningAsWindowsAdmin()) {
		(void)MoveFileExW(helperExe.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
		(void)MoveFileExW(helperDir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
	}

	const std::string cleanupCmd = "Wait-Process -Id " + std::to_string(GetCurrentProcessId()) +
	    " -Timeout 10 -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 150; "
	    "Remove-Item -LiteralPath $env:RIGHTSTAMP_CLEANUP_FILE -Force -ErrorAction SilentlyContinue; "
	    "if (Test-Path -LiteralPath $env:RIGHTSTAMP_CLEANUP_DIR) { "
	    "  $rem = @(Get-ChildItem -LiteralPath $env:RIGHTSTAMP_CLEANUP_DIR -Force -ErrorAction SilentlyContinue); "
	    "  if ($rem.Count -eq 0) "
	    "  { Remove-Item -LiteralPath $env:RIGHTSTAMP_CLEANUP_DIR -Force -ErrorAction SilentlyContinue } "
	    "}";
	util::ProcessRequest cleanupReq;
	cleanupReq.args = {resolvePowerShellExecutable().string(), "-NoProfile", "-NonInteractive", "-WindowStyle",
	    "Hidden", "-Command", cleanupCmd};
	cleanupReq.envOverrides.emplace_back("RIGHTSTAMP_CLEANUP_FILE", helperExe.string());
	cleanupReq.envOverrides.emplace_back("RIGHTSTAMP_CLEANUP_DIR", helperDir.string());
	(void)util::spawnDetachedProcess(cleanupReq);
}
#endif

class HostSystemOps final : public SelfSystemOps {
  public:
#ifdef _WIN32
	explicit HostSystemOps(std::optional<std::uint32_t> initialParentPid = std::nullopt,
	    cli::Verbosity initialVerbosity = cli::Verbosity::Normal, bool initialElevatedWorker = false)
	    : parentPid(initialParentPid), verbosity(initialVerbosity), elevatedWorker(initialElevatedWorker) {}
#else
	HostSystemOps() = default;
#endif

	util::Result<std::string, std::string> resolveLatestStableVersion(std::string_view repo) override {
		std::string token = readEnvString("GITHUB_TOKEN");
		if (token.empty()) {
			token = readEnvString("GH_TOKEN");
		}

		const std::string apiUrl = "https://api.github.com/repos/" + std::string{repo} + "/releases/latest";
		const std::string redirectUrl = "https://github.com/" + std::string{repo} + "/releases/latest";

#ifdef _WIN32
		const std::string curlCmd = "curl.exe";
#else
		const std::string curlCmd = "curl";
#endif

		if (auto authReq = detail::buildAuthenticatedGitHubApiCurlRequest(curlCmd, apiUrl, token);
		    authReq.has_value()) {
#ifdef _WIN32
			applyStagingTempEnv(*authReq);
#endif
			auto res = util::runProcess(*authReq);
			if (res.hasValue() && res.value().exitCode == 0) {
				if (auto tag = parseLatestTagFromGitHubApiJson(res.value().stdoutData); tag.has_value()) {
					return util::Result<std::string, std::string>::ok(std::move(*tag));
				}
			}
		}

		{
			util::ProcessRequest req;
			req.args = {curlCmd, "-fsSLI", "-o",
#ifdef _WIN32
			    "NUL",
#else
			    "/dev/null",
#endif
			    "-w", "%{url_effective}", redirectUrl};
#ifdef _WIN32
			applyStagingTempEnv(req);
#endif
			auto res = util::runProcess(req);
			if (res.hasValue() && res.value().exitCode == 0) {
				if (auto tag = parseLatestTagFromRedirectUrl(res.value().stdoutData); tag.has_value()) {
					return util::Result<std::string, std::string>::ok(std::move(*tag));
				}
			}
		}

		{
			util::ProcessRequest req;
			req.args = {curlCmd, "-fsSL", "-H", "User-Agent: Rightstamp", apiUrl};
#ifdef _WIN32
			applyStagingTempEnv(req);
#endif
			auto res = util::runProcess(req);
			if (res.hasValue() && res.value().exitCode == 0) {
				if (auto tag = parseLatestTagFromGitHubApiJson(res.value().stdoutData); tag.has_value()) {
					return util::Result<std::string, std::string>::ok(std::move(*tag));
				}
			}
		}

#ifdef _WIN32
		{
			constexpr std::string_view kPsResolveLatestCmd =
			    "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; "
			    "$h = @{ 'User-Agent' = 'Rightstamp' }; "
			    "if ($env:RIGHTSTAMP_GH_TOKEN) { $h['Authorization'] = 'Bearer ' + $env:RIGHTSTAMP_GH_TOKEN }; "
			    "$r = Invoke-RestMethod -Uri $env:RIGHTSTAMP_API_URL -Headers $h; "
			    "Write-Output $r.tag_name";
			util::ProcessRequest req;
			req.args = {
			    resolvePowerShellExecutable().string(), "-NoProfile", "-NonInteractive", "-Command", std::string {
				    kPsResolveLatestCmd
			    }};
			req.envOverrides.emplace_back("RIGHTSTAMP_API_URL", apiUrl);
			if (detail::isValidBearerToken(token)) {
				req.envOverrides.emplace_back("RIGHTSTAMP_GH_TOKEN", token);
			}
			applyStagingTempEnv(req);
			auto res = util::runProcess(req);
			if (res.hasValue() && res.value().exitCode == 0) {
				const std::string rawTag = trimWhitespace(res.value().stdoutData);
				if (const auto parsed = util::parseStableVersionArg(rawTag); parsed.has_value()) {
					return util::Result<std::string, std::string>::ok(parsed->toString());
				}
			}
		}
#endif

		return util::Result<std::string, std::string>::err(
		    "could not resolve latest stable Rightstamp release from GitHub (check network connectivity or specify a "
		    "version explicitly)");
	}

	util::Result<void, std::string> downloadFile(
	    std::string_view url, const std::filesystem::path& destination) override {
#ifdef _WIN32
		util::ProcessRequest curlReq;
		curlReq.args = {"curl.exe", "-fsSL", "--retry", "3", "-o", destination.string(), std::string { url }};
		applyStagingTempEnv(curlReq);
		auto curlRes = util::runProcess(curlReq);
		if (curlRes.hasValue() && curlRes.value().exitCode == 0) {
			return util::Result<void, std::string>::ok();
		}

		constexpr std::string_view kPsDownloadCmd =
		    "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; "
		    "Invoke-WebRequest -Uri $env:RIGHTSTAMP_URL -OutFile $env:RIGHTSTAMP_OUT -UseBasicParsing";
		util::ProcessRequest psReq;
		psReq.args = {resolvePowerShellExecutable().string(), "-NoProfile", "-NonInteractive", "-Command", std::string {
			              kPsDownloadCmd
		              }};
		psReq.envOverrides.emplace_back("RIGHTSTAMP_URL", std::string{url});
		psReq.envOverrides.emplace_back("RIGHTSTAMP_OUT", destination.string());
		applyStagingTempEnv(psReq);
		auto psRes = util::runProcess(psReq);
		if (!psRes.hasValue()) {
			return util::Result<void, std::string>::err(psRes.error());
		}
		if (psRes.value().exitCode != 0) {
			return util::Result<void, std::string>::err(
			    summarizeProcessFailure("downloading '" + std::string{url} + "'", psRes.value()));
		}
		return util::Result<void, std::string>::ok();
#else
		util::ProcessRequest curlReq;
		curlReq.args = {"curl", "-fsSL", "--retry", "3", "-o", destination.string(), std::string { url }};
		auto curlRes = util::runProcess(curlReq);
		if (!curlRes.hasValue()) {
			return util::Result<void, std::string>::err("failed to run 'curl' to download release: " + curlRes.error());
		}
		if (curlRes.value().exitCode != 0) {
			return util::Result<void, std::string>::err(
			    summarizeProcessFailure("downloading '" + std::string{url} + "'", curlRes.value()));
		}
		return util::Result<void, std::string>::ok();
#endif
	}

	util::Result<std::filesystem::path, std::string> extractBinary(const std::filesystem::path& archivePath,
	    const std::filesystem::path& extractDir, std::string_view binaryName) override {
		std::error_code ec;
		std::filesystem::create_directories(extractDir, ec);
		if (ec) {
			return util::Result<std::filesystem::path, std::string>::err(
			    "failed to create extraction directory: " + ec.message());
		}

#ifdef _WIN32
		util::ProcessRequest psReq;
		psReq.args = {resolvePowerShellExecutable().string(), "-NoProfile", "-NonInteractive", "-Command",
		    "Expand-Archive -LiteralPath $env:RIGHTSTAMP_ZIP -DestinationPath $env:RIGHTSTAMP_DST -Force"};
		psReq.envOverrides.emplace_back("RIGHTSTAMP_ZIP", archivePath.string());
		psReq.envOverrides.emplace_back("RIGHTSTAMP_DST", extractDir.string());
		applyStagingTempEnv(psReq);
		auto res = util::runProcess(psReq);
		if (!res.hasValue()) {
			return util::Result<std::filesystem::path, std::string>::err(res.error());
		}
		if (res.value().exitCode != 0) {
			return util::Result<std::filesystem::path, std::string>::err(
			    summarizeProcessFailure("extracting release archive", res.value()));
		}
#else
		util::ProcessRequest tarReq;
		tarReq.args = {"tar", "-xzf", archivePath.string(), "-C", extractDir.string()};
		auto res = util::runProcess(tarReq);
		if (!res.hasValue()) {
			return util::Result<std::filesystem::path, std::string>::err(
			    "failed to run 'tar' to extract release archive: " + res.error());
		}
		if (res.value().exitCode != 0) {
			return util::Result<std::filesystem::path, std::string>::err(
			    summarizeProcessFailure("extracting release archive", res.value()));
		}
#endif

		const std::filesystem::path extracted = extractDir / std::string{binaryName};
		if (!std::filesystem::is_regular_file(extracted, ec) || ec) {
			return util::Result<std::filesystem::path, std::string>::err(
			    "release archive did not contain '" + std::string{binaryName} + "'");
		}
		return util::Result<std::filesystem::path, std::string>::ok(extracted);
	}

	std::optional<util::Result<void, std::string>> tryRunElevatedUpdate(std::string_view targetVersion,
	    const InstallReceipt& receipt, const std::filesystem::path& currentExePath,
	    cli::Verbosity requestedVerbosity) override {
#ifdef _WIN32
		if (receipt.scope != InstallScope::System || isRunningAsWindowsAdmin() || elevatedWorker) {
			return std::nullopt;
		}
		ElevatedStatusPipeServer pipe;
		if (auto pipeRes = pipe.start(); !pipeRes) {
			return util::Result<void, std::string>::err(pipeRes.error());
		}
		const std::vector<std::string> args = detail::buildWindowsElevatedUpdateArgs(
		    targetVersion, static_cast<std::uint32_t>(GetCurrentProcessId()), pipe.token(), requestedVerbosity);
		auto elevRes = util::runElevatedWindowsProcess(currentExePath, args, true);
		const std::string statusText = pipe.stopAndCollect();
		if (!elevRes) {
			return util::Result<void, std::string>::err(elevRes.error());
		}
		if (elevRes.value() != 0) {
			if (!statusText.empty()) {
				return util::Result<void, std::string>::err(statusText);
			}
			return util::Result<void, std::string>::err(
			    "elevated update exited with code " + std::to_string(elevRes.value()));
		}
		return util::Result<void, std::string>::ok();
#else
		(void)targetVersion;
		(void)receipt;
		(void)currentExePath;
		(void)requestedVerbosity;
		return std::nullopt;
#endif
	}

	util::Result<std::filesystem::path, std::string> createUpdateStagingDir(const InstallReceipt& receipt) override {
#ifdef _WIN32
		if (receipt.scope == InstallScope::System || isRunningAsWindowsAdmin()) {
			const std::filesystem::path stagingParent = !receipt.appDir.empty() ? receipt.appDir : receipt.binDir;
			auto dirRes = createWindowsAdminOnlyDirectory(stagingParent, ".staging-");
			if (dirRes.hasValue()) {
				adminStagingDir = dirRes.value();
			}
			return dirRes;
		}
#else
		(void)receipt;
#endif
		return detail::createPrivateTempDirectory("rightstamp-update-");
	}

#ifdef _WIN32
	util::Result<void, std::string> replaceBinaryWindowsDirect(const std::filesystem::path& newBinaryPath,
	    const std::filesystem::path& targetExe, const InstallReceipt& receipt, std::string_view receiptToml) {
		if (detail::isSymlinkOrReparsePoint(targetExe.parent_path())) {
			return util::Result<void, std::string>::err(
			    "refusing to update through symbolic link directory '" + targetExe.parent_path().string() + "'");
		}
		if (detail::isSymlinkOrReparsePoint(targetExe)) {
			return util::Result<void, std::string>::err(
			    "refusing to replace symbolic link executable '" + targetExe.string() + "'");
		}
		if (!receipt.receiptPath.empty() && detail::isSymlinkOrReparsePoint(receipt.receiptPath)) {
			return util::Result<void, std::string>::err(
			    "refusing to write receipt through symbolic link '" + receipt.receiptPath.string() + "'");
		}

		std::error_code ec;
		std::filesystem::create_directories(targetExe.parent_path(), ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to create install directory '" + targetExe.parent_path().string() + "': " + ec.message());
		}

		const std::filesystem::path oldExe = targetExe.wstring() + L".old";
		if (detail::isSymlinkOrReparsePoint(oldExe)) {
			return util::Result<void, std::string>::err(
			    "refusing to overwrite symbolic link '" + oldExe.string() + "'");
		}
		std::filesystem::remove(oldExe, ec);
		ec.clear();

		const std::filesystem::path stagedExe = targetExe.wstring() + L".new";
		if (detail::isSymlinkOrReparsePoint(stagedExe)) {
			return util::Result<void, std::string>::err(
			    "refusing to stage update over symbolic link '" + stagedExe.string() + "'");
		}
		std::filesystem::copy_file(newBinaryPath, stagedExe, std::filesystem::copy_options::overwrite_existing, ec);
		if (ec) {
			return util::Result<void, std::string>::err("failed to stage updated binary: " + ec.message());
		}

		if (std::filesystem::exists(targetExe, ec) && !ec) {
			if (MoveFileExW(targetExe.c_str(), oldExe.c_str(), MOVEFILE_REPLACE_EXISTING) == FALSE) {
				const DWORD err = GetLastError();
				std::filesystem::remove(stagedExe, ec);
				return util::Result<void, std::string>::err(
				    "failed to move current executable aside (Win32 error " + std::to_string(err) + ")");
			}
		}

		if (MoveFileExW(stagedExe.c_str(), targetExe.c_str(), MOVEFILE_REPLACE_EXISTING) == FALSE) {
			const DWORD err = GetLastError();
			(void)MoveFileExW(oldExe.c_str(), targetExe.c_str(), MOVEFILE_REPLACE_EXISTING);
			std::filesystem::remove(stagedExe, ec);
			return util::Result<void, std::string>::err(
			    "failed to move updated executable into place (Win32 error " + std::to_string(err) + ")");
		}

		if (!receipt.receiptPath.empty()) {
			(void)writeTextFile(receipt.receiptPath, receiptToml);
		}

		if (isRunningAsWindowsAdmin()) {
			(void)MoveFileExW(oldExe.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
		}

		std::string waitSegment = "Wait-Process -Id " + std::to_string(GetCurrentProcessId()) +
		    " -Timeout 10 -ErrorAction SilentlyContinue; ";
		if (parentPid.has_value()) {
			waitSegment +=
			    "Wait-Process -Id " + std::to_string(*parentPid) + " -Timeout 10 -ErrorAction SilentlyContinue; ";
		}
		const std::string cleanupCmd = waitSegment +
		    "Start-Sleep -Milliseconds 150; "
		    "Remove-Item -LiteralPath $env:RIGHTSTAMP_OLD_EXE -Force -ErrorAction SilentlyContinue";
		util::ProcessRequest cleanupReq;
		cleanupReq.args = {resolvePowerShellExecutable().string(), "-NoProfile", "-NonInteractive", "-WindowStyle",
		    "Hidden", "-Command", cleanupCmd};
		cleanupReq.envOverrides.emplace_back("RIGHTSTAMP_OLD_EXE", oldExe.string());
		(void)util::spawnDetachedProcess(cleanupReq);
		return util::Result<void, std::string>::ok();
	}
#else
	static util::Result<void, std::string> replaceBinaryUnixSudo(const std::filesystem::path& newBinaryPath,
	    const std::filesystem::path& targetExe, const InstallReceipt& receipt, std::string_view receiptToml) {
		auto expectedShaRes = util::sha256FileHex(newBinaryPath);
		if (!expectedShaRes) {
			return util::Result<void, std::string>::err(std::move(expectedShaRes).error());
		}
#ifdef __APPLE__
		constexpr bool isMacOs = true;
#else
		constexpr bool isMacOs = false;
#endif
		util::ProcessRequest sudoReq;
		sudoReq.args = detail::buildUnixSudoUpdateArgs(
		    newBinaryPath, targetExe, receipt, receiptToml, expectedShaRes.value(), isMacOs);
		auto res = util::runInteractiveProcess(sudoReq);
		if (!res) {
			return util::Result<void, std::string>::err(
			    "failed to invoke 'sudo' for system-wide update: " + res.error());
		}
		if (res.value() != 0) {
			return util::Result<void, std::string>::err(
			    "privileged update via 'sudo' failed with exit code " + std::to_string(res.value()));
		}
		return util::Result<void, std::string>::ok();
	}

	static util::Result<void, std::string> replaceBinaryUnixDirect(const std::filesystem::path& newBinaryPath,
	    const std::filesystem::path& targetExe, const InstallReceipt& receipt, std::string_view receiptToml) {
		if (detail::isSymlinkOrReparsePoint(targetExe.parent_path())) {
			return util::Result<void, std::string>::err(
			    "refusing to update through symbolic link directory '" + targetExe.parent_path().string() + "'");
		}
		if (detail::isSymlinkOrReparsePoint(targetExe)) {
			return util::Result<void, std::string>::err(
			    "refusing to replace symbolic link executable '" + targetExe.string() + "'");
		}
		if (!receipt.receiptPath.empty() && detail::isSymlinkOrReparsePoint(receipt.receiptPath)) {
			return util::Result<void, std::string>::err(
			    "refusing to write receipt through symbolic link '" + receipt.receiptPath.string() + "'");
		}

		std::error_code ec;
		std::filesystem::create_directories(targetExe.parent_path(), ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to create install directory '" + targetExe.parent_path().string() + "': " + ec.message());
		}

		auto tokenRes = randomHexToken();
		if (!tokenRes) {
			return util::Result<void, std::string>::err(tokenRes.error());
		}
		const std::filesystem::path stagedExe = targetExe.string() + ".new." + tokenRes.value();
		std::filesystem::copy_file(newBinaryPath, stagedExe, std::filesystem::copy_options::overwrite_existing, ec);
		if (ec) {
			return util::Result<void, std::string>::err("failed to stage updated binary: " + ec.message());
		}

		if (::chmod(stagedExe.c_str(), 0755) != 0) {
			std::filesystem::remove(stagedExe, ec);
			return util::Result<void, std::string>::err("failed to set executable permissions on updated binary");
		}

#ifdef __APPLE__
		util::ProcessRequest xattrReq;
		xattrReq.args = {"xattr", "-d", "com.apple.quarantine", stagedExe.string()};
		(void)util::runProcess(xattrReq);
#endif

		std::filesystem::rename(stagedExe, targetExe, ec);
		if (ec) {
			std::error_code rmEc;
			std::filesystem::remove(stagedExe, rmEc);
			return util::Result<void, std::string>::err(
			    "failed to atomically replace executable '" + targetExe.string() + "': " + ec.message());
		}

		if (receipt.symlinkPath.has_value() && !receipt.symlinkPath->empty()) {
			if (auto linkRes = ensureUnixSymlinkSafe(*receipt.symlinkPath, targetExe); !linkRes) {
				return linkRes;
			}
		}

		if (!receipt.receiptPath.empty()) {
			(void)writeTextFile(receipt.receiptPath, receiptToml);
		}
		return util::Result<void, std::string>::ok();
	}
#endif

	util::Result<void, std::string> replaceBinary(const std::filesystem::path& newBinaryPath,
	    const InstallReceipt& receipt, const std::filesystem::path& currentExePath) override {
		if (auto err = validateInstallReceipt(receipt, currentExePath, currentPathEnvironment()); err.has_value()) {
			return util::Result<void, std::string>::err("invalid install receipt: " + *err);
		}
		const std::filesystem::path targetExe = receipt.binDir / std::string{executableFileName()};
		const std::string receiptToml = serializeInstallReceipt(receipt);

#ifdef _WIN32
		if (receipt.scope == InstallScope::System && !isRunningAsWindowsAdmin()) {
			return util::Result<void, std::string>::err(
			    "system-wide update on Windows requires an elevated worker process");
		}
		return replaceBinaryWindowsDirect(newBinaryPath, targetExe, receipt, receiptToml);
#else
		if (receipt.scope == InstallScope::System && ::geteuid() != 0) {
			return replaceBinaryUnixSudo(newBinaryPath, targetExe, receipt, receiptToml);
		}
		return replaceBinaryUnixDirect(newBinaryPath, targetExe, receipt, receiptToml);
#endif
	}

#ifndef _WIN32
	static util::Result<void, std::string> removeInstallationUnixSudo(
	    const InstallReceipt& receipt, const std::filesystem::path& targetExe) {
		util::ProcessRequest sudoReq;
		sudoReq.args = detail::buildUnixSudoUninstallArgs(receipt, targetExe);
		auto res = util::runInteractiveProcess(sudoReq);
		if (!res) {
			return util::Result<void, std::string>::err(
			    "failed to invoke 'sudo' for system-wide uninstall: " + res.error());
		}
		if (res.value() != 0) {
			return util::Result<void, std::string>::err(
			    "privileged uninstall via 'sudo' failed with exit code " + std::to_string(res.value()));
		}
		return util::Result<void, std::string>::ok();
	}
#endif

	util::Result<void, std::string> removeInstallation(
	    const InstallReceipt& receipt, const std::filesystem::path& currentExePath) override {
		if (auto err = validateInstallReceipt(receipt, currentExePath, currentPathEnvironment()); err.has_value()) {
			return util::Result<void, std::string>::err("invalid install receipt: " + *err);
		}
#ifdef _WIN32
		if (receipt.scope == InstallScope::System && !isRunningAsWindowsAdmin()) {
			ElevatedStatusPipeServer pipe;
			if (auto pipeRes = pipe.start(); !pipeRes) {
				return util::Result<void, std::string>::err(pipeRes.error());
			}
			const std::vector<std::string> args = detail::buildWindowsElevatedUninstallArgs(
			    static_cast<std::uint32_t>(GetCurrentProcessId()), pipe.token(), verbosity);
			auto elevRes = util::runElevatedWindowsProcess(currentExePath, args, true);
			const std::string statusText = pipe.stopAndCollect();
			if (!elevRes) {
				return util::Result<void, std::string>::err(elevRes.error());
			}
			if (elevRes.value() != 0) {
				if (!statusText.empty()) {
					return util::Result<void, std::string>::err(statusText);
				}
				return util::Result<void, std::string>::err(
				    "elevated uninstall exited with code " + std::to_string(elevRes.value()));
			}
			return util::Result<void, std::string>::ok();
		}

		util::Result<std::filesystem::path, std::string> helperDirRes =
		    util::Result<std::filesystem::path, std::string>::err("uninitialized");
		if (receipt.scope == InstallScope::System || isRunningAsWindowsAdmin()) {
			auto sysTempRes = windowsSystemTempRoot();
			if (!sysTempRes) {
				return util::Result<void, std::string>::err(sysTempRes.error());
			}
			helperDirRes = createWindowsAdminOnlyDirectory(sysTempRes.value(), "rightstamp-uninstall-");
		} else {
			helperDirRes = detail::createPrivateTempDirectory("rightstamp-uninstall-");
		}
		if (!helperDirRes) {
			return util::Result<void, std::string>::err(helperDirRes.error());
		}

		const std::filesystem::path helperDir = helperDirRes.value();
		const std::filesystem::path helperExe = helperDir / "rightstamp-helper.exe";
		if (CopyFileW(currentExePath.c_str(), helperExe.c_str(), TRUE) == FALSE) {
			const DWORD err = GetLastError();
			std::error_code ec;
			std::filesystem::remove(helperDir, ec);
			return util::Result<void, std::string>::err(
			    "failed to stage uninstall helper (Win32 error " + std::to_string(err) + ")");
		}

		const auto currentPid = static_cast<std::uint32_t>(GetCurrentProcessId());
		const std::uint32_t effectiveParentPid = parentPid.value_or(currentPid);
		const std::optional<std::uint32_t> stage1Pid =
		    parentPid.has_value() ? std::optional<std::uint32_t>{currentPid} : std::nullopt;

		util::ProcessRequest req;
		req.args.push_back(helperExe.string());
		const std::vector<std::string> helperArgs =
		    detail::buildWindowsUninstallHelperArgs(currentExePath, effectiveParentPid, stage1Pid);
		req.args.insert(req.args.end(), helperArgs.begin(), helperArgs.end());

		auto spawnRes = util::spawnDetachedProcess(req);
		if (!spawnRes) {
			std::error_code ec;
			std::filesystem::remove(helperExe, ec);
			std::filesystem::remove(helperDir, ec);
			return spawnRes;
		}
		return util::Result<void, std::string>::ok();
#else
		const std::filesystem::path targetExe = receipt.binDir / std::string{executableFileName()};
		if (receipt.scope == InstallScope::System && ::geteuid() != 0) {
			return removeInstallationUnixSudo(receipt, targetExe);
		}
		return detail::removeStandaloneFilesDirect(receipt, targetExe);
#endif
	}

	bool isInteractiveInput() override {
#ifdef _WIN32
		return _isatty(_fileno(stdin)) != 0;
#else
		return ::isatty(STDIN_FILENO) != 0;
#endif
	}

#ifdef _WIN32
  private:
	void applyStagingTempEnv(util::ProcessRequest& req) const {
		if (adminStagingDir.has_value()) {
			const std::string staging = adminStagingDir->string();
			req.envOverrides.emplace_back("TEMP", staging);
			req.envOverrides.emplace_back("TMP", staging);
		}
	}

	std::optional<std::uint32_t> parentPid;
	cli::Verbosity verbosity = cli::Verbosity::Normal;
	bool elevatedWorker = false;
	std::optional<std::filesystem::path> adminStagingDir;
#endif
};

bool isStandaloneManaged(const InstallInspection& inspection) noexcept {
	return inspection.method == InstallMethod::Standalone && inspection.receipt.has_value();
}

void writeUnmanagedError(std::string_view action, const InstallInspection& inspection, std::ostream& err) {
	const std::string hint = (action == "update") ? packageManagerUpgradeHint(inspection.method)
	                                              : packageManagerUninstallHint(inspection.method);
	if (inspection.method != InstallMethod::Unknown && !hint.empty()) {
		err << "rightstamp: cannot self-" << action << " because Rightstamp was installed via "
		    << installMethodName(inspection.method) << " (" << inspection.executablePath.string() << ").\n";
		err << "  To " << action << ", run: " << hint << '\n';
		return;
	}
	err << "rightstamp: 'self " << action << "' only manages standalone installations created by the Rightstamp "
	    << "install script (current executable: '" << inspection.executablePath.string() << "').\n";
}

const InstallReceipt* validateAndGetStandaloneReceipt(
    std::string_view action, const InstallInspection& inspection, std::ostream& err) {
	if (inspection.receiptError.has_value()) {
		err << "rightstamp: invalid install receipt: " << *inspection.receiptError << '\n';
		return nullptr;
	}
	if (inspection.method != InstallMethod::Standalone || !inspection.receipt.has_value()) {
		writeUnmanagedError(action, inspection, err);
		return nullptr;
	}
	if (const auto validationErr = validateInstallReceipt(
	        *inspection.receipt, inspection.executablePath, inspection.pathEnv, inspection.platform);
	    validationErr.has_value()) {
		err << "rightstamp: invalid install receipt: " << *validationErr << '\n';
		return nullptr;
	}
	return &(*inspection.receipt);
}

SelfExitCode runSelfUpdateCheck(const SelfUpdateOptions& options, const InstallInspection& inspection,
    std::string_view runningVersion, const std::optional<util::SemVer>& runningCore, bool runningHasSuffix,
    SelfSystemOps& ops, std::ostream& out, std::ostream& err) {
	auto latestRes = ops.resolveLatestStableVersion(kReleaseRepo);
	if (!latestRes) {
		err << "rightstamp: " << latestRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const auto latestSemVer = util::parseStrictSemVer(latestRes.value());
	if (!latestSemVer.has_value()) {
		err << "rightstamp: resolved invalid release version '" << latestRes.value() << "'\n";
		return SelfExitCode::Error;
	}

	const bool updateAvailable =
	    !runningCore.has_value() || *runningCore < *latestSemVer || (*runningCore == *latestSemVer && runningHasSuffix);

	if (options.verbosity != cli::Verbosity::Quiet) {
		if (!updateAvailable) {
			out << "Rightstamp " << runningVersion << " is up to date.\n";
		} else {
			out << "Update available: Rightstamp " << runningVersion << " -> " << latestSemVer->toString() << '\n';
			if (isStandaloneManaged(inspection)) {
				out << "Run 'rightstamp self update' to install the update.\n";
			} else if (const std::string hint = packageManagerUpgradeHint(inspection.method); !hint.empty()) {
				out << "Installed via " << installMethodName(inspection.method) << ". Run: " << hint << '\n';
			}
		}
	}
	return SelfExitCode::Ok;
}

util::Result<util::SemVer, std::string> resolveTargetSemVer(const SelfUpdateOptions& options, SelfSystemOps& ops) {
	if (options.targetVersion.has_value()) {
		const auto parsed = util::parseStableVersionArg(*options.targetVersion);
		if (!parsed.has_value()) {
			return util::Result<util::SemVer, std::string>::err(
			    "invalid version '" + *options.targetVersion + "' (expected stable 'X.Y.Z', e.g. '0.2.0')");
		}
		return util::Result<util::SemVer, std::string>::ok(*parsed);
	}

	auto latestRes = ops.resolveLatestStableVersion(kReleaseRepo);
	if (!latestRes) {
		return util::Result<util::SemVer, std::string>::err(std::move(latestRes).error());
	}
	const auto parsed = util::parseStrictSemVer(latestRes.value());
	if (!parsed.has_value()) {
		return util::Result<util::SemVer, std::string>::err(
		    "resolved invalid release version '" + latestRes.value() + "'");
	}
	return util::Result<util::SemVer, std::string>::ok(*parsed);
}

util::Result<std::filesystem::path, std::string> downloadVerifyAndExtractRelease(std::string_view targetVersionStr,
    const std::filesystem::path& workDir, cli::Verbosity verbosity, SelfSystemOps& ops, std::ostream& out) {
	const std::string_view targetTriple = platformTargetTriple();
	const std::string_view archiveExt = releaseArchiveExtension();
	const std::string archiveName = formatReleaseArchiveName(targetVersionStr, targetTriple, archiveExt);
	const std::string baseUrl =
	    "https://github.com/" + std::string{kReleaseRepo} + "/releases/download/v" + std::string{targetVersionStr};

	const std::filesystem::path archivePath = workDir / archiveName;
	const std::filesystem::path sumsPath = workDir / "SHA256SUMS";

	if (auto dlRes = ops.downloadFile(baseUrl + "/" + archiveName, archivePath); !dlRes) {
		return util::Result<std::filesystem::path, std::string>::err(std::move(dlRes).error());
	}
	if (auto sumsDlRes = ops.downloadFile(baseUrl + "/SHA256SUMS", sumsPath); !sumsDlRes) {
		return util::Result<std::filesystem::path, std::string>::err(std::move(sumsDlRes).error());
	}

	auto sumsContentRes = readTextFile(sumsPath);
	if (!sumsContentRes) {
		return util::Result<std::filesystem::path, std::string>::err(std::move(sumsContentRes).error());
	}
	const auto expectedSha = parseSha256SumsEntry(sumsContentRes.value(), archiveName);
	if (!expectedSha.has_value()) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "missing checksum entry for '" + archiveName + "' in SHA256SUMS");
	}

	auto actualShaRes = util::sha256FileHex(archivePath);
	if (!actualShaRes) {
		return util::Result<std::filesystem::path, std::string>::err(std::move(actualShaRes).error());
	}
	if (actualShaRes.value() != *expectedSha) {
		return util::Result<std::filesystem::path, std::string>::err("SHA-256 checksum mismatch for '" + archiveName +
		    "' (expected " + *expectedSha + ", got " + actualShaRes.value() + ")");
	}
	if (verbosity == cli::Verbosity::Verbose) {
		out << "Verified SHA-256: " << *expectedSha << '\n';
	}
	return ops.extractBinary(archivePath, workDir / "extracted", executableFileName());
}

#ifdef _WIN32
SelfExitCode runWindowsUninstallHelper(const SelfUninstallOptions& options, std::ostream& err) {
	if (!options.assumeYes || !options.internalTargetExe.has_value()) {
		err << "rightstamp: invalid uninstall helper arguments\n";
		return SelfExitCode::Error;
	}
	auto helperExeRes = currentExecutablePath();
	if (!helperExeRes) {
		err << "rightstamp: " << helperExeRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const std::filesystem::path& helperExe = helperExeRes.value();
	const std::filesystem::path& targetExe = *options.internalTargetExe;
	if (pathsReferToSameTarget(helperExe, targetExe)) {
		err << "rightstamp: uninstall helper cannot target itself\n";
		return SelfExitCode::Error;
	}

	const InstallInspection inspection =
	    inspectInstallation(targetExe, currentPathEnvironment(), HostPlatform::Windows);
	const InstallReceipt* receiptPtr = validateAndGetStandaloneReceipt("uninstall", inspection, err);
	if (receiptPtr == nullptr) {
		return SelfExitCode::Error;
	}
	const InstallReceipt& receipt = *receiptPtr;
	if (receipt.scope == InstallScope::System && !isRunningAsWindowsAdmin()) {
		err << "rightstamp: system-wide uninstall requires Administrator privileges\n";
		return SelfExitCode::Error;
	}

	if (options.internalParentPid.has_value()) {
		waitForProcessExit(*options.internalParentPid);
	}
	if (options.internalStage1Pid.has_value()) {
		waitForProcessExit(*options.internalStage1Pid);
	}
	Sleep(200U);

	const std::filesystem::path expectedTargetExe = receipt.binDir / std::string{executableFileName()};
	util::Result<void, std::string> lastRm = util::Result<void, std::string>::ok();
	for (int attempt = 0; attempt < 12; ++attempt) {
		lastRm = detail::removeStandaloneFilesDirect(receipt, expectedTargetExe);
		std::error_code ec;
		if (lastRm.hasValue() && (!std::filesystem::exists(expectedTargetExe, ec) || ec)) {
			break;
		}
		Sleep(250U);
	}

	if (receipt.modifyPath && receipt.scope != InstallScope::Custom) {
		removeBinDirFromWindowsRegistryPath(receipt.binDir, receipt.scope);
	}

	scheduleWindowsHelperCleanup(helperExe);
	return lastRm.hasValue() ? SelfExitCode::Ok : SelfExitCode::Error;
}
#endif

} // namespace

util::Result<std::filesystem::path, std::string> SelfSystemOps::createUpdateStagingDir(
    const InstallReceipt& /*receipt*/) {
	return detail::createPrivateTempDirectory("rightstamp-update-");
}

std::optional<std::string> parseSha256SumsEntry(std::string_view sumsContent, std::string_view assetName) {
	std::size_t pos = 0;
	while (pos < sumsContent.size()) {
		std::size_t end = sumsContent.find('\n', pos);
		if (end == std::string_view::npos) {
			end = sumsContent.size();
		}
		std::string_view line = sumsContent.substr(pos, end - pos);
		pos = end + 1;

		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		const std::string trimmed = trimWhitespace(line);
		if (trimmed.empty()) {
			continue;
		}

		const std::size_t wsPos = trimmed.find_first_of(" \t");
		if (wsPos == std::string::npos) {
			continue;
		}
		const std::string_view digest = std::string_view{trimmed}.substr(0, wsPos);
		if (!isHex64(digest)) {
			continue;
		}

		std::string_view filePart = std::string_view{trimmed}.substr(wsPos);
		while (!filePart.empty() && (filePart.front() == ' ' || filePart.front() == '\t')) {
			filePart.remove_prefix(1);
		}
		if (!filePart.empty() && filePart.front() == '*') {
			filePart.remove_prefix(1);
		}
		if (filePart == assetName) {
			return toLowerAscii(digest);
		}
	}
	return std::nullopt;
}

std::optional<std::string> parseLatestTagFromRedirectUrl(std::string_view effectiveUrl) {
	constexpr std::string_view kMarker = "/releases/tag/";
	const std::size_t markerPos = effectiveUrl.rfind(kMarker);
	if (markerPos == std::string_view::npos) {
		return std::nullopt;
	}
	std::string_view tag = effectiveUrl.substr(markerPos + kMarker.size());
	const std::size_t stopPos = tag.find_first_of("?# \t\r\n/");
	if (stopPos != std::string_view::npos) {
		tag = tag.substr(0, stopPos);
	}
	const auto parsed = util::parseStableVersionArg(tag);
	if (!parsed.has_value()) {
		return std::nullopt;
	}
	return parsed->toString();
}

std::optional<std::string> parseLatestTagFromGitHubApiJson(std::string_view jsonBody) {
	constexpr std::string_view kKey = "\"tag_name\"";
	const std::size_t keyPos = jsonBody.find(kKey);
	if (keyPos == std::string_view::npos) {
		return std::nullopt;
	}
	std::size_t cursor = keyPos + kKey.size();
	while (cursor < jsonBody.size() && std::isspace(static_cast<unsigned char>(jsonBody[cursor])) != 0) {
		++cursor;
	}
	if (cursor >= jsonBody.size() || jsonBody[cursor] != ':') {
		return std::nullopt;
	}
	++cursor;
	while (cursor < jsonBody.size() && std::isspace(static_cast<unsigned char>(jsonBody[cursor])) != 0) {
		++cursor;
	}
	if (cursor >= jsonBody.size() || jsonBody[cursor] != '"') {
		return std::nullopt;
	}
	++cursor;
	const std::size_t endQuote = jsonBody.find('"', cursor);
	if (endQuote == std::string_view::npos) {
		return std::nullopt;
	}
	const auto parsed = util::parseStableVersionArg(jsonBody.substr(cursor, endQuote - cursor));
	if (!parsed.has_value()) {
		return std::nullopt;
	}
	return parsed->toString();
}

std::string_view platformTargetTriple() noexcept {
#ifdef _WIN32
#if defined(_M_ARM64) || defined(__aarch64__)
	return "windows-arm64";
#else
	return "windows-x86_64";
#endif
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
	return "macos-arm64";
#else
	return "macos-x86_64";
#endif
#else
#if defined(__aarch64__) || defined(__arm64__)
	return "linux-aarch64";
#else
	return "linux-x86_64";
#endif
#endif
}

std::string_view releaseArchiveExtension() noexcept {
#ifdef _WIN32
	return "zip";
#else
	return "tar.gz";
#endif
}

std::string_view executableFileName() noexcept {
#ifdef _WIN32
	return "rightstamp.exe";
#else
	return "rightstamp";
#endif
}

std::string formatReleaseArchiveName(
    std::string_view version, std::string_view targetTriple, std::string_view archiveExt) {
	return "rightstamp-" + std::string{version} + "-" + std::string{targetTriple} + "." + std::string{archiveExt};
}

SelfExitCode runSelfUpdate(const SelfUpdateOptions& options, std::ostream& out, std::ostream& err) {
	if (options.internalElevatedWorker) {
#ifdef _WIN32
		if (!isRunningAsWindowsAdmin()) {
			const std::string msg = "elevated update worker requires Administrator privileges";
			if (options.internalStatusPipe.has_value()) {
				sendElevatedStatusMessage(*options.internalStatusPipe, msg);
			}
			err << "rightstamp: " << msg << '\n';
			return SelfExitCode::Error;
		}
		auto exeRes = currentExecutablePath();
		if (!exeRes) {
			if (options.internalStatusPipe.has_value()) {
				sendElevatedStatusMessage(*options.internalStatusPipe, exeRes.error());
			}
			err << "rightstamp: " << exeRes.error() << '\n';
			return SelfExitCode::Error;
		}
		const InstallInspection inspection = inspectInstallation(exeRes.value(), currentPathEnvironment());
		HostSystemOps ops{options.internalParentPid, options.verbosity, true};
		std::ostringstream workerErr;
		const SelfExitCode code = runSelfUpdate(options, inspection, RIGHTSTAMP_VERSION, ops, out, workerErr);
		if (code != SelfExitCode::Ok) {
			const std::string msg = trimWhitespace(workerErr.str());
			if (options.internalStatusPipe.has_value()) {
				sendElevatedStatusMessage(*options.internalStatusPipe, msg);
			}
			err << workerErr.str();
		}
		return code;
#else
		err << "rightstamp: elevated worker mode is only supported on Windows\n";
		return SelfExitCode::Error;
#endif
	}

	auto exeRes = currentExecutablePath();
	if (!exeRes) {
		err << "rightstamp: " << exeRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const InstallInspection inspection = inspectInstallation(exeRes.value(), currentPathEnvironment());
#ifdef _WIN32
	HostSystemOps ops{std::nullopt, options.verbosity, false};
#else
	HostSystemOps ops;
#endif
	return runSelfUpdate(options, inspection, RIGHTSTAMP_VERSION, ops, out, err);
}

SelfExitCode runSelfUpdate(const SelfUpdateOptions& options, const InstallInspection& inspection,
    std::string_view runningVersion, SelfSystemOps& ops, std::ostream& out, std::ostream& err) {
	const auto runningCore = util::extractSemVerCore(runningVersion);
	const bool runningHasSuffix = util::hasVersionSuffix(runningVersion);

	if (options.checkOnly) {
		return runSelfUpdateCheck(options, inspection, runningVersion, runningCore, runningHasSuffix, ops, out, err);
	}

	const InstallReceipt* receiptPtr = validateAndGetStandaloneReceipt("update", inspection, err);
	if (receiptPtr == nullptr) {
		return SelfExitCode::Error;
	}
	const InstallReceipt& receipt = *receiptPtr;

	auto targetRes = resolveTargetSemVer(options, ops);
	if (!targetRes) {
		err << "rightstamp: " << targetRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const util::SemVer targetSemVer = targetRes.value();
	const std::string targetVersionStr = targetSemVer.toString();

	if (runningCore.has_value() && *runningCore == targetSemVer && !runningHasSuffix) {
		if (options.verbosity != cli::Verbosity::Quiet) {
			out << "Rightstamp " << targetVersionStr << " is already installed.\n";
		}
		return SelfExitCode::Ok;
	}

	if (auto elevatedRes =
	        ops.tryRunElevatedUpdate(targetVersionStr, receipt, inspection.executablePath, options.verbosity);
	    elevatedRes.has_value()) {
		if (!*elevatedRes) {
			err << "rightstamp: " << elevatedRes->error() << '\n';
			return SelfExitCode::Error;
		}
		if (options.verbosity != cli::Verbosity::Quiet) {
			out << "Rightstamp updated to " << targetVersionStr << ".\n";
		}
		return SelfExitCode::Ok;
	}

	auto tempDirRes = ops.createUpdateStagingDir(receipt);
	if (!tempDirRes) {
		err << "rightstamp: " << tempDirRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const TempDirGuard tempGuard{std::move(tempDirRes).value()};

	if (options.verbosity != cli::Verbosity::Quiet) {
		out << "Updating Rightstamp " << runningVersion << " -> " << targetVersionStr << " (" << platformTargetTriple()
		    << ")...\n";
	}

	auto extractedRes =
	    downloadVerifyAndExtractRelease(targetVersionStr, tempGuard.path(), options.verbosity, ops, out);
	if (!extractedRes) {
		err << "rightstamp: " << extractedRes.error() << '\n';
		return SelfExitCode::Error;
	}

	if (auto replaceRes = ops.replaceBinary(extractedRes.value(), receipt, inspection.executablePath); !replaceRes) {
		err << "rightstamp: " << replaceRes.error() << '\n';
		return SelfExitCode::Error;
	}

	if (options.verbosity != cli::Verbosity::Quiet) {
		out << "Rightstamp updated to " << targetVersionStr << ".\n";
	}
	return SelfExitCode::Ok;
}

SelfExitCode runSelfUninstall(
    const SelfUninstallOptions& options, std::istream& in, std::ostream& out, std::ostream& err) {
	if (options.internalUninstallHelper) {
#ifdef _WIN32
		return runWindowsUninstallHelper(options, err);
#else
		err << "rightstamp: uninstall helper mode is only supported on Windows\n";
		return SelfExitCode::Error;
#endif
	}

	if (options.internalElevatedWorker) {
#ifdef _WIN32
		if (!isRunningAsWindowsAdmin()) {
			const std::string msg = "elevated uninstall worker requires Administrator privileges";
			if (options.internalStatusPipe.has_value()) {
				sendElevatedStatusMessage(*options.internalStatusPipe, msg);
			}
			err << "rightstamp: " << msg << '\n';
			return SelfExitCode::Error;
		}
		auto exeRes = currentExecutablePath();
		if (!exeRes) {
			if (options.internalStatusPipe.has_value()) {
				sendElevatedStatusMessage(*options.internalStatusPipe, exeRes.error());
			}
			err << "rightstamp: " << exeRes.error() << '\n';
			return SelfExitCode::Error;
		}
		const InstallInspection inspection = inspectInstallation(exeRes.value(), currentPathEnvironment());
		HostSystemOps ops{options.internalParentPid, options.verbosity, true};
		std::ostringstream workerErr;
		const SelfExitCode code = runSelfUninstall(options, inspection, ops, in, out, workerErr);
		if (code != SelfExitCode::Ok) {
			const std::string msg = trimWhitespace(workerErr.str());
			if (options.internalStatusPipe.has_value()) {
				sendElevatedStatusMessage(*options.internalStatusPipe, msg);
			}
			err << workerErr.str();
		}
		return code;
#else
		err << "rightstamp: elevated worker mode is only supported on Windows\n";
		return SelfExitCode::Error;
#endif
	}

	auto exeRes = currentExecutablePath();
	if (!exeRes) {
		err << "rightstamp: " << exeRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const InstallInspection inspection = inspectInstallation(exeRes.value(), currentPathEnvironment());
#ifdef _WIN32
	HostSystemOps ops{std::nullopt, options.verbosity, false};
#else
	HostSystemOps ops;
#endif
	return runSelfUninstall(options, inspection, ops, in, out, err);
}

SelfExitCode runSelfUninstall(const SelfUninstallOptions& options, const InstallInspection& inspection,
    SelfSystemOps& ops, std::istream& in, std::ostream& out, std::ostream& err) {
	const InstallReceipt* receiptPtr = validateAndGetStandaloneReceipt("uninstall", inspection, err);
	if (receiptPtr == nullptr) {
		return SelfExitCode::Error;
	}

	const InstallReceipt& receipt = *receiptPtr;
	const std::filesystem::path targetDisplay =
	    (receipt.scope == InstallScope::Custom || receipt.appDir.empty()) ? inspection.executablePath : receipt.appDir;

	if (!options.assumeYes) {
		if (!ops.isInteractiveInput()) {
			err << "rightstamp: refusing to uninstall without confirmation in non-interactive mode (pass --yes to "
			    << "confirm)\n";
			return SelfExitCode::Error;
		}
		out << "This will remove Rightstamp from '" << targetDisplay.string() << "'";
		if (receipt.symlinkPath.has_value() && !receipt.symlinkPath->empty()) {
			out << " and symlink '" << receipt.symlinkPath->string() << "'";
		}
		out << ".\nProceed with uninstall? [y/N]: " << std::flush;

		std::string answer;
		if (!std::getline(in, answer)) {
			if (options.verbosity != cli::Verbosity::Quiet) {
				out << "\nUninstall cancelled.\n";
			}
			return SelfExitCode::Ok;
		}
		const std::string normalized = toLowerAscii(trimWhitespace(answer));
		if (normalized != "y" && normalized != "yes") {
			if (options.verbosity != cli::Verbosity::Quiet) {
				out << "Uninstall cancelled.\n";
			}
			return SelfExitCode::Ok;
		}
	}

	if (auto rmRes = ops.removeInstallation(receipt, inspection.executablePath); !rmRes) {
		err << "rightstamp: " << rmRes.error() << '\n';
		return SelfExitCode::Error;
	}

	if (options.verbosity != cli::Verbosity::Quiet) {
		out << "Rightstamp uninstalled from '" << targetDisplay.string() << "'.\n";
	}
	return SelfExitCode::Ok;
}

namespace detail {

std::vector<std::string> buildWindowsElevatedUpdateArgs(std::string_view targetVersion, std::uint32_t parentPid,
    std::string_view statusPipeToken, cli::Verbosity verbosity) {
	std::vector<std::string> args = {
	    "self",
	    "update",
	    std::string{targetVersion},
	    "--internal-elevated-worker",
	    "--internal-parent-pid=" + std::to_string(parentPid),
	    "--internal-status-pipe=" + std::string{statusPipeToken},
	};
	appendVerbosityFlag(args, verbosity);
	return args;
}

std::vector<std::string> buildWindowsElevatedUninstallArgs(
    std::uint32_t parentPid, std::string_view statusPipeToken, cli::Verbosity verbosity) {
	std::vector<std::string> args = {
	    "self",
	    "uninstall",
	    "--yes",
	    "--internal-elevated-worker",
	    "--internal-parent-pid=" + std::to_string(parentPid),
	    "--internal-status-pipe=" + std::string{statusPipeToken},
	};
	appendVerbosityFlag(args, verbosity);
	return args;
}

std::vector<std::string> buildWindowsUninstallHelperArgs(
    const std::filesystem::path& targetExe, std::uint32_t parentPid, std::optional<std::uint32_t> stage1Pid) {
	std::vector<std::string> args = {
	    "self",
	    "uninstall",
	    "--yes",
	    "--internal-uninstall-helper",
	    "--internal-target-exe=" + targetExe.string(),
	    "--internal-parent-pid=" + std::to_string(parentPid),
	};
	if (stage1Pid.has_value()) {
		args.push_back("--internal-stage1-pid=" + std::to_string(*stage1Pid));
	}
	return args;
}

bool isValidStatusPipeToken(std::string_view token) noexcept {
	if (token.empty() || token.size() > 64U) {
		return false;
	}
	return std::ranges::all_of(token, [](char ch) {
		const bool isAlphaNum = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
		return isAlphaNum || ch == '_' || ch == '-';
	});
}

bool isValidBearerToken(std::string_view token) noexcept {
	if (token.empty()) {
		return false;
	}
	return std::ranges::all_of(token, [](char ch) {
		const bool isAlphaNum = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
		return isAlphaNum || ch == '.' || ch == '_' || ch == '~' || ch == '+' || ch == '/' || ch == '=' || ch == '-';
	});
}

std::optional<std::string> buildCurlBearerAuthConfig(std::string_view token) {
	if (!isValidBearerToken(token)) {
		return std::nullopt;
	}
	return "header = \"Authorization: Bearer " + std::string{token} + "\"\n";
}

std::optional<util::ProcessRequest> buildAuthenticatedGitHubApiCurlRequest(
    std::string_view curlCmd, std::string_view apiUrl, std::string_view token) {
	auto authConfig = buildCurlBearerAuthConfig(token);
	if (!authConfig.has_value()) {
		return std::nullopt;
	}
	util::ProcessRequest req;
	req.args = {std::string{curlCmd}, "-fsSL", "--config", "-", "-H", "User-Agent: Rightstamp", std::string{apiUrl}};
	req.stdinData = std::move(*authConfig);
	return req;
}

std::optional<std::string> removeWindowsPathEntry(std::string_view currentPath, std::string_view binDir) {
	const std::string normalizedTarget = toLowerAscii(trimTrailingSeparators(binDir));
	if (normalizedTarget.empty()) {
		return std::nullopt;
	}

	std::vector<std::string> entries;
	std::vector<std::string> remaining;
	std::size_t start = 0U;
	while (start <= currentPath.size()) {
		std::size_t end = currentPath.find(';', start);
		if (end == std::string_view::npos) {
			end = currentPath.size();
		}
		const std::string_view rawEntry = currentPath.substr(start, end - start);
		start = end + 1U;

		if (trimWhitespace(rawEntry).empty()) {
			continue;
		}
		entries.emplace_back(rawEntry);
		if (toLowerAscii(trimTrailingSeparators(rawEntry)) != normalizedTarget) {
			remaining.emplace_back(rawEntry);
		}
	}

	if (remaining.size() == entries.size()) {
		return std::nullopt;
	}

	std::string joined;
	for (std::size_t i = 0U; i < remaining.size(); ++i) {
		if (i > 0U) {
			joined.push_back(';');
		}
		joined.append(remaining[i]);
	}
	return joined;
}

std::string_view windowsAdminOnlyDirSddl() noexcept {
	return kWindowsAdminOnlySddl;
}

std::vector<std::string> buildUnixSudoUpdateArgs(const std::filesystem::path& newBinaryPath,
    const std::filesystem::path& targetExe, const InstallReceipt& receipt, std::string_view receiptToml,
    std::string_view expectedBinarySha256, bool isMacOs) {
	constexpr std::string_view kSudoUpdateCmd =
	    "set -eu; "
	    "umask 077; "
	    "src=\"$1\"; dst=\"$2\"; symlink=\"$3\"; rdst=\"$4\"; rtoml=\"$5\"; expected_sha=\"$6\"; is_mac=\"$7\"; "
	    "dst_dir=\"$(dirname \"$dst\")\"; "
	    "if [ -L \"$dst_dir\" ] || [ -L \"$dst\" ]; then "
	    "  printf '%s\\n' 'refusing to update through symbolic link' >&2; exit 1; "
	    "fi; "
	    "mkdir -p \"$dst_dir\"; "
	    "tmp=\"${dst}.new.$$\"; rtmp=\"\"; "
	    "trap 'rm -f \"$tmp\"; [ -n \"$rtmp\" ] && rm -f \"$rtmp\"' EXIT INT TERM; "
	    "cp \"$src\" \"$tmp\"; "
	    "if command -v sha256sum >/dev/null 2>&1; then "
	    "  actual_sha=\"$(sha256sum \"$tmp\" | awk '{print $1}')\"; "
	    "elif command -v shasum >/dev/null 2>&1; then "
	    "  actual_sha=\"$(shasum -a 256 \"$tmp\" | awk '{print $1}')\"; "
	    "else "
	    "  printf '%s\\n' 'missing sha256sum/shasum for privileged update verification' >&2; exit 1; "
	    "fi; "
	    "if [ \"$actual_sha\" != \"$expected_sha\" ]; then "
	    "  printf '%s\\n' 'SHA-256 mismatch for staged binary during privileged update' >&2; exit 1; "
	    "fi; "
	    "chmod 0755 \"$tmp\"; "
	    "if [ \"$is_mac\" = \"1\" ] && command -v xattr >/dev/null 2>&1; then "
	    "  xattr -d com.apple.quarantine \"$tmp\" 2>/dev/null || true; "
	    "fi; "
	    "mv -f \"$tmp\" \"$dst\"; "
	    "if [ -n \"$symlink\" ]; then "
	    "  symlink_dir=\"$(dirname \"$symlink\")\"; "
	    "  if [ -L \"$symlink_dir\" ]; then "
	    "    printf '%s\\n' 'refusing to manage symlink inside symbolic link directory' >&2; exit 1; "
	    "  fi; "
	    "  mkdir -p \"$symlink_dir\"; "
	    "  if [ -e \"$symlink\" ] || [ -L \"$symlink\" ]; then "
	    "    if [ ! -L \"$symlink\" ]; then "
	    "      printf '%s\\n' 'refusing to overwrite non-symlink at symlink_path' >&2; exit 1; "
	    "    fi; "
	    "    cur_target=\"$(readlink \"$symlink\")\"; "
	    "    if [ \"$cur_target\" != \"$dst\" ]; then "
	    "      printf '%s\\n' 'refusing to overwrite symlink pointing elsewhere' >&2; exit 1; "
	    "    fi; "
	    "  else "
	    "    ln -s \"$dst\" \"$symlink\"; "
	    "  fi; "
	    "fi; "
	    "if [ -n \"$rdst\" ]; then "
	    "  rdst_dir=\"$(dirname \"$rdst\")\"; "
	    "  if [ -L \"$rdst_dir\" ] || [ -L \"$rdst\" ]; then "
	    "    printf '%s\\n' 'refusing to write receipt through symbolic link' >&2; exit 1; "
	    "  fi; "
	    "  mkdir -p \"$rdst_dir\"; "
	    "  rtmp=\"${rdst}.new.$$\"; "
	    "  printf '%s' \"$rtoml\" > \"$rtmp\"; "
	    "  chmod 0644 \"$rtmp\"; "
	    "  mv -f \"$rtmp\" \"$rdst\"; "
	    "fi";

	return {
	    "sudo",
	    "sh",
	    "-c",
	    std::string{kSudoUpdateCmd},
	    "rightstamp-update",
	    newBinaryPath.string(),
	    targetExe.string(),
	    receipt.symlinkPath.has_value() ? receipt.symlinkPath->string() : std::string{},
	    receipt.receiptPath.string(),
	    std::string{receiptToml},
	    std::string{expectedBinarySha256},
	    isMacOs ? "1" : "0",
	};
}

std::vector<std::string> buildUnixSudoUninstallArgs(
    const InstallReceipt& receipt, const std::filesystem::path& targetExe) {
	constexpr std::string_view kSudoUninstallCmd =
	    "set -eu; "
	    "symlink=\"$1\"; bin=\"$2\"; appdir=\"$3\"; receipt=\"$4\"; is_custom=\"$5\"; "
	    "bindir=\"$(dirname \"$bin\")\"; "
	    "if [ -L \"$bindir\" ]; then "
	    "  printf '%s\\n' 'refusing to uninstall through symbolic link bin_dir' >&2; exit 1; "
	    "fi; "
	    "if [ -n \"$appdir\" ] && [ -L \"$appdir\" ]; then "
	    "  printf '%s\\n' 'refusing to uninstall through symbolic link app_dir' >&2; exit 1; "
	    "fi; "
	    "if [ -n \"$symlink\" ] && [ -L \"$symlink\" ]; then "
	    "  target=\"$(readlink \"$symlink\")\"; "
	    "  case \"$target\" in "
	    "    /*) resolved=\"$target\" ;; "
	    "    *) resolved=\"$(dirname \"$symlink\")/$target\" ;; "
	    "  esac; "
	    "  if [ \"$resolved\" = \"$bin\" ]; then rm -f \"$symlink\"; fi; "
	    "fi; "
	    "if [ -e \"$bin\" ] && [ ! -L \"$bin\" ]; then rm -f \"$bin\"; fi; "
	    "if [ -n \"$receipt\" ] && [ -e \"$receipt\" ] && [ ! -L \"$receipt\" ]; then rm -f \"$receipt\"; fi; "
	    "if [ \"$is_custom\" != \"1\" ] && [ -n \"$appdir\" ]; then "
	    "  rmdir \"$bindir\" 2>/dev/null || true; "
	    "  rmdir \"$appdir\" 2>/dev/null || true; "
	    "  rmdir \"$(dirname \"$appdir\")\" 2>/dev/null || true; "
	    "fi";

	return {
	    "sudo",
	    "sh",
	    "-c",
	    std::string{kSudoUninstallCmd},
	    "rightstamp-uninstall",
	    receipt.symlinkPath.has_value() ? receipt.symlinkPath->string() : std::string{},
	    targetExe.string(),
	    receipt.appDir.string(),
	    receipt.receiptPath.string(),
	    receipt.scope == InstallScope::Custom ? "1" : "0",
	};
}

util::Result<void, std::string> removeStandaloneFilesDirect(
    const InstallReceipt& receipt, const std::filesystem::path& targetExe) {
	if (detail::isSymlinkOrReparsePoint(receipt.binDir)) {
		return util::Result<void, std::string>::err(
		    "refusing to uninstall through symbolic link directory '" + receipt.binDir.string() + "'");
	}
	if (!receipt.appDir.empty() && detail::isSymlinkOrReparsePoint(receipt.appDir)) {
		return util::Result<void, std::string>::err(
		    "refusing to uninstall through symbolic link directory '" + receipt.appDir.string() + "'");
	}

#ifndef _WIN32
	if (auto linkRes = removeMatchingUnixSymlink(receipt.symlinkPath, targetExe); !linkRes) {
		return linkRes;
	}
#endif

	if (auto binRes = removeKnownFileNoFollow(targetExe, "executable", true); !binRes) {
		return binRes;
	}

#ifdef _WIN32
	std::error_code ec;
	for (const std::wstring_view suffix : {std::wstring_view{L".old"}, std::wstring_view{L".new"}}) {
		const std::filesystem::path extra = targetExe.wstring() + std::wstring{suffix};
		if (!detail::isSymlinkOrReparsePoint(extra) && std::filesystem::is_regular_file(extra, ec) && !ec) {
			std::filesystem::remove(extra, ec);
		}
		ec.clear();
	}
#endif

	if (auto receiptRes = removeKnownFileNoFollow(receipt.receiptPath, "receipt", false); !receiptRes) {
		return receiptRes;
	}

	if (receipt.scope != InstallScope::Custom && !receipt.appDir.empty()) {
		removeDirIfEmptyNoFollow(receipt.binDir);
		removeDirIfEmptyNoFollow(receipt.appDir);
		removeDirIfEmptyNoFollow(receipt.appDir.parent_path());
	}

	return util::Result<void, std::string>::ok();
}

util::Result<std::filesystem::path, std::string> createPrivateTempDirectory(std::string_view prefix) {
	std::error_code ec;
	const std::filesystem::path base = std::filesystem::temp_directory_path(ec);
	if (ec) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "failed to locate temporary directory: " + ec.message());
	}

	for (int attempt = 0; attempt < kMaxDirCreateAttempts; ++attempt) {
		auto tokenRes = randomHexToken();
		if (!tokenRes) {
			return util::Result<std::filesystem::path, std::string>::err(tokenRes.error());
		}
		const std::filesystem::path dir = base / (std::string{prefix} + tokenRes.value());
#ifdef _WIN32
		const std::wstring dirWide = dir.wstring();
		if (CreateDirectoryW(dirWide.c_str(), nullptr) != FALSE) {
			return util::Result<std::filesystem::path, std::string>::ok(dir);
		}
		const DWORD err = GetLastError();
		if (err == ERROR_ALREADY_EXISTS) {
			continue;
		}
		return util::Result<std::filesystem::path, std::string>::err(
		    "failed to create temporary directory '" + dir.string() + "' (Win32 error " + std::to_string(err) + ")");
#else
		if (::mkdir(dir.c_str(), 0700) == 0) {
			return util::Result<std::filesystem::path, std::string>::ok(dir);
		}
		const int err = errno;
		if (err == EEXIST) {
			continue;
		}
		return util::Result<std::filesystem::path, std::string>::err(
		    "failed to create temporary directory '" + dir.string() + "': " + std::strerror(err));
#endif
	}

	return util::Result<std::filesystem::path, std::string>::err(
	    "failed to create unique temporary directory after repeated collisions");
}

} // namespace detail

} // namespace rightstamp::self
