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

#include "util/processRunner.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <thread>
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on

namespace rightstamp::util {

namespace {

struct HandleGuard {
	HANDLE handle = nullptr;

	HandleGuard() = default;
	explicit HandleGuard(HANDLE raw) noexcept : handle(raw) {}

	~HandleGuard() {
		reset();
	}

	HandleGuard(const HandleGuard&) = delete;
	HandleGuard& operator=(const HandleGuard&) = delete;
	HandleGuard(HandleGuard&&) = delete;
	HandleGuard& operator=(HandleGuard&&) = delete;

	void reset(HANDLE replacement = nullptr) noexcept {
		if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
			CloseHandle(handle);
		}
		handle = replacement;
	}
};

std::wstring utf8ToWide(std::string_view utf8) {
	if (utf8.empty()) {
		return {};
	}
	const int required = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
	if (required <= 0) {
		return {};
	}
	std::wstring wide(static_cast<std::size_t>(required), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), required);
	return wide;
}

std::wstring quoteWindowsArg(std::wstring_view arg) {
	const bool needsQuotes = arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
	if (!needsQuotes) {
		return std::wstring{arg};
	}

	std::wstring quoted;
	quoted.push_back(L'"');

	for (std::size_t i = 0; i < arg.size(); ++i) {
		std::size_t backslashes = 0;
		while (i < arg.size() && arg[i] == L'\\') {
			++backslashes;
			++i;
		}

		if (i == arg.size()) {
			quoted.append(backslashes * 2, L'\\');
			break;
		}

		if (arg[i] == L'"') {
			quoted.append((backslashes * 2) + 1, L'\\');
			quoted.push_back(L'"');
		} else {
			quoted.append(backslashes, L'\\');
			quoted.push_back(arg[i]);
		}
	}

	quoted.push_back(L'"');
	return quoted;
}

std::wstring buildCommandLine(const std::vector<std::string>& args) {
	std::wstring cmd;
	for (std::size_t i = 0; i < args.size(); ++i) {
		if (i > 0) {
			cmd.push_back(L' ');
		}
		cmd.append(quoteWindowsArg(utf8ToWide(args[i])));
	}
	return cmd;
}

struct CaseInsensitiveWideLess {
	bool operator()(const std::wstring& lhs, const std::wstring& rhs) const {
		const std::size_t len = std::min(lhs.size(), rhs.size());
		for (std::size_t i = 0; i < len; ++i) {
			const auto a = std::towlower(lhs[i]);
			const auto b = std::towlower(rhs[i]);
			if (a != b) {
				return a < b;
			}
		}
		return lhs.size() < rhs.size();
	}
};

std::wstring buildEnvironmentBlock(const std::vector<std::pair<std::string, std::string>>& overrides) {
	std::map<std::wstring, std::wstring, CaseInsensitiveWideLess> envMap;

	if (wchar_t* rawEnv = GetEnvironmentStringsW(); rawEnv != nullptr) {
		const wchar_t* cursor = rawEnv;
		while (*cursor != L'\0') {
			const std::wstring_view entry{cursor};
			std::advance(cursor, static_cast<std::ptrdiff_t>(entry.size() + 1));
			const std::size_t eqPos = entry.find(L'=', entry.starts_with(L'=') ? 1 : 0);
			if (eqPos != std::wstring_view::npos) {
				envMap.insert_or_assign(std::wstring{entry.substr(0, eqPos)}, std::wstring{entry.substr(eqPos + 1)});
			}
		}
		FreeEnvironmentStringsW(rawEnv);
	}

	for (const auto& [key, val] : overrides) {
		envMap.insert_or_assign(utf8ToWide(key), utf8ToWide(val));
	}

	std::wstring block;
	for (const auto& [key, val] : envMap) {
		block.append(key);
		block.push_back(L'=');
		block.append(val);
		block.push_back(L'\0');
	}
	block.push_back(L'\0');
	return block;
}

std::string drainPipe(HANDLE pipe) {
	std::string data;
	std::array<char, 4096> buffer{};
	DWORD bytesRead = 0;
	while (
	    ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &bytesRead, nullptr) != 0 && bytesRead > 0) {
		data.append(buffer.data(), static_cast<std::size_t>(bytesRead));
	}
	return data;
}

