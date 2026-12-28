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
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <istream>
#include <optional>
#include <ostream>
#include <random>
#include <sstream>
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
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace rightstamp::self {

namespace {

constexpr std::string_view kReleaseRepo = "itergen-systems/Rightstamp";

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

bool isHex64(std::string_view digest) {
	if (digest.size() != 64U) {
		return false;
	}
	return std::ranges::all_of(digest, [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)) != 0; });
}

std::string readEnvString(const char* name) {
#ifdef _WIN32
	const int wideLen = MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
	if (wideLen <= 1) {
		return {};
	}
	std::wstring wideName(static_cast<std::size_t>(wideLen - 1), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, name, -1, wideName.data(), wideLen);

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

	const int utf8Len =
	    WideCharToMultiByte(CP_UTF8, 0, wideVal.data(), static_cast<int>(wideVal.size()), nullptr, 0, nullptr, nullptr);
	if (utf8Len <= 0) {
		return {};
	}
	std::string utf8(static_cast<std::size_t>(utf8Len), '\0');
	WideCharToMultiByte(
	    CP_UTF8, 0, wideVal.data(), static_cast<int>(wideVal.size()), utf8.data(), utf8Len, nullptr, nullptr);
	return utf8;
#else
	const char* raw = std::getenv(name);
	return raw != nullptr ? std::string{raw} : std::string{};
#endif
}

