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
#include "util/processRunner.hpp"
#include "util/semver.hpp"
#include "util/sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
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
// clang-format off
#include <windows.h>
#include <sddl.h>
// clang-format on
#endif

namespace {

using rightstamp::self::currentHostPlatform;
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
using rightstamp::self::validateInstallReceipt;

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
	inspection.platform = HostPlatform::Linux;
	inspection.pathEnv.home = "/home/user";
	inspection.executablePath = receipt.binDir / "rightstamp";
	inspection.receipt = receipt;
	return inspection;
}

std::filesystem::path makeVendorAppDir(const std::filesystem::path& root, HostPlatform platform) {
	if (platform == HostPlatform::Linux) {
		return root / "itergen-systems" / "rightstamp";
	}
	return root / "Itergen Systems" / "Rightstamp";
}

bool tryCreateFileSymlink(const std::filesystem::path& target, const std::filesystem::path& linkPath) {
	std::error_code ec;
	std::filesystem::create_symlink(target, linkPath, ec);
	return !ec;
}

bool tryCreateDirSymlink(const std::filesystem::path& target, const std::filesystem::path& linkPath) {
	std::error_code ec;
	std::filesystem::create_directory_symlink(target, linkPath, ec);
	return !ec;
}

void writeSimpleFile(const std::filesystem::path& path, std::string_view content) {
	std::filesystem::create_directories(path.parent_path());
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out << content;
}