void writePipeAll(HANDLE pipe, std::string_view data) {
	constexpr std::size_t kWriteChunkBytes = 4096U;
	while (!data.empty()) {
		const auto toWrite = static_cast<DWORD>(std::min(data.size(), kWriteChunkBytes));
		DWORD bytesWritten = 0U;
		if (WriteFile(pipe, data.data(), toWrite, &bytesWritten, nullptr) == 0 || bytesWritten == 0U) {
			break;
		}
		data.remove_prefix(static_cast<std::size_t>(bytesWritten));
	}
}

std::string formatWin32Error(DWORD errorCode) {
	return "Win32 error " + std::to_string(errorCode);
}

std::wstring readEnvironmentVariable(const wchar_t* name) {
	std::wstring value;
	DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
	while (needed != 0) {
		value.assign(static_cast<std::size_t>(needed), L'\0');
		const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
		if (written < needed) {
			value.resize(static_cast<std::size_t>(written));
			return value;
		}
		needed = written; // variable grew between the two calls; retry with the new size
	}
	return {};
}

bool isExistingFile(const std::wstring& path) {
	const DWORD attrs = GetFileAttributesW(path.c_str());
	return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool hasDirectoryComponent(std::wstring_view command) {
	return command.find_first_of(L"\\/:") != std::wstring_view::npos;
}

/// Resolves a bare command name (e.g. `git`) to an absolute executable path using only the
/// absolute directories listed in PATH.
///
/// CreateProcessW's own search looks in the parent's current directory before PATH. Rightstamp
/// runs inside repositories whose contents it does not trust, so that search would let a
/// repository supply its own `git.exe`. Relative and empty PATH entries are skipped for the
/// same reason: they resolve against the current directory.
std::optional<std::wstring> resolveOnPath(std::wstring_view command) {
	std::wstring fileName{command};
	if (fileName.find(L'.') == std::wstring::npos) {
		fileName.append(L".exe");
	}

	const std::wstring pathVar = readEnvironmentVariable(L"PATH");
	std::size_t start = 0;
	while (start <= pathVar.size()) {
		std::size_t end = pathVar.find(L';', start);
		if (end == std::wstring::npos) {
			end = pathVar.size();
		}
		std::wstring_view entry = std::wstring_view{pathVar}.substr(start, end - start);
		start = end + 1;

		while (!entry.empty() && (entry.front() == L'"' || entry.front() == L' ')) {
			entry.remove_prefix(1);
		}
		while (!entry.empty() && (entry.back() == L'"' || entry.back() == L' ')) {
			entry.remove_suffix(1);
		}
		if (entry.empty()) {
			continue;
		}

		const std::filesystem::path dir{entry};
		if (!dir.is_absolute()) {
			continue;
		}
		std::wstring candidate = (dir / fileName).wstring();
		if (isExistingFile(candidate)) {
			return candidate;
		}
	}
	return std::nullopt;
}

Result<std::wstring, std::string> resolveApplicationPath(std::string_view command) {
	const std::wstring commandWide = utf8ToWide(command);
	if (hasDirectoryComponent(commandWide)) {
		return Result<std::wstring, std::string>::ok(std::wstring{});
	}
	auto resolved = resolveOnPath(commandWide);
	if (!resolved.has_value()) {
		return Result<std::wstring, std::string>::err(
		    "failed to execute '" + std::string{command} + "': not found in any absolute PATH directory");
	}
	return Result<std::wstring, std::string>::ok(std::move(*resolved));
}

} // namespace

