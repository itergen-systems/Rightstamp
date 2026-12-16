#include "git/processRunner.hpp"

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
#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <map>
#include <thread>

namespace rightstamp::git {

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
	const bool needsQuotes =
		arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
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
			quoted.append(backslashes * 2 + 1, L'\\');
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
			cursor += entry.size() + 1;
			// Skip special Windows drive entries starting with '=' (e.g. "=C:=C:\...") at pos 0? Keep them intact.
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
	char buffer[4096];
	DWORD bytesRead = 0;
	while (ReadFile(pipe, buffer, sizeof(buffer), &bytesRead, nullptr) != 0 && bytesRead > 0) {
		data.append(buffer, static_cast<std::size_t>(bytesRead));
	}
	return data;
}

std::string formatWin32Error(DWORD errorCode) {
	return "Win32 error " + std::to_string(errorCode);
}

} // namespace

util::Result<ProcessOutput, std::string> runProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return util::Result<ProcessOutput, std::string>::err("process command cannot be empty");
	}

	SECURITY_ATTRIBUTES sa{};
	sa.nLength = sizeof(SECURITY_ATTRIBUTES);
	sa.bInheritHandle = TRUE;

	HANDLE stdoutReadRaw = nullptr;
	HANDLE stdoutWriteRaw = nullptr;
	if (CreatePipe(&stdoutReadRaw, &stdoutWriteRaw, &sa, 0) == 0) {
		return util::Result<ProcessOutput, std::string>::err("failed to create stdout pipe: " +
															 formatWin32Error(GetLastError()));
	}
	HandleGuard stdoutRead{stdoutReadRaw};
	HandleGuard stdoutWrite{stdoutWriteRaw};
	SetHandleInformation(stdoutRead.handle, HANDLE_FLAG_INHERIT, 0);

	HANDLE stderrReadRaw = nullptr;
	HANDLE stderrWriteRaw = nullptr;
	if (CreatePipe(&stderrReadRaw, &stderrWriteRaw, &sa, 0) == 0) {
		return util::Result<ProcessOutput, std::string>::err("failed to create stderr pipe: " +
															 formatWin32Error(GetLastError()));
	}
	HandleGuard stderrRead{stderrReadRaw};
	HandleGuard stderrWrite{stderrWriteRaw};
	SetHandleInformation(stderrRead.handle, HANDLE_FLAG_INHERIT, 0);

	HandleGuard nulInput{CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
									 FILE_ATTRIBUTE_NORMAL, nullptr)};

	STARTUPINFOW si{};
	si.cb = sizeof(STARTUPINFOW);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = (nulInput.handle != INVALID_HANDLE_VALUE) ? nulInput.handle : nullptr;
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

	const BOOL started = CreateProcessW(nullptr,
										cmdLine.data(),
										nullptr,
										nullptr,
										TRUE,
										creationFlags,
										envPtr,
										cwdPtr,
										&si,
										&pi);
	if (started == 0) {
		const DWORD err = GetLastError();
		return util::Result<ProcessOutput, std::string>::err("failed to execute '" + request.args.front() + "': " +
															 formatWin32Error(err));
	}

	HandleGuard processHandle{pi.hProcess};
	HandleGuard threadHandle{pi.hThread};

	// Close child ends in parent so ReadFile sees EOF when child exits.
	stdoutWrite.reset();
	stderrWrite.reset();
	nulInput.reset();

	std::string stderrData;
	std::thread stderrThread([&stderrData, handle = stderrRead.handle]() {
		stderrData = drainPipe(handle);
	});

	std::string stdoutData = drainPipe(stdoutRead.handle);
	stderrThread.join();

	WaitForSingleObject(processHandle.handle, INFINITE);

	DWORD rawExitCode = 1;
	GetExitCodeProcess(processHandle.handle, &rawExitCode);

	return util::Result<ProcessOutput, std::string>::ok(
		ProcessOutput{static_cast<int>(rawExitCode), std::move(stdoutData), std::move(stderrData)});
}

} // namespace rightstamp::git

#else

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace rightstamp::git {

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

	void reset(int replacement = -1) noexcept {
		if (fd >= 0) {
			::close(fd);
		}
		fd = replacement;
	}
};

} // namespace