bool argsContainSubstring(const std::vector<std::string>& args, std::string_view needle) {
	for (const std::string& arg : args) {
		if (arg.find(needle) != std::string::npos) {
			return true;
		}
	}
	return false;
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
		const HostPlatform platform = currentHostPlatform();
		const std::filesystem::path appDir = makeVendorAppDir(tmp.path(), platform);
		const std::filesystem::path binDir = appDir / "bin";
		std::filesystem::create_directories(binDir);

		InstallReceipt receipt;
		receipt.scope = InstallScope::User;
		receipt.modifyPath = false;
		receipt.appDir = appDir;
		receipt.binDir = binDir;
		receipt.receiptPath = appDir / "install.toml";
		writeSimpleFile(receipt.receiptPath, serializeInstallReceipt(receipt));

		const auto inspected =
		    inspectInstallation(binDir / std::string{executableFileName()}, PathEnvironment{}, platform);
		REQUIRE(inspected.method == InstallMethod::Standalone);
		REQUIRE_FALSE(inspected.inferredFromPath);
		REQUIRE_FALSE(inspected.receiptError.has_value());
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

TEST_CASE("validateInstallReceipt rejects tampered paths, traversal, and scope escalation", "[self][security]") {
	PathEnvironment linuxEnv;
	linuxEnv.home = "/home/alice";
	const std::filesystem::path linuxApp = "/home/alice/.local/share/itergen-systems/rightstamp";
	const std::filesystem::path linuxBin = linuxApp / "bin";
	const std::filesystem::path linuxExe = linuxBin / "rightstamp";

	auto makeValidLinuxUser = [&]() {
		InstallReceipt r;
		r.schemaVersion = 1;
		r.scope = InstallScope::User;
		r.modifyPath = false;
		r.appDir = linuxApp;
		r.binDir = linuxBin;
		r.symlinkPath = "/home/alice/.local/bin/rightstamp";
		r.receiptPath = linuxApp / "install.toml";
		return r;
	};

	REQUIRE_FALSE(validateInstallReceipt(makeValidLinuxUser(), linuxExe, linuxEnv, HostPlatform::Linux).has_value());

	SECTION("rejects unsupported schema_version") {
		auto r = makeValidLinuxUser();
		r.schemaVersion = 2;
		REQUIRE(validateInstallReceipt(r, linuxExe, linuxEnv, HostPlatform::Linux).has_value());

		const auto parsedBad = parseInstallReceipt(
		    "schema_version = 2\ninstall_method = \"standalone\"\nscope = \"user\"\nbin_dir = \"/a/bin\"\n",
		    "/a/install.toml");
		REQUIRE_FALSE(parsedBad.hasValue());
	}

	SECTION("rejects arbitrary, root, traversal, relative, and mismatched app_dir") {
		for (const char* badApp : {
		         "/",
		         "/etc",
		         "/home/alice/itergen-systems/rightstamp",
		         "/home/alice/.local/share/itergen-systems/rightstamp/..",
		         "relative/itergen-systems/rightstamp",
		         "/home/alice/.local/share/other/app",
		     }) {
			auto r = makeValidLinuxUser();
			r.appDir = badApp;
			REQUIRE(validateInstallReceipt(r, linuxExe, linuxEnv, HostPlatform::Linux).has_value());
		}

		PathEnvironment winEnv;
		winEnv.localAppData = R"(C:\Users\Alice\AppData\Local)";
		winEnv.programFiles = R"(C:\Program Files)";
		const std::filesystem::path winExe =
		    R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp\bin\rightstamp.exe)";

		for (const char* badWinPath : {
		         R"(C:\Windows)",
		         R"(\\server\share\Itergen Systems\Rightstamp)",
		         R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp:stream)",
		         R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp\..\Rightstamp)",
		     }) {
			InstallReceipt r;
			r.scope = InstallScope::User;
			r.appDir = badWinPath;
			r.binDir = R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp\bin)";
			r.receiptPath = R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp\install.toml)";
			REQUIRE(validateInstallReceipt(r, winExe, winEnv, HostPlatform::Windows).has_value());
		}
	}

	SECTION("rejects mismatched bin_dir and control characters") {
		auto badBin = makeValidLinuxUser();
		badBin.binDir = "/tmp/evil/bin";
		REQUIRE(validateInstallReceipt(badBin, linuxExe, linuxEnv, HostPlatform::Linux).has_value());

		auto controlChar = makeValidLinuxUser();
		controlChar.appDir = "/home/alice/.local/share/itergen-systems/rightstamp\n";
		REQUIRE(validateInstallReceipt(controlChar, linuxExe, linuxEnv, HostPlatform::Linux).has_value());
	}

	SECTION("rejects unauthorized symlink_path across platforms") {
		for (const char* badLink : {
		         "/etc/passwd",
		         "/usr/local/bin/other",
		         "/tmp/rightstamp",
		         "/home/bob/.local/bin/rightstamp",
		     }) {
			auto r = makeValidLinuxUser();
			r.symlinkPath = badLink;
			REQUIRE(validateInstallReceipt(r, linuxExe, linuxEnv, HostPlatform::Linux).has_value());
		}

		InstallReceipt sysLinux;
		sysLinux.scope = InstallScope::System;
		sysLinux.appDir = "/opt/itergen-systems/rightstamp";
		sysLinux.binDir = "/opt/itergen-systems/rightstamp/bin";
		sysLinux.symlinkPath = "/usr/local/bin/rightstamp";
		sysLinux.receiptPath = "/opt/itergen-systems/rightstamp/install.toml";
		REQUIRE_FALSE(validateInstallReceipt(
		    sysLinux, "/opt/itergen-systems/rightstamp/bin/rightstamp", linuxEnv, HostPlatform::Linux)
		        .has_value());
		sysLinux.symlinkPath = "/usr/bin/rightstamp";
		REQUIRE(validateInstallReceipt(
		    sysLinux, "/opt/itergen-systems/rightstamp/bin/rightstamp", linuxEnv, HostPlatform::Linux)
		        .has_value());

		PathEnvironment winEnv;
		winEnv.programFiles = R"(C:\Program Files)";
		InstallReceipt winWithLink;
		winWithLink.scope = InstallScope::User;
		winWithLink.appDir = R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp)";
		winWithLink.binDir = R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp\bin)";
		winWithLink.symlinkPath = R"(C:\Users\Alice\AppData\Local\bin\rightstamp.exe)";
		winWithLink.receiptPath = R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp\install.toml)";
		REQUIRE(validateInstallReceipt(winWithLink,
		    R"(C:\Users\Alice\AppData\Local\Programs\Itergen Systems\Rightstamp\bin\rightstamp.exe)", winEnv,
		    HostPlatform::Windows)
		        .has_value());
	}

	SECTION("rejects forged system scope in a user directory") {
		auto forged = makeValidLinuxUser();
		forged.scope = InstallScope::System;
		REQUIRE(validateInstallReceipt(forged, linuxExe, linuxEnv, HostPlatform::Linux).has_value());

		PathEnvironment macEnv;
		macEnv.home = "/Users/alice";
		InstallReceipt macForged;
		macForged.scope = InstallScope::System;
		macForged.appDir = "/Users/alice/Library/Application Support/Itergen Systems/Rightstamp";
		macForged.binDir = macForged.appDir / "bin";
		macForged.receiptPath = macForged.appDir / "install.toml";
		REQUIRE(validateInstallReceipt(macForged, macForged.binDir / "rightstamp", macEnv, HostPlatform::MacOS)
		        .has_value());
	}

	SECTION("enforces strict custom receipt rules and never fabricates app_dir") {
		const auto parsedCustom = parseInstallReceipt(
		    "schema_version = 1\ninstall_method = \"standalone\"\nscope = \"system\"\nbin_dir = \"/opt/custom\"\n",
		    "/opt/custom/.rightstamp-install.toml");
		REQUIRE(parsedCustom.hasValue());
		REQUIRE(parsedCustom.value().appDir.empty());
		REQUIRE(validateInstallReceipt(parsedCustom.value(), "/opt/custom/rightstamp", linuxEnv, HostPlatform::Linux)
		        .has_value());

		InstallReceipt validCustom;
		validCustom.scope = InstallScope::Custom;
		validCustom.modifyPath = false;
		validCustom.binDir = "/opt/custom";
		validCustom.receiptPath = "/opt/custom/.rightstamp-install.toml";
		REQUIRE_FALSE(
		    validateInstallReceipt(validCustom, "/opt/custom/rightstamp", linuxEnv, HostPlatform::Linux).has_value());

		auto withAppDir = validCustom;
		withAppDir.appDir = "/opt/custom";
		REQUIRE(
		    validateInstallReceipt(withAppDir, "/opt/custom/rightstamp", linuxEnv, HostPlatform::Linux).has_value());

		auto withSymlink = validCustom;
		withSymlink.symlinkPath = "/home/alice/.local/bin/rightstamp";
		REQUIRE(
		    validateInstallReceipt(withSymlink, "/opt/custom/rightstamp", linuxEnv, HostPlatform::Linux).has_value());

		auto withModifyPath = validCustom;
		withModifyPath.modifyPath = true;
		REQUIRE(validateInstallReceipt(withModifyPath, "/opt/custom/rightstamp", linuxEnv, HostPlatform::Linux)
		        .has_value());
	}
}