Result<ProcessOutput, std::string> runProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return Result<ProcessOutput, std::string>::err("process command cannot be empty");
	}

	auto appPathRes = resolveApplicationPath(request.args.front());
	if (!appPathRes) {
		return Result<ProcessOutput, std::string>::err(std::move(appPathRes).error());
	}
	const std::wstring applicationPath = std::move(appPathRes).value();
	const wchar_t* applicationPtr = applicationPath.empty() ? nullptr : applicationPath.c_str();

	SetEnvironmentVariableW(L"NoDefaultCurrentDirectoryInExePath", L"1");

	SECURITY_ATTRIBUTES sa{};
	sa.nLength = sizeof(SECURITY_ATTRIBUTES);
	sa.bInheritHandle = TRUE;

	HANDLE stdoutReadRaw = nullptr;
	HANDLE stdoutWriteRaw = nullptr;
	if (CreatePipe(&stdoutReadRaw, &stdoutWriteRaw, &sa, 0) == 0) {
		return Result<ProcessOutput, std::string>::err(
		    "failed to create stdout pipe: " + formatWin32Error(GetLastError()));
	}
	HandleGuard stdoutRead{stdoutReadRaw};
	HandleGuard stdoutWrite{stdoutWriteRaw};
	SetHandleInformation(stdoutRead.handle, HANDLE_FLAG_INHERIT, 0);

	HANDLE stderrReadRaw = nullptr;
	HANDLE stderrWriteRaw = nullptr;
	if (CreatePipe(&stderrReadRaw, &stderrWriteRaw, &sa, 0) == 0) {
		return Result<ProcessOutput, std::string>::err(
		    "failed to create stderr pipe: " + formatWin32Error(GetLastError()));
	}
	HandleGuard stderrRead{stderrReadRaw};
	HandleGuard stderrWrite{stderrWriteRaw};
	SetHandleInformation(stderrRead.handle, HANDLE_FLAG_INHERIT, 0);

	HandleGuard stdinRead;
	HandleGuard stdinWrite;
	HandleGuard nulInput;
	if (request.stdinData.has_value()) {
		HANDLE stdinReadRaw = nullptr;
		HANDLE stdinWriteRaw = nullptr;
		if (CreatePipe(&stdinReadRaw, &stdinWriteRaw, &sa, 0) == 0) {
			return Result<ProcessOutput, std::string>::err(
			    "failed to create stdin pipe: " + formatWin32Error(GetLastError()));
		}
		stdinRead.reset(stdinReadRaw);
		stdinWrite.reset(stdinWriteRaw);
		if (SetHandleInformation(stdinWrite.handle, HANDLE_FLAG_INHERIT, 0) == 0) {
			return Result<ProcessOutput, std::string>::err(
			    "failed to configure stdin pipe handle: " + formatWin32Error(GetLastError()));
		}
	} else {
		nulInput.reset(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
		    FILE_ATTRIBUTE_NORMAL, nullptr));
	}

	STARTUPINFOW si{};
	si.cb = sizeof(STARTUPINFOW);
	si.dwFlags = STARTF_USESTDHANDLES;
	if (request.stdinData.has_value()) {
		si.hStdInput = stdinRead.handle;
	} else {
		si.hStdInput = (nulInput.handle != INVALID_HANDLE_VALUE) ? nulInput.handle : nullptr;
	}
	si.hStdOutput = stdoutWrite.handle;
	si.hStdError = stderrWrite.handle;

	PROCESS_INFORMATION pi{};
	std::wstring cmdLine = buildCommandLine(request.args);

	std::wstring cwdWide;
	const wchar_t* cwdPtr = nullptr;
	if (!request.workingDirectory.empty()) {
		cwdWide = request.workingDirectory.wstring();
		cwdPtr = cwdWide.c_str();
	}

	std::wstring envBlock;
	void* envPtr = nullptr;
	DWORD creationFlags = CREATE_NO_WINDOW;
	if (!request.envOverrides.empty()) {
		envBlock = buildEnvironmentBlock(request.envOverrides);
		envPtr = envBlock.data();
		creationFlags |= CREATE_UNICODE_ENVIRONMENT;
	}

	const BOOL started =
	    CreateProcessW(applicationPtr, cmdLine.data(), nullptr, nullptr, TRUE, creationFlags, envPtr, cwdPtr, &si, &pi);
	if (started == 0) {
		const DWORD err = GetLastError();
		return Result<ProcessOutput, std::string>::err(
		    "failed to execute '" + request.args.front() + "': " + formatWin32Error(err));
	}

	HandleGuard processHandle{pi.hProcess};
	HandleGuard threadHandle{pi.hThread};

	stdinRead.reset();
	stdoutWrite.reset();
	stderrWrite.reset();
	nulInput.reset();

	std::thread stdinThread;
	if (request.stdinData.has_value()) {
		if (request.stdinData->empty()) {
			stdinWrite.reset();
		} else {
			stdinThread = std::thread([&stdinWrite, inputView = std::string_view{*request.stdinData}]() {
				writePipeAll(stdinWrite.handle, inputView);
				stdinWrite.reset();
			});
		}
	}

	std::string stderrData;
	std::thread stderrThread([&stderrData, handle = stderrRead.handle]() { stderrData = drainPipe(handle); });

	std::string stdoutData = drainPipe(stdoutRead.handle);
	stderrThread.join();

	WaitForSingleObject(processHandle.handle, INFINITE);

	if (stdinThread.joinable()) {
		stdinThread.join();
	}

	DWORD rawExitCode = 1;
	GetExitCodeProcess(processHandle.handle, &rawExitCode);

	return Result<ProcessOutput, std::string>::ok(ProcessOutput{
	    .exitCode = static_cast<int>(rawExitCode),
	    .stdoutData = std::move(stdoutData),
	    .stderrData = std::move(stderrData),
	});
}

