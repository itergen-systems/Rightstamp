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

#include "self/installInfo.hpp"
#include "util/semver.hpp"
#include "util/sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using rightstamp::self::executableFileName;
using rightstamp::self::formatReleaseArchiveName;
using rightstamp::self::HostPlatform;
using rightstamp::self::inspectInstallation;
using rightstamp::self::InstallInspection;
using rightstamp::self::InstallMethod;
using rightstamp::self::InstallReceipt;
using rightstamp::self::InstallScope;
using rightstamp::self::parseInstallReceipt;
using rightstamp::self::parseLatestTagFromGitHubApiJson;
using rightstamp::self::parseLatestTagFromRedirectUrl;
using rightstamp::self::parseSha256SumsEntry;
using rightstamp::self::PathEnvironment;
using rightstamp::self::platformTargetTriple;
using rightstamp::self::releaseArchiveExtension;
using rightstamp::self::runSelfUninstall;
using rightstamp::self::runSelfUpdate;
using rightstamp::self::SelfExitCode;
using rightstamp::self::SelfSystemOps;
using rightstamp::self::SelfUninstallOptions;
using rightstamp::self::SelfUpdateOptions;
using rightstamp::self::serializeInstallReceipt;

class TempTestDir {
  public:
	explicit TempTestDir(std::string_view label) {
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		dirPath = std::filesystem::temp_directory_path() /
		    ("rightstamp-self-test-" + std::string{label} + "-" + std::to_string(stamp));
		std::filesystem::create_directories(dirPath);
	}

	~TempTestDir() {
		std::error_code ec;
		std::filesystem::remove_all(dirPath, ec);
	}

	TempTestDir(const TempTestDir&) = delete;
	TempTestDir& operator=(const TempTestDir&) = delete;
	TempTestDir(TempTestDir&&) = delete;
	TempTestDir& operator=(TempTestDir&&) = delete;

	[[nodiscard]] const std::filesystem::path& path() const noexcept {
		return dirPath;
	}

  private:
	std::filesystem::path dirPath;
};

class MockSystemOps final : public SelfSystemOps {
  public:
	std::string latestVersion = "0.2.0";
	std::optional<std::string> resolveError;
	std::string archivePayload = "fake-release-archive-bytes";
	std::optional<std::string> overrideChecksum;
	bool interactive = true;
	bool replaceCalled = false;
	bool removeCalled = false;
	std::vector<std::string> downloadedUrls;
	std::filesystem::path lastExtractedBinary;

	rightstamp::util::Result<std::string, std::string> resolveLatestStableVersion(std::string_view /*repo*/) override {
		if (resolveError.has_value()) {
			return rightstamp::util::Result<std::string, std::string>::err(*resolveError);
		}
		return rightstamp::util::Result<std::string, std::string>::ok(latestVersion);
	}

	rightstamp::util::Result<void, std::string> downloadFile(
	    std::string_view url, const std::filesystem::path& destination) override {
		downloadedUrls.emplace_back(url);
		std::ofstream out(destination, std::ios::binary | std::ios::trunc);
		if (url.ends_with("/SHA256SUMS")) {
			const std::string digest = overrideChecksum.value_or(rightstamp::util::sha256Hex(archivePayload));
			const std::string asset =
			    formatReleaseArchiveName(latestVersion, platformTargetTriple(), releaseArchiveExtension());
			out << digest << "  " << asset << "\n";
		} else {
			out << archivePayload;
		}
		return rightstamp::util::Result<void, std::string>::ok();
	}

	rightstamp::util::Result<std::filesystem::path, std::string> extractBinary(
	    const std::filesystem::path& /*archivePath*/, const std::filesystem::path& extractDir,
	    std::string_view binaryName) override {
		std::filesystem::create_directories(extractDir);
		const std::filesystem::path bin = extractDir / std::string{binaryName};
		std::ofstream out(bin, std::ios::binary | std::ios::trunc);
		out << "updated-binary-content";
		lastExtractedBinary = bin;
		return rightstamp::util::Result<std::filesystem::path, std::string>::ok(bin);
	}

	rightstamp::util::Result<void, std::string> replaceBinary(const std::filesystem::path& /*newBinaryPath*/,
	    const InstallReceipt& /*receipt*/, const std::filesystem::path& /*currentExePath*/) override {
		replaceCalled = true;
		return rightstamp::util::Result<void, std::string>::ok();
	}