TEST_CASE("inspectInstallation and runners fail closed on tampered or symlinked receipts", "[self][security]") {
	SECTION("tampered install.toml on disk blocks both update and uninstall without falling through") {
		const TempTestDir tmp("tampered");
		const HostPlatform platform = currentHostPlatform();
		const std::filesystem::path appDir = makeVendorAppDir(tmp.path(), platform);
		const std::filesystem::path binDir = appDir / "bin";
		const std::filesystem::path exePath = binDir / std::string{executableFileName()};
		writeSimpleFile(exePath, "binary");

		InstallReceipt tampered;
		tampered.scope = InstallScope::User;
		tampered.appDir = tmp.path(); // points above the vendor app directory
		tampered.binDir = binDir;
		tampered.receiptPath = appDir / "install.toml";
		writeSimpleFile(tampered.receiptPath, serializeInstallReceipt(tampered));

		const auto inspected = inspectInstallation(exePath, PathEnvironment{}, platform);
		REQUIRE(inspected.receiptError.has_value());
		REQUIRE_FALSE(inspected.receipt.has_value());

		MockSystemOps ops;
		std::istringstream in;
		std::ostringstream out;
		std::ostringstream err;
		SelfUninstallOptions rmOpts;
		rmOpts.assumeYes = true;
		REQUIRE(runSelfUninstall(rmOpts, inspected, ops, in, out, err) == SelfExitCode::Error);
		REQUIRE_FALSE(ops.removeCalled);
		REQUIRE(err.str().find("invalid install receipt") != std::string::npos);

		std::ostringstream out2;
		std::ostringstream err2;
		REQUIRE(runSelfUpdate(SelfUpdateOptions{}, inspected, "0.1.0", ops, out2, err2) == SelfExitCode::Error);
		REQUIRE_FALSE(ops.replaceCalled);
		REQUIRE(ops.downloadedUrls.empty());
	}

	SECTION("direct runner calls reject a tampered InstallInspection") {
		InstallInspection bad = makeStandaloneInspection();
		bad.receipt->appDir = "/";

		MockSystemOps ops;
		std::istringstream in;
		std::ostringstream out;
		std::ostringstream err;
		SelfUninstallOptions rmOpts;
		rmOpts.assumeYes = true;
		REQUIRE(runSelfUninstall(rmOpts, bad, ops, in, out, err) == SelfExitCode::Error);
		REQUIRE_FALSE(ops.removeCalled);

		std::ostringstream out2;
		std::ostringstream err2;
		REQUIRE(runSelfUpdate(SelfUpdateOptions{}, bad, "0.1.0", ops, out2, err2) == SelfExitCode::Error);
		REQUIRE_FALSE(ops.replaceCalled);
	}

	SECTION("symlinked install.toml is rejected with receiptError") {
		const TempTestDir tmp("symlink-receipt");
		const HostPlatform platform = currentHostPlatform();
		const std::filesystem::path appDir = makeVendorAppDir(tmp.path(), platform);
		const std::filesystem::path binDir = appDir / "bin";
		const std::filesystem::path exePath = binDir / std::string{executableFileName()};
		writeSimpleFile(exePath, "binary");

		const std::filesystem::path targetReceipt = tmp.path() / "real.toml";
		InstallReceipt receipt;
		receipt.scope = InstallScope::User;
		receipt.appDir = appDir;
		receipt.binDir = binDir;
		receipt.receiptPath = appDir / "install.toml";
		writeSimpleFile(targetReceipt, serializeInstallReceipt(receipt));

		if (tryCreateFileSymlink(targetReceipt, receipt.receiptPath)) {
			const auto inspected = inspectInstallation(exePath, PathEnvironment{}, platform);
			REQUIRE(inspected.receiptError.has_value());
			REQUIRE_FALSE(inspected.receipt.has_value());
		}
	}
}