util::Result<ProcessOutput, std::string> runProcess(const ProcessRequest& request) {
	if (request.args.empty()) {
		return util::Result<ProcessOutput, std::string>::err("process command cannot be empty");
	}

	int stdoutPipe[2]{-1, -1};
	if (::pipe(stdoutPipe) != 0) {
		return util::Result<ProcessOutput, std::string>::err(std::string{"failed to create stdout pipe: "} +
															 std::strerror(errno));
	}
	FdGuard stdoutRead{stdoutPipe[0]};
	FdGuard stdoutWrite{stdoutPipe[1]};

	int stderrPipe[2]{-1, -1};
	if (::pipe(stderrPipe) != 0) {
		return util::Result<ProcessOutput, std::string>::err(std::string{"failed to create stderr pipe: "} +
															 std::strerror(errno));
	}
	FdGuard stderrRead{stderrPipe[0]};
	FdGuard stderrWrite{stderrPipe[1]};

	const pid_t pid = ::fork();
	if (pid < 0) {
		return util::Result<ProcessOutput, std::string>::err(std::string{"fork failed: "} + std::strerror(errno));
	}

	if (pid == 0) {
		if (!request.workingDirectory.empty()) {
			if (::chdir(request.workingDirectory.c_str()) != 0) {
				::_exit(127);
			}
		}

		for (const auto& [key, val] : request.envOverrides) {
			::setenv(key.c_str(), val.c_str(), 1);
		}

		const int devNull = ::open("/dev/null", O_RDONLY);
		if (devNull >= 0) {
			::dup2(devNull, STDIN_FILENO);
			::close(devNull);
		}

		::dup2(stdoutWrite.fd, STDOUT_FILENO);
		::dup2(stderrWrite.fd, STDERR_FILENO);

		stdoutRead.reset();
		stdoutWrite.reset();
		stderrRead.reset();
		stderrWrite.reset();

		std::vector<char*> argv;
		argv.reserve(request.args.size() + 1);
		for (const std::string& arg : request.args) {
			argv.push_back(const_cast<char*>(arg.c_str()));
		}
		argv.push_back(nullptr);

		::execvp(argv[0], argv.data());
		::_exit(127);
	}

	stdoutWrite.reset();
	stderrWrite.reset();

	std::string stdoutData;
	std::string stderrData;
	bool stdoutOpen = true;
	bool stderrOpen = true;

	while (stdoutOpen || stderrOpen) {
		struct pollfd fds[2]{};
		nfds_t nfds = 0;
		std::optional<std::size_t> stdoutIdx;
		std::optional<std::size_t> stderrIdx;

		if (stdoutOpen) {
			stdoutIdx = static_cast<std::size_t>(nfds);
			fds[nfds].fd = stdoutRead.fd;
			fds[nfds].events = POLLIN;
			++nfds;
		}
		if (stderrOpen) {
			stderrIdx = static_cast<std::size_t>(nfds);
			fds[nfds].fd = stderrRead.fd;
			fds[nfds].events = POLLIN;
			++nfds;
		}

		const int ready = ::poll(fds, nfds, -1);
		if (ready < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}

		char buffer[4096];
		if (stdoutIdx.has_value() && (fds[*stdoutIdx].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0) {
			const ssize_t n = ::read(stdoutRead.fd, buffer, sizeof(buffer));
			if (n > 0) {
				stdoutData.append(buffer, static_cast<std::size_t>(n));
			} else {
				stdoutOpen = false;
			}
		}
		if (stderrIdx.has_value() && (fds[*stderrIdx].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0) {
			const ssize_t n = ::read(stderrRead.fd, buffer, sizeof(buffer));
			if (n > 0) {
				stderrData.append(buffer, static_cast<std::size_t>(n));
			} else {
				stderrOpen = false;
			}
		}
	}

	int status = 0;
	while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

	int exitCode = 1;
	if (WIFEXITED(status)) {
		exitCode = WEXITSTATUS(status);
	} else if (WIFSIGNALED(status)) {
		exitCode = 128 + WTERMSIG(status);
	}

	return util::Result<ProcessOutput, std::string>::ok(
		ProcessOutput{exitCode, std::move(stdoutData), std::move(stderrData)});
}

} // namespace rightstamp::git

#endif