Result<int, std::string> runInteractiveProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return Result<int, std::string>::err("process command cannot be empty");
	}

	auto appPathRes = resolveApplicationPath(request.args.front());
	if (!appPathRes) {
		return Result<int, std::string>::err(std::move(appPathRes).error());
	}
	const std::wstring applicationPath = std::move(appPathRes).value();
	const wchar_t* applicationPtr = applicationPath.empty() ? nullptr : applicationPath.c_str();

	SetEnvironmentVariableW(L"NoDefaultCurrentDirectoryInExePath", L"1");

	STARTUPINFOW si{};
	si.cb = sizeof(STARTUPINFOW);

	PROCESS_INFORMATION pi{};
	std::wstring cmdLine = buildCommandLine(request.args);

	std::wstring cwdWide;
	const wchar_t* cwdPtr = nullptr;
	if (!request.workingDirectory.empty()) {
		cwdWide = request.workingDirectory.wstring();
		cwdPtr = cwdWide.c_str();
	}

	std::wstring envBlock;
	void* envPtr = nullptr;
	DWORD creationFlags = 0;
	if (!request.envOverrides.empty()) {
		envBlock = buildEnvironmentBlock(request.envOverrides);
		envPtr = envBlock.data();
		creationFlags |= CREATE_UNICODE_ENVIRONMENT;
	}

	const BOOL started =
	    CreateProcessW(applicationPtr, cmdLine.data(), nullptr, nullptr, TRUE, creationFlags, envPtr, cwdPtr, &si, &pi);
	if (started == 0) {
		return Result<int, std::string>::err(
		    "failed to execute '" + request.args.front() + "': " + formatWin32Error(GetLastError()));
	}

	HandleGuard processHandle{pi.hProcess};
	HandleGuard threadHandle{pi.hThread};

	WaitForSingleObject(processHandle.handle, INFINITE);

	DWORD rawExitCode = 1;
	GetExitCodeProcess(processHandle.handle, &rawExitCode);
	return Result<int, std::string>::ok(static_cast<int>(rawExitCode));
}

Result<void, std::string> spawnDetachedProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return Result<void, std::string>::err("process command cannot be empty");
	}

	auto appPathRes = resolveApplicationPath(request.args.front());
	if (!appPathRes) {
		return Result<void, std::string>::err(std::move(appPathRes).error());
	}
	const std::wstring applicationPath = std::move(appPathRes).value();
	const wchar_t* applicationPtr = applicationPath.empty() ? nullptr : applicationPath.c_str();

	SetEnvironmentVariableW(L"NoDefaultCurrentDirectoryInExePath", L"1");

	STARTUPINFOW si{};
	si.cb = sizeof(STARTUPINFOW);

	PROCESS_INFORMATION pi{};
	std::wstring cmdLine = buildCommandLine(request.args);

	std::wstring cwdWide;
	const wchar_t* cwdPtr = nullptr;
	if (!request.workingDirectory.empty()) {
		cwdWide = request.workingDirectory.wstring();
		cwdPtr = cwdWide.c_str();
	}

	std::wstring envBlock;
	void* envPtr = nullptr;
	DWORD creationFlags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW;
	if (!request.envOverrides.empty()) {
		envBlock = buildEnvironmentBlock(request.envOverrides);
		envPtr = envBlock.data();
		creationFlags |= CREATE_UNICODE_ENVIRONMENT;
	}

	const BOOL started = CreateProcessW(
	    applicationPtr, cmdLine.data(), nullptr, nullptr, FALSE, creationFlags, envPtr, cwdPtr, &si, &pi);
	if (started == 0) {
		return Result<void, std::string>::err(
		    "failed to spawn detached process '" + request.args.front() + "': " + formatWin32Error(GetLastError()));
	}

	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return Result<void, std::string>::ok();
}