TEST_CASE("removeStandaloneFilesDirect performs targeted non-recursive removal", "[self][security]") {
	SECTION("clean vendor install removes only known files and empty parent directories") {
		const TempTestDir tmp("rm-clean");
		const HostPlatform platform = currentHostPlatform();
		const std::filesystem::path appDir = makeVendorAppDir(tmp.path(), platform);
		const std::filesystem::path vendorDir = appDir.parent_path();
		const std::filesystem::path binDir = appDir / "bin";
		const std::filesystem::path exePath = binDir / std::string{executableFileName()};
		const std::filesystem::path receiptPath = appDir / "install.toml";

		writeSimpleFile(exePath, "binary");
		writeSimpleFile(receiptPath, "schema_version = 1\n");

		InstallReceipt receipt;
		receipt.scope = InstallScope::User;
		receipt.appDir = appDir;
		receipt.binDir = binDir;
		receipt.receiptPath = receiptPath;

		const auto res = rightstamp::self::detail::removeStandaloneFilesDirect(receipt, exePath);
		REQUIRE(res.hasValue());
		REQUIRE_FALSE(std::filesystem::exists(exePath));
		REQUIRE_FALSE(std::filesystem::exists(receiptPath));
		REQUIRE_FALSE(std::filesystem::exists(binDir));
		REQUIRE_FALSE(std::filesystem::exists(appDir));
		REQUIRE_FALSE(std::filesystem::exists(vendorDir));
	}

	SECTION("vendor install preserves unrelated files inside appDir") {
		const TempTestDir tmp("rm-preserve");
		const HostPlatform platform = currentHostPlatform();
		const std::filesystem::path appDir = makeVendorAppDir(tmp.path(), platform);
		const std::filesystem::path binDir = appDir / "bin";
		const std::filesystem::path exePath = binDir / std::string{executableFileName()};
		const std::filesystem::path receiptPath = appDir / "install.toml";
		const std::filesystem::path foreignFile = appDir / "user-notes.txt";

		writeSimpleFile(exePath, "binary");
		writeSimpleFile(receiptPath, "schema_version = 1\n");
		writeSimpleFile(foreignFile, "keep me");

		InstallReceipt receipt;
		receipt.scope = InstallScope::User;
		receipt.appDir = appDir;
		receipt.binDir = binDir;
		receipt.receiptPath = receiptPath;

		const auto res = rightstamp::self::detail::removeStandaloneFilesDirect(receipt, exePath);
		REQUIRE(res.hasValue());
		REQUIRE_FALSE(std::filesystem::exists(exePath));
		REQUIRE_FALSE(std::filesystem::exists(receiptPath));
		REQUIRE_FALSE(std::filesystem::exists(binDir));
		REQUIRE(std::filesystem::exists(appDir));
		REQUIRE(std::filesystem::exists(foreignFile));
	}

	SECTION("custom install removes binary and receipt while preserving sibling files") {
		const TempTestDir tmp("rm-custom");
		const std::filesystem::path binDir = tmp.path() / "custom";
		const std::filesystem::path exePath = binDir / std::string{executableFileName()};
		const std::filesystem::path receiptPath = binDir / ".rightstamp-install.toml";
		const std::filesystem::path sibling = binDir / "other-tool";

		writeSimpleFile(exePath, "binary");
		writeSimpleFile(receiptPath, "schema_version = 1\n");
		writeSimpleFile(sibling, "keep me");

		InstallReceipt receipt;
		receipt.scope = InstallScope::Custom;
		receipt.binDir = binDir;
		receipt.receiptPath = receiptPath;

		const auto res = rightstamp::self::detail::removeStandaloneFilesDirect(receipt, exePath);
		REQUIRE(res.hasValue());
		REQUIRE_FALSE(std::filesystem::exists(exePath));
		REQUIRE_FALSE(std::filesystem::exists(receiptPath));
		REQUIRE(std::filesystem::exists(sibling));
		REQUIRE(std::filesystem::exists(binDir));
	}

	SECTION("refuses symlinked appDir and only removes matching symlinks on Unix") {
		const TempTestDir tmp("rm-symlink");
		const std::filesystem::path realDir = tmp.path() / "real";
		const std::filesystem::path linkDir = tmp.path() / "link-app";
		writeSimpleFile(realDir / "important.txt", "do not delete");

		if (tryCreateDirSymlink(realDir, linkDir)) {
			InstallReceipt receipt;
			receipt.scope = InstallScope::User;
			receipt.appDir = linkDir;
			receipt.binDir = linkDir / "bin";
			receipt.receiptPath = linkDir / "install.toml";
			const auto res =
			    rightstamp::self::detail::removeStandaloneFilesDirect(receipt, linkDir / "bin" / "rightstamp");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(std::filesystem::exists(realDir / "important.txt"));
		}

#ifndef _WIN32
		const std::filesystem::path appDir = makeVendorAppDir(tmp.path(), HostPlatform::Linux);
		const std::filesystem::path binDir = appDir / "bin";
		const std::filesystem::path exePath = binDir / "rightstamp";
		const std::filesystem::path matchingLink = tmp.path() / "matching-link";
		const std::filesystem::path foreignLink = tmp.path() / "foreign-link";
		const std::filesystem::path foreignTarget = tmp.path() / "foreign-target";
		writeSimpleFile(exePath, "binary");
		writeSimpleFile(foreignTarget, "keep");

		if (tryCreateFileSymlink(exePath, matchingLink) && tryCreateFileSymlink(foreignTarget, foreignLink)) {
			InstallReceipt r;
			r.scope = InstallScope::User;
			r.appDir = appDir;
			r.binDir = binDir;
			r.receiptPath = appDir / "install.toml";
			r.symlinkPath = matchingLink;
			REQUIRE(rightstamp::self::detail::removeStandaloneFilesDirect(r, exePath).hasValue());
			REQUIRE_FALSE(std::filesystem::exists(matchingLink));

			writeSimpleFile(exePath, "binary");
			r.symlinkPath = foreignLink;
			REQUIRE(rightstamp::self::detail::removeStandaloneFilesDirect(r, exePath).hasValue());
			REQUIRE(std::filesystem::is_symlink(foreignLink));
			REQUIRE(std::filesystem::exists(foreignTarget));
		}
#endif
	}
}