std::string randomHexSuffix() {
	std::random_device rd;
	const auto now = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
	std::mt19937_64 gen(now ^ (static_cast<std::uint64_t>(rd()) << 32U) ^ static_cast<std::uint64_t>(rd()));
	const std::uint64_t val = gen();
	constexpr std::string_view hex = "0123456789abcdef";
	std::string out;
	out.reserve(16U);
	for (int shift = 60; shift >= 0; shift -= 4) {
		out.push_back(hex[static_cast<std::size_t>((val >> static_cast<unsigned int>(shift)) & 0xFU)]);
	}
	return out;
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

util::Result<std::filesystem::path, std::string> createTempDirectory(std::string_view prefix) {
	std::error_code ec;
	const std::filesystem::path base = std::filesystem::temp_directory_path(ec);
	if (ec) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "failed to locate temporary directory: " + ec.message());
	}
	const std::filesystem::path dir = base / (std::string{prefix} + randomHexSuffix());
	if (!std::filesystem::create_directories(dir, ec) || ec) {
		return util::Result<std::filesystem::path, std::string>::err(
		    "failed to create temporary directory '" + dir.string() + "': " + ec.message());
	}
	return util::Result<std::filesystem::path, std::string>::ok(dir);
}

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
	std::error_code ec;
	if (path.has_parent_path()) {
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

constexpr std::string_view kWindowsElevatedUpdateScript = R"ps1(
param(
	[int]$ParentPid,
	[string]$SourceExe,
	[string]$TargetExe,
	[string]$ReceiptSource,
	[string]$ReceiptTarget,
	[string]$StatusFile
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
try {
	$targetDir = Split-Path -Parent $TargetExe
	New-Item -ItemType Directory -Path $targetDir -Force | Out-Null
	$oldExe = "$TargetExe.old"
	if (Test-Path -LiteralPath $oldExe) {
		Remove-Item -LiteralPath $oldExe -Force -ErrorAction SilentlyContinue
	}
	if (Test-Path -LiteralPath $TargetExe) {
		Move-Item -LiteralPath $TargetExe -Destination $oldExe -Force
	}
	Copy-Item -LiteralPath $SourceExe -Destination $TargetExe -Force
	if (-not [string]::IsNullOrEmpty($ReceiptSource) -and -not [string]::IsNullOrEmpty($ReceiptTarget)) {
		$receiptDir = Split-Path -Parent $ReceiptTarget
		New-Item -ItemType Directory -Path $receiptDir -Force | Out-Null
		Copy-Item -LiteralPath $ReceiptSource -Destination $ReceiptTarget -Force
	}
	if (Test-Path -LiteralPath $oldExe) {
		$env:RIGHTSTAMP_OLD_EXE = $oldExe
		$cleanupCmd = "Wait-Process -Id $ParentPid -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 150; Remove-Item -LiteralPath `$env:RIGHTSTAMP_OLD_EXE -Force -ErrorAction SilentlyContinue"
		Start-Process -FilePath (Get-Process -Id $PID).Path -WindowStyle Hidden -ArgumentList @('-NoProfile', '-NonInteractive', '-Command', $cleanupCmd) | Out-Null
	}
	Set-Content -LiteralPath $StatusFile -Value 'OK' -Encoding UTF8
} catch {
	Set-Content -LiteralPath $StatusFile -Value ("ERR:" + $_.Exception.Message) -Encoding UTF8
	exit 1
}
)ps1";

constexpr std::string_view kWindowsUninstallScript = R"ps1(
param(
	[int]$ParentPid,
	[string]$AppDir,
	[string]$VendorDir,
	[string]$ExePath,
	[string]$ReceiptPath,
	[string]$BinDir,
	[string]$RegScope,
	[int]$IsCustom,
	[int]$ModifyPath
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'SilentlyContinue'

try {
	Wait-Process -Id $ParentPid -Timeout 15 -ErrorAction SilentlyContinue
} catch {}

Start-Sleep -Milliseconds 200

for ($attempt = 0; $attempt -lt 12; $attempt++) {
	$done = $true
	if ($IsCustom -eq 1) {
		if (Test-Path -LiteralPath $ExePath) {
			Remove-Item -LiteralPath $ExePath -Force -ErrorAction SilentlyContinue
		}
		if (Test-Path -LiteralPath "$ExePath.old") {
			Remove-Item -LiteralPath "$ExePath.old" -Force -ErrorAction SilentlyContinue
		}
		if (-not [string]::IsNullOrEmpty($ReceiptPath) -and (Test-Path -LiteralPath $ReceiptPath)) {
			Remove-Item -LiteralPath $ReceiptPath -Force -ErrorAction SilentlyContinue
		}
		if (Test-Path -LiteralPath $ExePath) {
			$done = $false
		}
	} else {
		if (-not [string]::IsNullOrEmpty($AppDir) -and (Test-Path -LiteralPath $AppDir)) {
			Remove-Item -LiteralPath $AppDir -Recurse -Force -ErrorAction SilentlyContinue
		}
		if (-not [string]::IsNullOrEmpty($AppDir) -and (Test-Path -LiteralPath $AppDir)) {
			$done = $false
		}
	}
	if ($done) {
		break
	}
	Start-Sleep -Milliseconds 250
}

if ($IsCustom -eq 0 -and -not [string]::IsNullOrEmpty($VendorDir) -and (Test-Path -LiteralPath $VendorDir)) {
	$remaining = @(Get-ChildItem -LiteralPath $VendorDir -Force -ErrorAction SilentlyContinue)
	if ($remaining.Count -eq 0) {
		Remove-Item -LiteralPath $VendorDir -Force -ErrorAction SilentlyContinue
	}
}

if ($ModifyPath -eq 1 -and $IsCustom -eq 0 -and -not [string]::IsNullOrEmpty($BinDir)) {
	try {
		$normalized = $BinDir.TrimEnd('\')
		$current = [Environment]::GetEnvironmentVariable('Path', $RegScope)
		if (-not [string]::IsNullOrEmpty($current)) {
			$entries = @($current -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
			$remainingEntries = @($entries | Where-Object { $_.TrimEnd('\') -ine $normalized })
			if ($remainingEntries.Count -ne $entries.Count) {
				[Environment]::SetEnvironmentVariable('Path', ($remainingEntries -join ';'), $RegScope)
				try {
					if (-not ('RightstampNative.EnvBroadcast' -as [type])) {
						Add-Type -Namespace 'RightstampNative' -Name 'EnvBroadcast' -MemberDefinition @'
							[System.Runtime.InteropServices.DllImport("user32.dll", SetLastError = true, CharSet = System.Runtime.InteropServices.CharSet.Auto)]
							public static extern System.IntPtr SendMessageTimeout(
								System.IntPtr hWnd, uint Msg, System.UIntPtr wParam, string lParam,
								uint fuFlags, uint uTimeout, out System.UIntPtr lpdwResult);
'@
					}
					$res = [System.UIntPtr]::Zero
					[void][RightstampNative.EnvBroadcast]::SendMessageTimeout(
						[System.IntPtr]0xffff, 0x001A, [System.UIntPtr]::Zero, 'Environment', 0x0002, 2000, [ref]$res
					)
				} catch {}
			}
		}
	} catch {}
}

if ($PSCommandPath -and (Test-Path -LiteralPath $PSCommandPath)) {
	Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue
}
)ps1";
#endif

class HostSystemOps final : public SelfSystemOps {
  public:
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

		if (!token.empty()) {
			util::ProcessRequest req;
			req.args = {
			    curlCmd, "-fsSL", "-H", "Authorization: Bearer " + token, "-H", "User-Agent: Rightstamp", apiUrl};
			auto res = util::runProcess(req);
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
			if (!token.empty()) {
				req.envOverrides.emplace_back("RIGHTSTAMP_GH_TOKEN", token);
			}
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

#ifdef _WIN32
	static util::Result<void, std::string> replaceBinaryWindowsElevated(const std::filesystem::path& newBinaryPath,
	    const std::filesystem::path& targetExe, const InstallReceipt& receipt, std::string_view receiptToml) {
		auto tempDirRes = createTempDirectory("rightstamp-elev-");
		if (!tempDirRes) {
			return util::Result<void, std::string>::err(tempDirRes.error());
		}
		const TempDirGuard tempGuard{std::move(tempDirRes).value()};
		const std::filesystem::path scriptPath = tempGuard.path() / "update.ps1";
		const std::filesystem::path receiptSrc = tempGuard.path() / "install.toml";
		const std::filesystem::path statusPath = tempGuard.path() / "status.txt";

		if (auto res = writeTextFile(scriptPath, kWindowsElevatedUpdateScript); !res) {
			return res;
		}
		if (auto res = writeTextFile(receiptSrc, receiptToml); !res) {
			return res;
		}

		const std::vector<std::string> args = {
		    "-NoProfile",
		    "-NonInteractive",
		    "-ExecutionPolicy",
		    "Bypass",
		    "-File",
		    scriptPath.string(),
		    "-ParentPid",
		    std::to_string(GetCurrentProcessId()),
		    "-SourceExe",
		    newBinaryPath.string(),
		    "-TargetExe",
		    targetExe.string(),
		    "-ReceiptSource",
		    receiptSrc.string(),
		    "-ReceiptTarget",
		    receipt.receiptPath.string(),
		    "-StatusFile",
		    statusPath.string(),
		};

		auto elevRes = util::runElevatedWindowsProcess(resolvePowerShellExecutable(), args, true);
		if (!elevRes) {
			return util::Result<void, std::string>::err(elevRes.error());
		}
		if (auto statusRes = readTextFile(statusPath); statusRes.hasValue()) {
			const std::string statusText = trimWhitespace(statusRes.value());
			if (statusText.starts_with("ERR:")) {
				return util::Result<void, std::string>::err(statusText.substr(4));
			}
			if (statusText == "OK") {
				return util::Result<void, std::string>::ok();
			}
		}
		if (elevRes.value() != 0) {
			return util::Result<void, std::string>::err(
			    "elevated update helper exited with code " + std::to_string(elevRes.value()));
		}
		return util::Result<void, std::string>::ok();
	}

	static util::Result<void, std::string> replaceBinaryWindowsDirect(const std::filesystem::path& newBinaryPath,
	    const std::filesystem::path& targetExe, const InstallReceipt& receipt, std::string_view receiptToml) {
		std::error_code ec;
		std::filesystem::create_directories(targetExe.parent_path(), ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to create install directory '" + targetExe.parent_path().string() + "': " + ec.message());
		}

		const std::filesystem::path oldExe = targetExe.wstring() + L".old";
		std::filesystem::remove(oldExe, ec);
		ec.clear();

		const std::filesystem::path stagedExe = targetExe.wstring() + L".new";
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

		const std::string cleanupCmd = "Wait-Process -Id " + std::to_string(GetCurrentProcessId()) +
		    " -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 150; "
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
		auto tempDirRes = createTempDirectory("rightstamp-sudo-");
		if (!tempDirRes) {
			return util::Result<void, std::string>::err(tempDirRes.error());
		}
		const TempDirGuard tempGuard{std::move(tempDirRes).value()};
		const std::filesystem::path receiptSrc = tempGuard.path() / "install.toml";
		if (auto res = writeTextFile(receiptSrc, receiptToml); !res) {
			return res;
		}

		constexpr std::string_view kSudoUpdateCmd =
		    "set -eu; "
		    "src=\"$1\"; dst=\"$2\"; symlink=\"$3\"; rsrc=\"$4\"; rdst=\"$5\"; is_mac=\"$6\"; "
		    "mkdir -p \"$(dirname \"$dst\")\"; "
		    "tmp=\"${dst}.new.$$\"; "
		    "cp \"$src\" \"$tmp\"; chmod 0755 \"$tmp\"; "
		    "if [ \"$is_mac\" = \"1\" ] && command -v xattr >/dev/null 2>&1; then "
		    "  xattr -d com.apple.quarantine \"$tmp\" 2>/dev/null || true; "
		    "fi; "
		    "mv -f \"$tmp\" \"$dst\"; "
		    "if [ -n \"$symlink\" ]; then "
		    "  mkdir -p \"$(dirname \"$symlink\")\"; ln -sf \"$dst\" \"$symlink\"; "
		    "fi; "
		    "if [ -n \"$rdst\" ]; then "
		    "  mkdir -p \"$(dirname \"$rdst\")\"; cp \"$rsrc\" \"$rdst\"; "
		    "fi";

		util::ProcessRequest sudoReq;
		sudoReq.args = {
		    "sudo",
		    "sh",
		    "-c",
		    std::string{kSudoUpdateCmd},
		    "rightstamp-update",
		    newBinaryPath.string(),
		    targetExe.string(),
		    receipt.symlinkPath.has_value() ? receipt.symlinkPath->string() : std::string{},
		    receiptSrc.string(),
		    receipt.receiptPath.string(),
#ifdef __APPLE__
		    "1",
#else
		    "0",
#endif
		};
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
		std::error_code ec;
		std::filesystem::create_directories(targetExe.parent_path(), ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to create install directory '" + targetExe.parent_path().string() + "': " + ec.message());
		}

		const std::filesystem::path stagedExe = targetExe.string() + ".new." + randomHexSuffix();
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
			std::filesystem::create_directories(receipt.symlinkPath->parent_path(), ec);
			if (!ec) {
				std::filesystem::remove(*receipt.symlinkPath, ec);
				ec.clear();
				std::filesystem::create_symlink(targetExe, *receipt.symlinkPath, ec);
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
		const std::filesystem::path targetExe =
		    receipt.binDir.empty() ? currentExePath : (receipt.binDir / std::string{executableFileName()});
		const std::string receiptToml = serializeInstallReceipt(receipt);

#ifdef _WIN32
		if (receipt.scope == InstallScope::System && !isRunningAsWindowsAdmin()) {
			return replaceBinaryWindowsElevated(newBinaryPath, targetExe, receipt, receiptToml);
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
		constexpr std::string_view kSudoUninstallCmd =
		    "set -eu; "
		    "symlink=\"$1\"; bin=\"$2\"; appdir=\"$3\"; receipt=\"$4\"; is_custom=\"$5\"; "
		    "if [ -n \"$symlink\" ] && [ -L \"$symlink\" ]; then rm -f \"$symlink\"; fi; "
		    "if [ \"$is_custom\" = \"1\" ]; then "
		    "  rm -f \"$bin\"; "
		    "  if [ -n \"$receipt\" ]; then rm -f \"$receipt\"; fi; "
		    "else "
		    "  if [ -n \"$appdir\" ] && [ -d \"$appdir\" ]; then "
		    "    rm -rf \"$appdir\"; "
		    "    rmdir \"$(dirname \"$appdir\")\" 2>/dev/null || true; "
		    "  elif [ -f \"$bin\" ]; then "
		    "    rm -f \"$bin\"; "
		    "  fi; "
		    "fi";

		util::ProcessRequest sudoReq;
		sudoReq.args = {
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

	static util::Result<void, std::string> removeInstallationUnixDirect(
	    const InstallReceipt& receipt, const std::filesystem::path& targetExe) {
		std::error_code ec;
		if (receipt.symlinkPath.has_value() && !receipt.symlinkPath->empty()) {
			if (std::filesystem::is_symlink(*receipt.symlinkPath, ec) && !ec) {
				std::filesystem::remove(*receipt.symlinkPath, ec);
				if (ec) {
					return util::Result<void, std::string>::err(
					    "failed to remove symlink '" + receipt.symlinkPath->string() + "': " + ec.message());
				}
			}
			ec.clear();
		}

		if (receipt.scope == InstallScope::Custom) {
			std::filesystem::remove(targetExe, ec);
			if (ec) {
				return util::Result<void, std::string>::err(
				    "failed to remove binary '" + targetExe.string() + "': " + ec.message());
			}
			if (!receipt.receiptPath.empty()) {
				std::filesystem::remove(receipt.receiptPath, ec);
			}
			return util::Result<void, std::string>::ok();
		}

		if (!receipt.appDir.empty() && std::filesystem::exists(receipt.appDir, ec) && !ec) {
			std::filesystem::remove_all(receipt.appDir, ec);
			if (ec) {
				return util::Result<void, std::string>::err(
				    "failed to remove installation directory '" + receipt.appDir.string() + "': " + ec.message());
			}
			const std::filesystem::path vendorParent = receipt.appDir.parent_path();
			if (!vendorParent.empty() && std::filesystem::is_empty(vendorParent, ec) && !ec) {
				std::filesystem::remove(vendorParent, ec);
			}
			return util::Result<void, std::string>::ok();
		}

		std::filesystem::remove(targetExe, ec);
		if (ec) {
			return util::Result<void, std::string>::err(
			    "failed to remove binary '" + targetExe.string() + "': " + ec.message());
		}
		return util::Result<void, std::string>::ok();
	}
#endif

	util::Result<void, std::string> removeInstallation(
	    const InstallReceipt& receipt, const std::filesystem::path& currentExePath) override {
		const std::filesystem::path targetExe =
		    receipt.binDir.empty() ? currentExePath : (receipt.binDir / std::string{executableFileName()});

#ifdef _WIN32
		std::error_code ec;
		const std::filesystem::path tempBase = std::filesystem::temp_directory_path(ec);
		if (ec) {
			return util::Result<void, std::string>::err("failed to locate temporary directory: " + ec.message());
		}
		const std::filesystem::path scriptPath = tempBase / ("rightstamp-uninstall-" + randomHexSuffix() + ".ps1");
		if (auto writeRes = writeTextFile(scriptPath, kWindowsUninstallScript); !writeRes) {
			return writeRes;
		}

		const std::filesystem::path vendorDir = (!receipt.appDir.empty() && receipt.scope != InstallScope::Custom)
		    ? receipt.appDir.parent_path()
		    : std::filesystem::path{};
		const std::string regScope = (receipt.scope == InstallScope::System) ? "Machine" : "User";

		const std::vector<std::string> psArgs = {
		    "-NoProfile",
		    "-NonInteractive",
		    "-ExecutionPolicy",
		    "Bypass",
		    "-WindowStyle",
		    "Hidden",
		    "-File",
		    scriptPath.string(),
		    "-ParentPid",
		    std::to_string(GetCurrentProcessId()),
		    "-AppDir",
		    receipt.appDir.string(),
		    "-VendorDir",
		    vendorDir.string(),
		    "-ExePath",
		    targetExe.string(),
		    "-ReceiptPath",
		    receipt.receiptPath.string(),
		    "-BinDir",
		    receipt.binDir.string(),
		    "-RegScope",
		    regScope,
		    "-IsCustom",
		    receipt.scope == InstallScope::Custom ? "1" : "0",
		    "-ModifyPath",
		    receipt.modifyPath ? "1" : "0",
		};

		const std::filesystem::path psExe = resolvePowerShellExecutable();
		if (receipt.scope == InstallScope::System && !isRunningAsWindowsAdmin()) {
			auto elevRes = util::runElevatedWindowsProcess(psExe, psArgs, false);
			if (!elevRes) {
				std::filesystem::remove(scriptPath, ec);
				return util::Result<void, std::string>::err(elevRes.error());
			}
			return util::Result<void, std::string>::ok();
		}

		util::ProcessRequest req;
		req.args.push_back(psExe.string());
		req.args.insert(req.args.end(), psArgs.begin(), psArgs.end());
		auto spawnRes = util::spawnDetachedProcess(req);
		if (!spawnRes) {
			std::filesystem::remove(scriptPath, ec);
			return spawnRes;
		}
		return util::Result<void, std::string>::ok();
#else
		if (receipt.scope == InstallScope::System && ::geteuid() != 0) {
			return removeInstallationUnixSudo(receipt, targetExe);
		}
		return removeInstallationUnixDirect(receipt, targetExe);
#endif
	}

	bool isInteractiveInput() override {
#ifdef _WIN32
		return _isatty(_fileno(stdin)) != 0;
#else
		return ::isatty(STDIN_FILENO) != 0;
#endif
	}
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

} // namespace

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
	auto exeRes = currentExecutablePath();
	if (!exeRes) {
		err << "rightstamp: " << exeRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const InstallInspection inspection = inspectInstallation(exeRes.value(), currentPathEnvironment());
	HostSystemOps ops;
	return runSelfUpdate(options, inspection, RIGHTSTAMP_VERSION, ops, out, err);
}

SelfExitCode runSelfUpdate(const SelfUpdateOptions& options, const InstallInspection& inspection,
    std::string_view runningVersion, SelfSystemOps& ops, std::ostream& out, std::ostream& err) {
	const auto runningCore = util::extractSemVerCore(runningVersion);
	const bool runningHasSuffix = util::hasVersionSuffix(runningVersion);

	if (options.checkOnly) {
		return runSelfUpdateCheck(options, inspection, runningVersion, runningCore, runningHasSuffix, ops, out, err);
	}

	if (inspection.method != InstallMethod::Standalone || !inspection.receipt.has_value()) {
		writeUnmanagedError("update", inspection, err);
		return SelfExitCode::Error;
	}
	const InstallReceipt& receipt = *inspection.receipt;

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

	auto tempDirRes = createTempDirectory("rightstamp-update-");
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
	auto exeRes = currentExecutablePath();
	if (!exeRes) {
		err << "rightstamp: " << exeRes.error() << '\n';
		return SelfExitCode::Error;
	}
	const InstallInspection inspection = inspectInstallation(exeRes.value(), currentPathEnvironment());
	HostSystemOps ops;
	return runSelfUninstall(options, inspection, ops, in, out, err);
}

SelfExitCode runSelfUninstall(const SelfUninstallOptions& options, const InstallInspection& inspection,
    SelfSystemOps& ops, std::istream& in, std::ostream& out, std::ostream& err) {
	if (inspection.method != InstallMethod::Standalone || !inspection.receipt.has_value()) {
		writeUnmanagedError("uninstall", inspection, err);
		return SelfExitCode::Error;
	}

	const InstallReceipt& receipt = *inspection.receipt;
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

} // namespace rightstamp::self