Result<int, std::string> runElevatedWindowsProcess(
    const std::filesystem::path& executablePath, const std::vector<std::string>& args, bool waitForExit) {
	const std::wstring fileWide = executablePath.wstring();
	const std::wstring paramsWide = buildCommandLine(args);

	SHELLEXECUTEINFOW sei{};
	sei.cbSize = sizeof(SHELLEXECUTEINFOW);
	sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
	sei.lpVerb = L"runas";
	sei.lpFile = fileWide.c_str();
	sei.lpParameters = paramsWide.c_str();
	sei.nShow = SW_HIDE;

	if (ShellExecuteExW(&sei) == FALSE) {
		const DWORD err = GetLastError();
		if (err == ERROR_CANCELLED) {
			return Result<int, std::string>::err("Administrator elevation was cancelled by the user");
		}
		return Result<int, std::string>::err("failed to launch elevated process: " + formatWin32Error(err));
	}

	HandleGuard processHandle{sei.hProcess};
	if (!waitForExit || processHandle.handle == nullptr) {
		return Result<int, std::string>::ok(0);
	}

	WaitForSingleObject(processHandle.handle, INFINITE);
	DWORD rawExitCode = 1;
	GetExitCodeProcess(processHandle.handle, &rawExitCode);
	return Result<int, std::string>::ok(static_cast<int>(rawExitCode));
}

} // namespace rightstamp::util