TEST_CASE("elevation helpers, PATH updater, staging dirs, and sudo commands stay hardened", "[self][security]") {
	using rightstamp::cli::Verbosity;
	namespace detail = rightstamp::self::detail;

	SECTION("Windows elevation args never use PowerShell, ExecutionPolicy Bypass, or temp scripts") {
		const auto updArgs =
		    detail::buildWindowsElevatedUpdateArgs("0.2.0", 4242U, "abcdef0123456789", Verbosity::Quiet);
		REQUIRE_FALSE(argsContainSubstring(updArgs, "powershell"));
		REQUIRE_FALSE(argsContainSubstring(updArgs, "ExecutionPolicy"));
		REQUIRE_FALSE(argsContainSubstring(updArgs, "Bypass"));
		REQUIRE_FALSE(argsContainSubstring(updArgs, ".ps1"));
		REQUIRE_FALSE(argsContainSubstring(updArgs, "%TEMP%"));
		REQUIRE(argsContainSubstring(updArgs, "--internal-elevated-worker"));
		REQUIRE(argsContainSubstring(updArgs, "--internal-parent-pid=4242"));
		REQUIRE(argsContainSubstring(updArgs, "--internal-status-pipe=abcdef0123456789"));
		REQUIRE(argsContainSubstring(updArgs, "0.2.0"));

		const auto rmArgs = detail::buildWindowsElevatedUninstallArgs(999U, "tok_1-2", Verbosity::Verbose);
		REQUIRE_FALSE(argsContainSubstring(rmArgs, "ExecutionPolicy"));
		REQUIRE_FALSE(argsContainSubstring(rmArgs, ".ps1"));
		REQUIRE(argsContainSubstring(rmArgs, "--yes"));
		REQUIRE(argsContainSubstring(rmArgs, "--internal-elevated-worker"));

		const auto helperArgs = detail::buildWindowsUninstallHelperArgs(
		    R"(C:\Program Files\Itergen Systems\Rightstamp\bin\rightstamp.exe)", 100U, 200U);
		REQUIRE_FALSE(argsContainSubstring(helperArgs, "powershell"));
		REQUIRE_FALSE(argsContainSubstring(helperArgs, ".ps1"));
		REQUIRE(argsContainSubstring(helperArgs, "--internal-uninstall-helper"));
		REQUIRE(argsContainSubstring(helperArgs, "--internal-parent-pid=100"));
		REQUIRE(argsContainSubstring(helperArgs, "--internal-stage1-pid=200"));
	}

	SECTION("status pipe token validator rejects unsafe tokens") {
		REQUIRE(detail::isValidStatusPipeToken("0123456789abcdef_AZ-09"));
		REQUIRE_FALSE(detail::isValidStatusPipeToken(""));
		REQUIRE_FALSE(detail::isValidStatusPipeToken("../pipe"));
		REQUIRE_FALSE(detail::isValidStatusPipeToken(R"(foo\bar)"));
		REQUIRE_FALSE(detail::isValidStatusPipeToken("has space"));
		REQUIRE_FALSE(detail::isValidStatusPipeToken(std::string(65U, 'a')));
	}

	SECTION("removeWindowsPathEntry matches case-insensitively and preserves other entries") {
		const auto updated = detail::removeWindowsPathEntry(
		    R"(C:\Windows\System32;c:\program files\itergen systems\rightstamp\bin\;C:\Tools)",
		    R"(C:\Program Files\Itergen Systems\Rightstamp\bin)");
		REQUIRE(updated.has_value());
		REQUIRE(*updated == R"(C:\Windows\System32;C:\Tools)");

		const auto unchanged = detail::removeWindowsPathEntry(
		    R"(C:\Windows\System32;C:\Tools)", R"(C:\Program Files\Itergen Systems\Rightstamp\bin)");
		REQUIRE_FALSE(unchanged.has_value());
	}

#ifdef _WIN32
	SECTION("Windows Admin-only SDDL defines a protected DACL for SYSTEM and Administrators only") {
		const std::string_view sddl = detail::windowsAdminOnlyDirSddl();
		const std::wstring sddlWide(sddl.begin(), sddl.end());
		PSECURITY_DESCRIPTOR sd = nullptr;
		REQUIRE(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddlWide.c_str(), SDDL_REVISION_1, &sd, nullptr) !=
		    FALSE);
		REQUIRE(sd != nullptr);

		SECURITY_DESCRIPTOR_CONTROL control = 0U;
		DWORD revision = 0U;
		REQUIRE(GetSecurityDescriptorControl(sd, &control, &revision) != FALSE);
		REQUIRE((control & SE_DACL_PROTECTED) != 0U);

		BOOL daclPresent = FALSE;
		BOOL daclDefaulted = FALSE;
		PACL dacl = nullptr;
		REQUIRE(GetSecurityDescriptorDacl(sd, &daclPresent, &dacl, &daclDefaulted) != FALSE);
		REQUIRE(daclPresent != FALSE);
		REQUIRE(dacl != nullptr);

		ACL_SIZE_INFORMATION aclInfo{};
		REQUIRE(GetAclInformation(dacl, &aclInfo, sizeof(aclInfo), AclSizeInformation) != FALSE);
		REQUIRE(aclInfo.AceCount == 2U);

		for (DWORD i = 0U; i < aclInfo.AceCount; ++i) {
			LPVOID rawAce = nullptr;
			REQUIRE(GetAce(dacl, i, &rawAce) != FALSE);
			auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(rawAce);
			REQUIRE(allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE);
			PSID sid = &allowed->SidStart;
			const bool isAllowedSid = IsWellKnownSid(sid, WinLocalSystemSid) != FALSE ||
			    IsWellKnownSid(sid, WinBuiltinAdministratorsSid) != FALSE;
			REQUIRE(isAllowedSid);
		}
		LocalFree(sd);
	}