	rightstamp::util::Result<void, std::string> removeInstallation(
	    const InstallReceipt& /*receipt*/, const std::filesystem::path& /*currentExePath*/) override {
		removeCalled = true;
		return rightstamp::util::Result<void, std::string>::ok();
	}

	bool isInteractiveInput() override {
		return interactive;
	}
};

InstallInspection makeStandaloneInspection() {
	InstallReceipt receipt;
	receipt.scope = InstallScope::User;
	receipt.modifyPath = true;
	receipt.appDir = "/home/user/.local/share/itergen-systems/rightstamp";
	receipt.binDir = receipt.appDir / "bin";
	receipt.symlinkPath = "/home/user/.local/bin/rightstamp";
	receipt.receiptPath = receipt.appDir / "install.toml";

	InstallInspection inspection;
	inspection.method = InstallMethod::Standalone;
	inspection.executablePath = receipt.binDir / std::string{executableFileName()};
	inspection.receipt = receipt;
	return inspection;
}

} // namespace

TEST_CASE("SHA-256 matches FIPS 180-4 test vectors", "[self][util]") {
	REQUIRE(rightstamp::util::sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	REQUIRE(rightstamp::util::sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	REQUIRE(
	    rightstamp::util::sha256Hex(
	        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrs"
	        "tnopqrstu") == "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");

	const TempTestDir tmp("sha256");
	const std::filesystem::path file = tmp.path() / "sample.bin";
	{
		std::ofstream out(file, std::ios::binary);
		out << "abc";
	}
	const auto fileHash = rightstamp::util::sha256FileHex(file);
	REQUIRE(fileHash.hasValue());
	REQUIRE(fileHash.value() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("SemVer parsing handles strict versions, v-prefix, and prereleases", "[self][util]") {
	const auto stable = rightstamp::util::parseStableVersionArg("v0.2.3");
	REQUIRE(stable.has_value());
	REQUIRE(stable->toString() == "0.2.3");

	REQUIRE_FALSE(rightstamp::util::parseStableVersionArg("0.2.0-rc.1").has_value());
	REQUIRE_FALSE(rightstamp::util::parseStableVersionArg("01.2.3").has_value());
	REQUIRE_FALSE(rightstamp::util::parseStableVersionArg("latest").has_value());

	const auto core = rightstamp::util::extractSemVerCore("0.2.0-rc.1");
	REQUIRE(core.has_value());
	REQUIRE(core->toString() == "0.2.0");
	REQUIRE(rightstamp::util::hasVersionSuffix("0.2.0-rc.1"));
	REQUIRE_FALSE(rightstamp::util::hasVersionSuffix("0.2.0"));
}

TEST_CASE("Install receipt serialization and parsing round-trips cleanly", "[self]") {
	InstallReceipt original;
	original.schemaVersion = 1;
	original.scope = InstallScope::User;
	original.modifyPath = true;
	original.appDir = R"(C:\Users\Sam\AppData\Local\Programs\Itergen Systems\Rightstamp)";
	original.binDir = R"(C:\Users\Sam\AppData\Local\Programs\Itergen Systems\Rightstamp\bin)";
	original.receiptPath = original.appDir / "install.toml";

	const std::string serialized = serializeInstallReceipt(original);
	const auto parsed = parseInstallReceipt(serialized, original.receiptPath);
	REQUIRE(parsed.hasValue());
	REQUIRE(parsed.value().scope == InstallScope::User);
	REQUIRE(parsed.value().modifyPath);
	REQUIRE(parsed.value().appDir == original.appDir);
	REQUIRE(parsed.value().binDir == original.binDir);
	REQUIRE_FALSE(parsed.value().symlinkPath.has_value());

	const auto invalid =
	    parseInstallReceipt("install_method = \"homebrew\"\nscope = \"user\"\nbin_dir = \"/a\"\n", "install.toml");
	REQUIRE_FALSE(invalid.hasValue());
}

TEST_CASE("inspectInstallation detects receipts, canonical standalone paths, and package managers", "[self]") {
	SECTION("reads install.toml receipt from vendor parent directory") {
		const TempTestDir tmp("receipt");
		const std::filesystem::path appDir = tmp.path() / "Rightstamp";
		const std::filesystem::path binDir = appDir / "bin";
		std::filesystem::create_directories(binDir);

		InstallReceipt receipt;
		receipt.scope = InstallScope::User;
		receipt.modifyPath = false;
		receipt.appDir = appDir;
		receipt.binDir = binDir;
		receipt.receiptPath = appDir / "install.toml";
		{
			std::ofstream out(receipt.receiptPath, std::ios::binary);
			out << serializeInstallReceipt(receipt);
		}

		const auto inspected = inspectInstallation(binDir / "rightstamp", PathEnvironment{}, HostPlatform::Linux);
		REQUIRE(inspected.method == InstallMethod::Standalone);
		REQUIRE_FALSE(inspected.inferredFromPath);
		REQUIRE(inspected.receipt.has_value());
		REQUIRE(inspected.receipt->scope == InstallScope::User);
	}

	SECTION("falls back to canonical standalone vendor paths when no receipt exists") {
		PathEnvironment linuxEnv;
		linuxEnv.home = "/home/alex";
		const auto linuxUser = inspectInstallation(
		    "/home/alex/.local/share/itergen-systems/rightstamp/bin/rightstamp", linuxEnv, HostPlatform::Linux);
		REQUIRE(linuxUser.method == InstallMethod::Standalone);
		REQUIRE(linuxUser.inferredFromPath);
		REQUIRE(linuxUser.receipt.has_value());
		REQUIRE(linuxUser.receipt->scope == InstallScope::User);

		const auto macSys =
		    inspectInstallation("/Library/Application Support/Itergen Systems/Rightstamp/bin/rightstamp",
		        PathEnvironment{}, HostPlatform::MacOS);
		REQUIRE(macSys.method == InstallMethod::Standalone);
		REQUIRE(macSys.receipt.has_value());
		REQUIRE(macSys.receipt->scope == InstallScope::System);

		PathEnvironment winEnv;
		winEnv.localAppData = R"(C:\Users\Alex\AppData\Local)";
		const auto winUser =
		    inspectInstallation(R"(C:\Users\Alex\AppData\Local\Programs\Itergen Systems\Rightstamp\bin\rightstamp.exe)",
		        winEnv, HostPlatform::Windows);
		REQUIRE(winUser.method == InstallMethod::Standalone);
		REQUIRE(winUser.receipt.has_value());
		REQUIRE(winUser.receipt->scope == InstallScope::User);
		REQUIRE(winUser.receipt->modifyPath);
	}

	SECTION("identifies package managers and unmanaged paths") {
		REQUIRE(inspectInstallation(
		            "/opt/homebrew/Cellar/rightstamp/0.1.6/bin/rightstamp", PathEnvironment{}, HostPlatform::MacOS)
		            .method == InstallMethod::Homebrew);

		REQUIRE(inspectInstallation(R"(C:\Users\Sam\scoop\apps\rightstamp\current\rightstamp.exe)", PathEnvironment{},
		            HostPlatform::Windows)
		            .method == InstallMethod::Scoop);

		REQUIRE(
		    inspectInstallation(
		        R"(C:\Users\Sam\AppData\Local\Microsoft\WinGet\Packages\ItergenSystems.Rightstamp_Microsoft.Winget.Source_8wekyb3d8bbwe\rightstamp.exe)",
		        PathEnvironment{}, HostPlatform::Windows)
		        .method == InstallMethod::Winget);

		REQUIRE(inspectInstallation(R"(C:\ProgramData\chocolatey\lib\rightstamp\tools\rightstamp.exe)",
		            PathEnvironment{}, HostPlatform::Windows)
		            .method == InstallMethod::Chocolatey);

		PathEnvironment aptEnv;
		aptEnv.hasAptSourceList = true;
		REQUIRE(inspectInstallation("/usr/bin/rightstamp", aptEnv, HostPlatform::Linux).method == InstallMethod::Apt);
		REQUIRE(inspectInstallation("/usr/bin/rightstamp", PathEnvironment{}, HostPlatform::Linux).method ==
		    InstallMethod::SystemPackage);

		REQUIRE(inspectInstallation("/tmp/build/bin/rightstamp", PathEnvironment{}, HostPlatform::Linux).method ==
		    InstallMethod::Unknown);
	}
}

TEST_CASE("Release metadata parsers handle SHA256SUMS, redirect URLs, and GitHub API JSON", "[self]") {
	const std::string sums =
	    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  rightstamp-0.2.0-linux-x86_64.tar.gz\r\n"
	    "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789 *rightstamp-0.2.0-windows-x86_64.zip\n";

	REQUIRE(parseSha256SumsEntry(sums, "rightstamp-0.2.0-linux-x86_64.tar.gz") ==
	    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
	REQUIRE(parseSha256SumsEntry(sums, "rightstamp-0.2.0-windows-x86_64.zip") ==
	    "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");
	REQUIRE_FALSE(parseSha256SumsEntry(sums, "missing.zip").has_value());

	REQUIRE(parseLatestTagFromRedirectUrl("https://github.com/itergen-systems/Rightstamp/releases/tag/v0.2.0\n") ==
	    "0.2.0");
	REQUIRE_FALSE(
	    parseLatestTagFromRedirectUrl("https://github.com/itergen-systems/Rightstamp/releases/tag/v0.2.0-rc.1")
	        .has_value());

	REQUIRE(parseLatestTagFromGitHubApiJson(R"({"id": 1, "tag_name": "v1.4.2", "draft": false})") == "1.4.2");
	REQUIRE_FALSE(parseLatestTagFromGitHubApiJson(R"({"tag_name": "v1.4.2-rc.1"})").has_value());
}

TEST_CASE("runSelfUpdate handles check, update, pinning, checksum verification, and package managers", "[self]") {
	SECTION("--check reports available update with exit code 0 for standalone and package manager installs") {
		MockSystemOps ops;
		ops.latestVersion = "0.2.0";

		std::ostringstream out;
		std::ostringstream err;
		SelfUpdateOptions opts;
		opts.checkOnly = true;

		const auto code = runSelfUpdate(opts, makeStandaloneInspection(), "0.1.6", ops, out, err);
		REQUIRE(code == SelfExitCode::Ok);
		REQUIRE(out.str().find("0.1.6 -> 0.2.0") != std::string::npos);
		REQUIRE(out.str().find("rightstamp self update") != std::string::npos);
		REQUIRE(ops.downloadedUrls.empty());

		InstallInspection brewInspection;
		brewInspection.method = InstallMethod::Homebrew;
		brewInspection.executablePath = "/opt/homebrew/bin/rightstamp";

		std::ostringstream brewOut;
		std::ostringstream brewErr;
		REQUIRE(runSelfUpdate(opts, brewInspection, "0.1.6", ops, brewOut, brewErr) == SelfExitCode::Ok);
		REQUIRE(brewOut.str().find("brew upgrade rightstamp") != std::string::npos);
	}

	SECTION("--check recognizes prerelease 0.2.0-rc.1 as older than stable 0.2.0") {
		MockSystemOps ops;
		ops.latestVersion = "0.2.0";

		std::ostringstream out;
		std::ostringstream err;
		SelfUpdateOptions opts;
		opts.checkOnly = true;

		REQUIRE(runSelfUpdate(opts, makeStandaloneInspection(), "0.2.0-rc.1", ops, out, err) == SelfExitCode::Ok);
		REQUIRE(out.str().find("Update available") != std::string::npos);
	}

	SECTION("mutating self update refuses package manager installations") {
		MockSystemOps ops;
		InstallInspection scoopInspection;
		scoopInspection.method = InstallMethod::Scoop;
		scoopInspection.executablePath = R"(C:\Users\Sam\scoop\apps\rightstamp\current\rightstamp.exe)";

		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(runSelfUpdate(SelfUpdateOptions{}, scoopInspection, "0.1.6", ops, out, err) == SelfExitCode::Error);
		REQUIRE(err.str().find("scoop update rightstamp") != std::string::npos);
		REQUIRE(ops.downloadedUrls.empty());
	}

	SECTION("self update rejects prerelease or malformed target version") {
		MockSystemOps ops;
		SelfUpdateOptions opts;
		opts.targetVersion = "0.2.0-rc.1";

		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(runSelfUpdate(opts, makeStandaloneInspection(), "0.1.6", ops, out, err) == SelfExitCode::Error);
		REQUIRE(err.str().find("invalid version") != std::string::npos);
	}

	SECTION("self update verifies SHA-256 and replaces binary on success") {
		MockSystemOps ops;
		ops.latestVersion = "0.2.0";

		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(
		    runSelfUpdate(SelfUpdateOptions{}, makeStandaloneInspection(), "0.1.6", ops, out, err) == SelfExitCode::Ok);
		REQUIRE(ops.replaceCalled);
		REQUIRE(ops.downloadedUrls.size() == 2U);
		REQUIRE(out.str().find("updated to 0.2.0") != std::string::npos);
	}

	SECTION("self update aborts on SHA-256 mismatch before extraction or replacement") {
		MockSystemOps ops;
		ops.latestVersion = "0.2.0";
		ops.overrideChecksum = "0000000000000000000000000000000000000000000000000000000000000000";

		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(runSelfUpdate(SelfUpdateOptions{}, makeStandaloneInspection(), "0.1.6", ops, out, err) ==
		    SelfExitCode::Error);
		REQUIRE_FALSE(ops.replaceCalled);
		REQUIRE(err.str().find("SHA-256 checksum mismatch") != std::string::npos);
	}

	SECTION("self update is a clean no-op when already on target version") {
		MockSystemOps ops;
		ops.latestVersion = "0.2.0";

		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(
		    runSelfUpdate(SelfUpdateOptions{}, makeStandaloneInspection(), "0.2.0", ops, out, err) == SelfExitCode::Ok);
		REQUIRE_FALSE(ops.replaceCalled);
		REQUIRE(ops.downloadedUrls.empty());
		REQUIRE(out.str().find("already installed") != std::string::npos);
	}
}

TEST_CASE("runSelfUninstall enforces package-manager guard and confirmation rules", "[self]") {
	SECTION("refuses package manager installations with uninstall hint") {
		MockSystemOps ops;
		InstallInspection wingetInspection;
		wingetInspection.method = InstallMethod::Winget;
		wingetInspection.executablePath = R"(C:\Users\Sam\AppData\Local\Microsoft\WinGet\Links\rightstamp.exe)";

		std::istringstream in;
		std::ostringstream out;
		std::ostringstream err;
		SelfUninstallOptions opts;
		opts.assumeYes = true;

		REQUIRE(runSelfUninstall(opts, wingetInspection, ops, in, out, err) == SelfExitCode::Error);
		REQUIRE_FALSE(ops.removeCalled);
		REQUIRE(err.str().find("winget uninstall ItergenSystems.Rightstamp") != std::string::npos);
	}

	SECTION("refuses non-interactive uninstall without --yes") {
		MockSystemOps ops;
		ops.interactive = false;

		std::istringstream in;
		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(runSelfUninstall(SelfUninstallOptions{}, makeStandaloneInspection(), ops, in, out, err) ==
		    SelfExitCode::Error);
		REQUIRE_FALSE(ops.removeCalled);
		REQUIRE(err.str().find("--yes") != std::string::npos);
	}

	SECTION("interactive 'n' cancels cleanly without removing") {
		MockSystemOps ops;
		ops.interactive = true;

		std::istringstream in("n\n");
		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(runSelfUninstall(SelfUninstallOptions{}, makeStandaloneInspection(), ops, in, out, err) ==
		    SelfExitCode::Ok);
		REQUIRE_FALSE(ops.removeCalled);
		REQUIRE(out.str().find("cancelled") != std::string::npos);
	}

	SECTION("interactive 'y' and --yes perform removal") {
		MockSystemOps ops;
		ops.interactive = true;

		std::istringstream in("yes\n");
		std::ostringstream out;
		std::ostringstream err;
		REQUIRE(runSelfUninstall(SelfUninstallOptions{}, makeStandaloneInspection(), ops, in, out, err) ==
		    SelfExitCode::Ok);
		REQUIRE(ops.removeCalled);

		MockSystemOps nonInteractiveOps;
		nonInteractiveOps.interactive = false;
		std::istringstream emptyIn;
		std::ostringstream out2;
		std::ostringstream err2;
		SelfUninstallOptions yesOpts;
		yesOpts.assumeYes = true;
		REQUIRE(runSelfUninstall(yesOpts, makeStandaloneInspection(), nonInteractiveOps, emptyIn, out2, err2) ==
		    SelfExitCode::Ok);
		REQUIRE(nonInteractiveOps.removeCalled);
	}
}
