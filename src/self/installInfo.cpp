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
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <toml++/toml.hpp>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace rightstamp::self {

namespace {

std::string readEnvVar(const char* name) {
#if defined(_WIN32)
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

std::optional<std::string> readTextFileIfExists(const std::filesystem::path& path) {
	std::error_code ec;
	if (!std::filesystem::is_regular_file(path, ec) || ec) {
		return std::nullopt;
	}
	std::ifstream stream(path, std::ios::binary);
	if (!stream.is_open()) {
		return std::nullopt;
	}
	std::ostringstream buffer;
	buffer << stream.rdbuf();
	if (stream.bad()) {
		return std::nullopt;
	}
	return buffer.str();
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
#if defined(_WIN32)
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
	env.localAppData = readEnvVar("LOCALAPPDATA");
	env.programFiles = readEnvVar("PROGRAMFILES");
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
		receipt.schemaVersion = static_cast<int>(schemaNode->get());
	}
	receipt.scope = *parsedScope;
	if (const auto* modifyPathNode = root.get_as<bool>("modify_path"); modifyPathNode != nullptr) {
		receipt.modifyPath = modifyPathNode->get();
	}
	receipt.binDir = std::filesystem::path{binDirNode->get()};
	if (const auto* appDirNode = root.get_as<std::string>("app_dir");
	    appDirNode != nullptr && !appDirNode->get().empty()) {
		receipt.appDir = std::filesystem::path{appDirNode->get()};
	} else if (receipt.scope != InstallScope::Custom) {
		receipt.appDir = receiptPath.parent_path();
	}
	if (const auto* symlinkNode = root.get_as<std::string>("symlink_path");
	    symlinkNode != nullptr && !symlinkNode->get().empty()) {
		receipt.symlinkPath = std::filesystem::path{symlinkNode->get()};
	}
	receipt.receiptPath = receiptPath;
	return util::Result<InstallReceipt, std::string>::ok(std::move(receipt));
}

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
	inspection.executablePath = executablePath;

	const std::filesystem::path exeDir = executablePath.parent_path();
	const std::filesystem::path vendorReceipt = exeDir.parent_path() / "install.toml";
	const std::filesystem::path customReceipt = exeDir / ".rightstamp-install.toml";

	for (const std::filesystem::path& candidate : {vendorReceipt, customReceipt}) {
		if (const auto content = readTextFileIfExists(candidate); content.has_value()) {
			auto parsed = parseInstallReceipt(*content, candidate);
			if (parsed.hasValue()) {
				inspection.method = InstallMethod::Standalone;
				inspection.receipt = std::move(parsed).value();
				inspection.inferredFromPath = false;
				return inspection;
			}
		}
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