#endif

	SECTION("createPrivateTempDirectory creates a unique directory") {
		const auto dirRes = detail::createPrivateTempDirectory("rightstamp-unit-");
		REQUIRE(dirRes.hasValue());
		REQUIRE(std::filesystem::is_directory(dirRes.value()));
		std::error_code ec;
		std::filesystem::remove(dirRes.value(), ec);
	}

	SECTION("Unix sudo commands re-verify SHA-256, avoid /tmp receipts, and avoid rm -rf") {
		InstallReceipt sys;
		sys.scope = InstallScope::System;
		sys.appDir = "/opt/itergen-systems/rightstamp";
		sys.binDir = "/opt/itergen-systems/rightstamp/bin";
		sys.symlinkPath = "/usr/local/bin/rightstamp";
		sys.receiptPath = "/opt/itergen-systems/rightstamp/install.toml";

		const std::string fakeSha(64U, 'a');
		const auto updArgs = detail::buildUnixSudoUpdateArgs(
		    "/tmp/staged/rightstamp", sys.binDir / "rightstamp", sys, serializeInstallReceipt(sys), fakeSha, false);
		REQUIRE(updArgs.size() >= 10U);
		REQUIRE(updArgs[3].find("umask 077") != std::string::npos);
		REQUIRE(updArgs[3].find("sha256sum") != std::string::npos);
		REQUIRE(updArgs[3].find("shasum -a 256") != std::string::npos);
		REQUIRE(updArgs[3].find("expected_sha") != std::string::npos);
		REQUIRE(updArgs[3].find("refusing to overwrite non-symlink") != std::string::npos);
		REQUIRE(updArgs[3].find("rtmp=") != std::string::npos);

		const auto rmArgs = detail::buildUnixSudoUninstallArgs(sys, sys.binDir / "rightstamp");
		REQUIRE(rmArgs.size() >= 8U);
		REQUIRE(rmArgs[3].find("rm -rf") == std::string::npos);
		REQUIRE(rmArgs[3].find("readlink") != std::string::npos);
		REQUIRE(rmArgs[3].find("rmdir") != std::string::npos);
	}
}

