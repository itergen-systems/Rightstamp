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

#include "cli/cliOptions.hpp"
#include "self/installInfo.hpp"
#include "util/processRunner.hpp"
#include "util/result.hpp"

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::self {

enum class SelfExitCode : std::uint8_t {
	Ok = 0,
	Error = 2,
};

struct SelfUpdateOptions {
	std::optional<std::string> targetVersion;
	bool checkOnly = false;
	cli::Verbosity verbosity = cli::Verbosity::Normal;
	bool internalElevatedWorker = false;
	std::optional<std::uint32_t> internalParentPid;
	std::optional<std::string> internalStatusPipe;
};

struct SelfUninstallOptions {
	bool assumeYes = false;
	cli::Verbosity verbosity = cli::Verbosity::Normal;
	bool internalElevatedWorker = false;
	bool internalUninstallHelper = false;
	std::optional<std::uint32_t> internalParentPid;
	std::optional<std::uint32_t> internalStage1Pid;
	std::optional<std::string> internalStatusPipe;
	std::optional<std::filesystem::path> internalTargetExe;
};

/// Injectable system operations for self-update and self-uninstall (enables unit testing).
class SelfSystemOps {
  public:
	virtual ~SelfSystemOps() = default;

	SelfSystemOps(const SelfSystemOps&) = delete;
	SelfSystemOps& operator=(const SelfSystemOps&) = delete;
	SelfSystemOps(SelfSystemOps&&) = delete;
	SelfSystemOps& operator=(SelfSystemOps&&) = delete;

	[[nodiscard]] virtual util::Result<std::string, std::string> resolveLatestStableVersion(std::string_view repo) = 0;

	[[nodiscard]] virtual util::Result<void, std::string> downloadFile(
	    std::string_view url, const std::filesystem::path& destination) = 0;

	[[nodiscard]] virtual util::Result<std::filesystem::path, std::string> extractBinary(
	    const std::filesystem::path& archivePath, const std::filesystem::path& extractDir,
	    std::string_view binaryName) = 0;

	[[nodiscard]] virtual util::Result<void, std::string> replaceBinary(const std::filesystem::path& newBinaryPath,
	    const InstallReceipt& receipt, const std::filesystem::path& currentExePath) = 0;

	[[nodiscard]] virtual util::Result<void, std::string> removeInstallation(
	    const InstallReceipt& receipt, const std::filesystem::path& currentExePath) = 0;

	[[nodiscard]] virtual std::optional<util::Result<void, std::string>> tryRunElevatedUpdate(
	    std::string_view /*targetVersion*/, const InstallReceipt& /*receipt*/,
	    const std::filesystem::path& /*currentExePath*/, cli::Verbosity /*verbosity*/) {
		return std::nullopt;
	}

	[[nodiscard]] virtual util::Result<std::filesystem::path, std::string> createUpdateStagingDir(
	    const InstallReceipt& receipt);

	[[nodiscard]] virtual bool isInteractiveInput() = 0;

  protected:
	SelfSystemOps() = default;
};

/// Parses a `SHA256SUMS` file and returns the lowercase 64-char hex digest for `assetName`.
[[nodiscard]] std::optional<std::string> parseSha256SumsEntry(std::string_view sumsContent, std::string_view assetName);

/// Extracts a stable `X.Y.Z` version from a GitHub `/releases/tag/vX.Y.Z` redirect URL.
[[nodiscard]] std::optional<std::string> parseLatestTagFromRedirectUrl(std::string_view effectiveUrl);

/// Extracts a stable `X.Y.Z` version from a GitHub Releases API JSON response body.
[[nodiscard]] std::optional<std::string> parseLatestTagFromGitHubApiJson(std::string_view jsonBody);

/// Returns the release target triple for the current compiled binary (e.g. `windows-x86_64`, `linux-x86_64`).
[[nodiscard]] std::string_view platformTargetTriple() noexcept;

/// Returns the release archive extension (`zip` on Windows, `tar.gz` on Unix).
[[nodiscard]] std::string_view releaseArchiveExtension() noexcept;

/// Returns the Rightstamp executable filename (`rightstamp.exe` on Windows, `rightstamp` on Unix).
[[nodiscard]] std::string_view executableFileName() noexcept;

/// Formats the release archive filename for a given version, target triple, and archive extension.
[[nodiscard]] std::string formatReleaseArchiveName(
    std::string_view version, std::string_view targetTriple, std::string_view archiveExt);

/// Runs `rightstamp self update` using host inspection and OS-native tools.
[[nodiscard]] SelfExitCode runSelfUpdate(const SelfUpdateOptions& options, std::ostream& out, std::ostream& err);

/// Runs `rightstamp self update` with injected inspection, version, and system operations (for tests).
[[nodiscard]] SelfExitCode runSelfUpdate(const SelfUpdateOptions& options, const InstallInspection& inspection,
    std::string_view runningVersion, SelfSystemOps& ops, std::ostream& out, std::ostream& err);

/// Runs `rightstamp self uninstall` using host inspection and OS-native tools.
[[nodiscard]] SelfExitCode runSelfUninstall(
    const SelfUninstallOptions& options, std::istream& in, std::ostream& out, std::ostream& err);

/// Runs `rightstamp self uninstall` with injected inspection and system operations (for tests).
[[nodiscard]] SelfExitCode runSelfUninstall(const SelfUninstallOptions& options, const InstallInspection& inspection,
    SelfSystemOps& ops, std::istream& in, std::ostream& out, std::ostream& err);

namespace detail {

[[nodiscard]] std::vector<std::string> buildWindowsElevatedUpdateArgs(std::string_view targetVersion,
    std::uint32_t parentPid, std::string_view statusPipeToken, cli::Verbosity verbosity);

[[nodiscard]] std::vector<std::string> buildWindowsElevatedUninstallArgs(
    std::uint32_t parentPid, std::string_view statusPipeToken, cli::Verbosity verbosity);

[[nodiscard]] std::vector<std::string> buildWindowsUninstallHelperArgs(
    const std::filesystem::path& targetExe, std::uint32_t parentPid, std::optional<std::uint32_t> stage1Pid);

[[nodiscard]] bool isValidStatusPipeToken(std::string_view token) noexcept;

[[nodiscard]] bool isValidBearerToken(std::string_view token) noexcept;

[[nodiscard]] std::optional<std::string> buildCurlBearerAuthConfig(std::string_view token);

[[nodiscard]] std::optional<util::ProcessRequest> buildAuthenticatedGitHubApiCurlRequest(
    std::string_view curlCmd, std::string_view apiUrl, std::string_view token);

[[nodiscard]] std::optional<std::string> removeWindowsPathEntry(std::string_view currentPath, std::string_view binDir);

[[nodiscard]] std::string_view windowsAdminOnlyDirSddl() noexcept;

[[nodiscard]] std::vector<std::string> buildUnixSudoUpdateArgs(const std::filesystem::path& newBinaryPath,
    const std::filesystem::path& targetExe, const InstallReceipt& receipt, std::string_view receiptToml,
    std::string_view expectedBinarySha256, bool isMacOs);

[[nodiscard]] std::vector<std::string> buildUnixSudoUninstallArgs(
    const InstallReceipt& receipt, const std::filesystem::path& targetExe);

[[nodiscard]] util::Result<void, std::string> removeStandaloneFilesDirect(
    const InstallReceipt& receipt, const std::filesystem::path& targetExe);

[[nodiscard]] util::Result<std::filesystem::path, std::string> createPrivateTempDirectory(std::string_view prefix);

} // namespace detail

} // namespace rightstamp::self