#else

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace rightstamp::util {

namespace {

struct FdGuard {
	int fd = -1;

	FdGuard() = default;
	explicit FdGuard(int raw) noexcept : fd(raw) {}

	~FdGuard() {
		reset();
	}

	FdGuard(const FdGuard&) = delete;
	FdGuard& operator=(const FdGuard&) = delete;
	FdGuard(FdGuard&&) = delete;
	FdGuard& operator=(FdGuard&&) = delete;

	void reset(int replacement = -1) noexcept {
		if (fd >= 0) {
			::close(fd);
		}
		fd = replacement;
	}
};

class ScopedSigpipeBlock {
  public:
	ScopedSigpipeBlock() noexcept {
		sigemptyset(&sigpipeSet);
		sigaddset(&sigpipeSet, SIGPIPE);
		if (::pthread_sigmask(SIG_BLOCK, &sigpipeSet, &oldMask) == 0) {
			active = true;
			wasBlocked = (sigismember(&oldMask, SIGPIPE) == 1);
		}
	}

	~ScopedSigpipeBlock() {
		if (!active) {
			return;
		}
		if (sawEpipe && !wasBlocked) {
			sigset_t pending{};
			if (::sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 1) {
				int sig = 0;
				(void)::sigwait(&sigpipeSet, &sig);
			}
		}
		(void)::pthread_sigmask(SIG_SETMASK, &oldMask, nullptr);
	}

	ScopedSigpipeBlock(const ScopedSigpipeBlock&) = delete;
	ScopedSigpipeBlock& operator=(const ScopedSigpipeBlock&) = delete;
	ScopedSigpipeBlock(ScopedSigpipeBlock&&) = delete;
	ScopedSigpipeBlock& operator=(ScopedSigpipeBlock&&) = delete;

	void markEpipe() noexcept {
		sawEpipe = true;
	}

  private:
	sigset_t sigpipeSet{};
	sigset_t oldMask{};
	bool active = false;
	bool wasBlocked = false;
	bool sawEpipe = false;
};

[[noreturn]] void execWithArgs(const ProcessRequest& request) {
	if (!request.workingDirectory.empty()) {
		if (::chdir(request.workingDirectory.c_str()) != 0) {
			::_exit(127);
		}
	}

	for (const auto& [key, val] : request.envOverrides) {
		::setenv(key.c_str(), val.c_str(), 1);
	}

	std::vector<std::string> mutableArgs = request.args;
	std::vector<char*> argv;
	argv.reserve(mutableArgs.size() + 1);
	for (std::string& arg : mutableArgs) {
		argv.push_back(arg.data());
	}
	argv.push_back(nullptr);

	::execvp(argv.front(), argv.data());
	::_exit(127);
}

[[noreturn]] void execChildProcess(const ProcessRequest& request, FdGuard& stdinRead, FdGuard& stdinWrite,
    FdGuard& stdoutRead, FdGuard& stdoutWrite, FdGuard& stderrRead, FdGuard& stderrWrite) {
	if (stdinRead.fd >= 0) {
		if (stdinRead.fd != STDIN_FILENO) {
			::dup2(stdinRead.fd, STDIN_FILENO);
		} else {
			stdinRead.fd = -1;
		}
	} else {
		const int devNull = ::open("/dev/null", O_RDONLY);
		if (devNull >= 0 && devNull != STDIN_FILENO) {
			::dup2(devNull, STDIN_FILENO);
			::close(devNull);
		}
	}

	::dup2(stdoutWrite.fd, STDOUT_FILENO);
	::dup2(stderrWrite.fd, STDERR_FILENO);

	stdinRead.reset();
	stdinWrite.reset();
	stdoutRead.reset();
	stdoutWrite.reset();
	stderrRead.reset();
	stderrWrite.reset();

	execWithArgs(request);
}

bool readPipeChunk(int fd, std::string& dest) {
	std::array<char, 4096> buffer{};
	const ssize_t bytesRead = ::read(fd, buffer.data(), buffer.size());
	if (bytesRead > 0) {
		dest.append(buffer.data(), static_cast<std::size_t>(bytesRead));
		return true;
	}
	return bytesRead < 0 && errno == EINTR;
}

bool writePipeChunk(int fd, std::string_view& remaining, ScopedSigpipeBlock& sigpipeGuard) {
	const ssize_t written = ::write(fd, remaining.data(), remaining.size());
	if (written > 0) {
		remaining.remove_prefix(static_cast<std::size_t>(written));
		return !remaining.empty();
	}
	if (written < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
			return true;
		}
		if (errno == EPIPE) {
			sigpipeGuard.markEpipe();
		}
	}
	return false;
}

void configureStdinPipe(FdGuard& stdinWrite, std::string_view stdinRemaining) {
	if (stdinWrite.fd < 0) {
		return;
	}
	if (stdinRemaining.empty()) {
		stdinWrite.reset();
		return;
	}
	const int flags = ::fcntl(stdinWrite.fd, F_GETFL, 0);
	if (flags >= 0) {
		(void)::fcntl(stdinWrite.fd, F_SETFL, flags | O_NONBLOCK);
	}
}

std::size_t addPollFd(std::array<pollfd, 3>& fds, nfds_t& nfds, int fd, short events) {
	const auto idx = static_cast<std::size_t>(nfds);
	fds.at(idx).fd = fd;
	fds.at(idx).events = events;
	++nfds;
	return idx;
}

void handleStdinPollEvent(
    short revents, FdGuard& stdinWrite, std::string_view& stdinRemaining, ScopedSigpipeBlock& sigpipeGuard) {
	if ((revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
		stdinWrite.reset();
		return;
	}
	if ((revents & POLLOUT) != 0 && !writePipeChunk(stdinWrite.fd, stdinRemaining, sigpipeGuard)) {
		stdinWrite.reset();
	}
}

bool drainIfReadable(const std::array<pollfd, 3>& fds, std::optional<std::size_t> idx, int fd, std::string& dest) {
	constexpr short readableMask = POLLIN | POLLHUP | POLLERR | POLLNVAL;
	if (!idx.has_value()) {
		return false;
	}
	if ((fds.at(*idx).revents & readableMask) == 0) {
		return true;
	}
	return readPipeChunk(fd, dest);
}

void pumpPipesPoll(FdGuard& stdinWrite, std::string_view stdinRemaining, int stdoutFd, int stderrFd,
    std::string& stdoutData, std::string& stderrData) {
	configureStdinPipe(stdinWrite, stdinRemaining);
	ScopedSigpipeBlock sigpipeGuard;

	bool stdoutOpen = true;
	bool stderrOpen = true;

	while (stdinWrite.fd >= 0 || stdoutOpen || stderrOpen) {
		std::array<pollfd, 3> fds{};
		nfds_t nfds = 0;
		std::optional<std::size_t> stdinIdx;
		std::optional<std::size_t> stdoutIdx;
		std::optional<std::size_t> stderrIdx;

		if (stdinWrite.fd >= 0) {
			stdinIdx = addPollFd(fds, nfds, stdinWrite.fd, POLLOUT);
		}
		if (stdoutOpen) {
			stdoutIdx = addPollFd(fds, nfds, stdoutFd, POLLIN);
		}
		if (stderrOpen) {
			stderrIdx = addPollFd(fds, nfds, stderrFd, POLLIN);
		}

		const int ready = ::poll(fds.data(), nfds, -1);
		if (ready < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}

		if (stdinIdx.has_value()) {
			handleStdinPollEvent(fds.at(*stdinIdx).revents, stdinWrite, stdinRemaining, sigpipeGuard);
		}
		stdoutOpen = drainIfReadable(fds, stdoutIdx, stdoutFd, stdoutData);
		stderrOpen = drainIfReadable(fds, stderrIdx, stderrFd, stderrData);
	}

	stdinWrite.reset();
}

int waitForChild(pid_t pid) {
	int status = 0;
	while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	if (WIFSIGNALED(status)) {
		return 128 + WTERMSIG(status);
	}
	return 1;
}

} // namespace

Result<ProcessOutput, std::string> runProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return Result<ProcessOutput, std::string>::err("process command cannot be empty");
	}

	FdGuard stdinRead;
	FdGuard stdinWrite;
	if (request.stdinData.has_value()) {
		std::array<int, 2> stdinPipe{-1, -1};
		if (::pipe(stdinPipe.data()) != 0) {
			return Result<ProcessOutput, std::string>::err(
			    std::string{"failed to create stdin pipe: "} + std::strerror(errno));
		}
		stdinRead.reset(stdinPipe[0]);
		stdinWrite.reset(stdinPipe[1]);
	}

	std::array<int, 2> stdoutPipe{-1, -1};
	if (::pipe(stdoutPipe.data()) != 0) {
		return Result<ProcessOutput, std::string>::err(
		    std::string{"failed to create stdout pipe: "} + std::strerror(errno));
	}
	FdGuard stdoutRead{stdoutPipe[0]};
	FdGuard stdoutWrite{stdoutPipe[1]};

	std::array<int, 2> stderrPipe{-1, -1};
	if (::pipe(stderrPipe.data()) != 0) {
		return Result<ProcessOutput, std::string>::err(
		    std::string{"failed to create stderr pipe: "} + std::strerror(errno));
	}
	FdGuard stderrRead{stderrPipe[0]};
	FdGuard stderrWrite{stderrPipe[1]};

	const pid_t pid = ::fork();
	if (pid < 0) {
		return Result<ProcessOutput, std::string>::err(std::string{"fork failed: "} + std::strerror(errno));
	}

	if (pid == 0) {
		execChildProcess(request, stdinRead, stdinWrite, stdoutRead, stdoutWrite, stderrRead, stderrWrite);
	}

	stdinRead.reset();
	stdoutWrite.reset();
	stderrWrite.reset();

	std::string stdoutData;
	std::string stderrData;
	const std::string_view stdinView =
	    request.stdinData.has_value() ? std::string_view{*request.stdinData} : std::string_view{};
	pumpPipesPoll(stdinWrite, stdinView, stdoutRead.fd, stderrRead.fd, stdoutData, stderrData);

	const int exitCode = waitForChild(pid);
	return Result<ProcessOutput, std::string>::ok(ProcessOutput{
	    .exitCode = exitCode,
	    .stdoutData = std::move(stdoutData),
	    .stderrData = std::move(stderrData),
	});
}

Result<int, std::string> runInteractiveProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return Result<int, std::string>::err("process command cannot be empty");
	}

	const pid_t pid = ::fork();
	if (pid < 0) {
		return Result<int, std::string>::err(std::string{"fork failed: "} + std::strerror(errno));
	}
	if (pid == 0) {
		execWithArgs(request);
	}
	return Result<int, std::string>::ok(waitForChild(pid));
}

Result<void, std::string> spawnDetachedProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return Result<void, std::string>::err("process command cannot be empty");
	}

	const pid_t pid = ::fork();
	if (pid < 0) {
		return Result<void, std::string>::err(std::string{"fork failed: "} + std::strerror(errno));
	}
	if (pid == 0) {
		(void)::setsid();
		const int devNull = ::open("/dev/null", O_RDWR);
		if (devNull >= 0) {
			::dup2(devNull, STDIN_FILENO);
			::dup2(devNull, STDOUT_FILENO);
			::dup2(devNull, STDERR_FILENO);
			if (devNull > STDERR_FILENO) {
				::close(devNull);
			}
		}
		execWithArgs(request);
	}
	return Result<void, std::string>::ok();
}

} // namespace rightstamp::util

#endif