TEST_CASE("bearer auth helpers keep tokens out of curl arguments and reject injection", "[self][security]") {
	namespace detail = rightstamp::self::detail;

	SECTION("accepts valid RFC 6750 b64token characters") {
		for (const std::string_view token : {
		         "ghp_abc123XYZ_09",
		         "github_pat_11AAA_BBB",
		         "eyJ.eyJ.sig-1_2",
		         "AbCd+/=~09-_",
		     }) {
			REQUIRE(detail::isValidBearerToken(token));
			const auto cfg = detail::buildCurlBearerAuthConfig(token);
			REQUIRE(cfg.has_value());
			REQUIRE(*cfg == "header = \"Authorization: Bearer " + std::string{token} + "\"\n");
		}
	}

	SECTION("rejects empty tokens and control, quote, backslash, or whitespace characters") {
		const std::string embeddedNull{"ghp_a\0b", 7U};
		for (const std::string_view badToken : {
		         std::string_view{""},
		         std::string_view{"ghp_ok\nurl = https://evil.example"},
		         std::string_view{"ghp_ok\rX-Evil: 1"},
		         std::string_view{"ghp_\"quote"},
		         std::string_view{"ghp_\\slash"},
		         std::string_view{"ghp_a b"},
		         std::string_view{"ghp_\ta"},
		         std::string_view{embeddedNull},
		     }) {
			REQUIRE_FALSE(detail::isValidBearerToken(badToken));
			REQUIRE_FALSE(detail::buildCurlBearerAuthConfig(badToken).has_value());
			REQUIRE_FALSE(detail::buildAuthenticatedGitHubApiCurlRequest(
			    "curl", "https://api.github.com/repos/itergen-systems/Rightstamp/releases/latest", badToken)
			        .has_value());
		}
	}

	SECTION("authenticated curl request passes config on stdin without exposing token in args") {
		constexpr std::string_view token = "ghp_SecretTokenValue_12345";
		constexpr std::string_view url = "https://api.github.com/repos/itergen-systems/Rightstamp/releases/latest";
		const auto req = detail::buildAuthenticatedGitHubApiCurlRequest("curl", url, token);
		REQUIRE(req.has_value());
		REQUIRE_FALSE(argsContainSubstring(req->args, token));
		REQUIRE_FALSE(argsContainSubstring(req->args, "Authorization"));
		REQUIRE_FALSE(argsContainSubstring(req->args, "Bearer"));

		bool foundConfigStdin = false;
		for (std::size_t i = 0; i + 1U < req->args.size(); ++i) {
			if (req->args[i] == "--config" && req->args[i + 1U] == "-") {
				foundConfigStdin = true;
				break;
			}
		}
		REQUIRE(foundConfigStdin);
		REQUIRE(req->stdinData.has_value());
		REQUIRE(*req->stdinData == "header = \"Authorization: Bearer " + std::string{token} + "\"\n");
	}
}

