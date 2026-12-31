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

#pragma once

#include "util/result.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace rightstamp::self {

enum class HostPlatform : std::uint8_t {
	Linux,
	MacOS,
	Windows,
};

enum class InstallMethod : std::uint8_t {
	Standalone,
	Homebrew,
	Scoop,
	Apt,
	SystemPackage,
	Winget,
	Chocolatey,
	Unknown,
};

enum class InstallScope : std::uint8_t {
	User,
	System,
	Custom,
};

struct InstallReceipt {
	int schemaVersion = 1;
	InstallScope scope = InstallScope::User;
	bool modifyPath = false;
	std::filesystem::path appDir;
	std::filesystem::path binDir;
	std::optional<std::filesystem::path> symlinkPath;
	std::filesystem::path receiptPath;
};

struct PathEnvironment {
	std::string home;
	std::string xdgDataHome;
	std::string xdgBinHome;
	std::string localAppData;
	std::string programFiles;
	bool hasAptSourceList = false;
};

[[nodiscard]] constexpr HostPlatform currentHostPlatform() noexcept {
#ifdef _WIN32
	return HostPlatform::Windows;
#elif defined(__APPLE__)
	return HostPlatform::MacOS;
#else
	return HostPlatform::Linux;
#endif
}

struct InstallInspection {
	InstallMethod method = InstallMethod::Unknown;
	HostPlatform platform = currentHostPlatform();
	std::filesystem::path executablePath;
	std::optional<InstallReceipt> receipt;
	PathEnvironment pathEnv;
	std::optional<std::string> receiptError;
	bool inferredFromPath = false;
};

/// Resolves the canonical path to the currently running Rightstamp executable.
[[nodiscard]] util::Result<std::filesystem::path, std::string> currentExecutablePath();

/// Reads environment variables and host state needed for installation inspection.
[[nodiscard]] PathEnvironment currentPathEnvironment();

/// Parses an `install.toml` receipt file.
[[nodiscard]] util::Result<InstallReceipt, std::string> parseInstallReceipt(
    std::string_view tomlContent, const std::filesystem::path& receiptPath);

/// Validates an install receipt against the running executable path and host environment.
/// Returns std::nullopt when valid, or an error description when invalid.
[[nodiscard]] std::optional<std::string> validateInstallReceipt(const InstallReceipt& receipt,
    const std::filesystem::path& executablePath, const PathEnvironment& env,
    HostPlatform platform = currentHostPlatform());

/// Serializes an InstallReceipt into TOML format.
[[nodiscard]] std::string serializeInstallReceipt(const InstallReceipt& receipt);

namespace detail {

/// Returns true if `path` exists and is a symbolic link (or a name-surrogate reparse point on Windows).
[[nodiscard]] bool isSymlinkOrReparsePoint(const std::filesystem::path& path) noexcept;

} // namespace detail

/// Inspects how the given Rightstamp executable was installed.
[[nodiscard]] InstallInspection inspectInstallation(const std::filesystem::path& executablePath,
    const PathEnvironment& env, HostPlatform platform = currentHostPlatform());

/// Human-readable label for a detected package manager or install method.
[[nodiscard]] std::string_view installMethodName(InstallMethod method) noexcept;

/// Suggested upgrade command for package-manager-managed installs.
[[nodiscard]] std::string packageManagerUpgradeHint(InstallMethod method);

/// Suggested uninstall command for package-manager-managed installs.
[[nodiscard]] std::string packageManagerUninstallHint(InstallMethod method);

} // namespace rightstamp::self