TEST_CASE("util::runProcess pipes stdin data safely across small, empty, large, and early-exit children", "[util]") {
	using rightstamp::util::ProcessRequest;
	using rightstamp::util::runProcess;

#ifdef _WIN32
	const std::vector<std::string> echoArgs = {"powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
	    "$in=[Console]::OpenStandardInput();$out=[Console]::OpenStandardOutput();$in.CopyTo($out);$out.Flush()"};
	const std::vector<std::string> earlyExitArgs = {"cmd.exe", "/c", "exit", "0"};
#else
	const std::vector<std::string> echoArgs = {"cat"};
	const std::vector<std::string> earlyExitArgs = {"true"};
#endif

	SECTION("small payload round-trips over stdin") {
		ProcessRequest req;
		req.args = echoArgs;
		req.stdinData = "header = \"Authorization: Bearer ghp_test123\"\n";
		const auto res = runProcess(req);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().exitCode == 0);
		REQUIRE(res.value().stdoutData == *req.stdinData);
	}

	SECTION("empty payload closes child stdin cleanly") {
		ProcessRequest req;
		req.args = echoArgs;
		req.stdinData = "";
		const auto res = runProcess(req);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().exitCode == 0);
		REQUIRE(res.value().stdoutData.empty());
	}

	SECTION("large payload exceeding pipe buffer round-trips without deadlock") {
		ProcessRequest req;
		req.args = echoArgs;
		req.stdinData = std::string(131072U, 'A') + "\n";
		const auto res = runProcess(req);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().exitCode == 0);
		REQUIRE(res.value().stdoutData == *req.stdinData);
	}

	SECTION("large payload piped to early-exit child does not deadlock or trigger SIGPIPE") {
		ProcessRequest req;
		req.args = earlyExitArgs;
		req.stdinData = std::string(131072U, 'B') + "\n";
		const auto res = runProcess(req);
		REQUIRE(res.hasValue());
		REQUIRE(res.value().exitCode == 0);
	}
}

TEST_CASE("shell scripts and GitHub Action pass curl bearer auth via --config - on stdin", "[self][security]") {
	const std::filesystem::path sourceRoot{RIGHTSTAMP_SOURCE_DIR};
	for (const std::string_view relPath : {
	         "scripts/install.sh",
	         "scripts/rightstamp-hook.sh",
	         "action.yml",
	     }) {
		const std::filesystem::path fullPath = sourceRoot / relPath;
		INFO("Checking " << fullPath.string());
		std::ifstream in(fullPath, std::ios::binary);
		REQUIRE(in.is_open());
		std::ostringstream buf;
		buf << in.rdbuf();
		const std::string content = buf.str();
		REQUIRE_FALSE(content.empty());
		REQUIRE(content.find("-H \"Authorization: Bearer") == std::string::npos);
		REQUIRE(content.find("-H 'Authorization: Bearer") == std::string::npos);
		REQUIRE(content.find("--config -") != std::string::npos);
		REQUIRE(content.find("header = \"Authorization: Bearer %s\"\\n") != std::string::npos);
	}
}
