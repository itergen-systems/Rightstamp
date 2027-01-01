#!/usr/bin/env python3
"""Render Homebrew, Scoop, Chocolatey, and Winget manifests from a Rightstamp release SHA256SUMS file."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import sys
from pathlib import Path
from xml.sax.saxutils import escape as xml_escape

SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
WINGET_MANIFEST_VERSION = "1.28.0"


def parse_checksums(path: Path) -> dict[str, str]:
    checksums: dict[str, str] = {}
    for raw_line in path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line:
            continue
        parts = line.split(None, 1)
        if len(parts) != 2:
            raise ValueError(f"Invalid SHA256SUMS line: {raw_line!r}")
        digest, name = parts[0].lower(), parts[1].lstrip("*").strip()
        if not SHA256_RE.match(digest):
            raise ValueError(f"Invalid SHA-256 digest for {name!r}: {digest!r}")
        checksums[name] = digest
    return checksums


def require_checksum(checksums: dict[str, str], asset: str) -> str:
    if asset not in checksums:
        raise KeyError(f"Missing checksum for required release asset: {asset}")
    return checksums[asset]


def render_homebrew(version: str, repo: str, checksums: dict[str, str]) -> str:
    base_url = f"https://github.com/{repo}/releases/download/v{version}"
    mac_arm = f"rightstamp-{version}-macos-arm64.tar.gz"
    mac_x64 = f"rightstamp-{version}-macos-x86_64.tar.gz"
    lin_arm = f"rightstamp-{version}-linux-aarch64.tar.gz"
    lin_x64 = f"rightstamp-{version}-linux-x86_64.tar.gz"

    return (
        "class Rightstamp < Formula\n"
        '  desc "Lightweight, IDE-agnostic CLI for managing git-backed copyright headers"\n'
        f'  homepage "https://github.com/{repo}"\n'
        f'  version "{version}"\n'
        '  license "Apache-2.0"\n'
        "\n"
        "  on_macos do\n"
        "    if Hardware::CPU.arm?\n"
        f'      url "{base_url}/{mac_arm}"\n'
        f'      sha256 "{require_checksum(checksums, mac_arm)}"\n'
        "    else\n"
        f'      url "{base_url}/{mac_x64}"\n'
        f'      sha256 "{require_checksum(checksums, mac_x64)}"\n'
        "    end\n"
        "  end\n"
        "\n"
        "  on_linux do\n"
        "    if Hardware::CPU.arm?\n"
        f'      url "{base_url}/{lin_arm}"\n'
        f'      sha256 "{require_checksum(checksums, lin_arm)}"\n'
        "    else\n"
        f'      url "{base_url}/{lin_x64}"\n'
        f'      sha256 "{require_checksum(checksums, lin_x64)}"\n'
        "    end\n"
        "  end\n"
        "\n"
        "  def install\n"
        '    bin.install "rightstamp"\n'
        "  end\n"
        "\n"
        "  test do\n"
        '    assert_match "rightstamp #{version}", shell_output("#{bin}/rightstamp --version")\n'
        "  end\n"
        "end\n"
    )


def render_scoop(version: str, repo: str, checksums: dict[str, str]) -> str:
    base_url = f"https://github.com/{repo}/releases/download/v{version}"
    win_x64 = f"rightstamp-{version}-windows-x86_64.zip"
    win_arm = f"rightstamp-{version}-windows-arm64.zip"

    manifest = {
        "version": version,
        "description": "Lightweight, IDE-agnostic CLI for managing git-backed copyright headers",
        "homepage": f"https://github.com/{repo}",
        "license": "Apache-2.0",
        "architecture": {
            "64bit": {
                "url": f"{base_url}/{win_x64}",
                "hash": require_checksum(checksums, win_x64),
            },
            "arm64": {
                "url": f"{base_url}/{win_arm}",
                "hash": require_checksum(checksums, win_arm),
            },
        },
        "bin": "rightstamp.exe",
        "checkver": "github",
        "autoupdate": {
            "architecture": {
                "64bit": {
                    "url": f"https://github.com/{repo}/releases/download/v$version/rightstamp-$version-windows-x86_64.zip",
                },
                "arm64": {
                    "url": f"https://github.com/{repo}/releases/download/v$version/rightstamp-$version-windows-arm64.zip",
                },
            },
            "hash": {
                "url": "$baseurl/SHA256SUMS",
            },
        },
    }
    return json.dumps(manifest, indent=2) + "\n"


def write_chocolatey_package(
    version: str,
    repo: str,
    checksums: dict[str, str],
    out_dir: Path,
    license_path: Path,
) -> None:
    base_url = f"https://github.com/{repo}/releases/download/v{version}"
    win_x64 = f"rightstamp-{version}-windows-x86_64.zip"
    win_arm = f"rightstamp-{version}-windows-arm64.zip"
    sha_x64 = require_checksum(checksums, win_x64)
    sha_arm = require_checksum(checksums, win_arm)

    tools_dir = out_dir / "tools"
    tools_dir.mkdir(parents=True, exist_ok=True)

    repo_url = xml_escape(f"https://github.com/{repo}")
    release_url = xml_escape(f"https://github.com/{repo}/releases/tag/v{version}")
    nuspec = (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<package xmlns="http://schemas.microsoft.com/packaging/2015/06/nuspec.xsd">\n'
        "  <metadata>\n"
        "    <id>rightstamp</id>\n"
        f"    <version>{xml_escape(version)}</version>\n"
        f"    <packageSourceUrl>{repo_url}</packageSourceUrl>\n"
        "    <owners>Itergen Systems Ltd.</owners>\n"
        "    <title>Rightstamp</title>\n"
        "    <authors>Itergen Systems Ltd.</authors>\n"
        f"    <projectUrl>{repo_url}</projectUrl>\n"
        f"    <projectSourceUrl>{repo_url}</projectSourceUrl>\n"
        f"    <docsUrl>{repo_url}/tree/main/docs</docsUrl>\n"
        f"    <bugTrackerUrl>{repo_url}/issues</bugTrackerUrl>\n"
        f"    <licenseUrl>{repo_url}/blob/main/LICENSE</licenseUrl>\n"
        f"    <releaseNotes>{release_url}</releaseNotes>\n"
        "    <requireLicenseAcceptance>false</requireLicenseAcceptance>\n"
        "    <summary>Lightweight, IDE-agnostic CLI for managing git-backed copyright headers</summary>\n"
        "    <description>Rightstamp is a lightweight, IDE-agnostic C++20 CLI tool for managing copyright "
        "and license headers in git repositories. It replaces editor-specific copyright plugins with a single "
        "repository-level configuration that works consistently across any editor, language, and operating system."
        "</description>\n"
        "    <tags>rightstamp copyright license spdx git cli</tags>\n"
        "  </metadata>\n"
        "  <files>\n"
        '    <file src="tools\\**" target="tools" />\n'
        "  </files>\n"
        "</package>\n"
    )
    (out_dir / "rightstamp.nuspec").write_text(nuspec, encoding="utf-8", newline="\n")

    install_ps1 = (
        "$ErrorActionPreference = 'Stop'\n"
        "\n"
        "$toolsDir = Split-Path -Parent $MyInvocation.MyCommand.Definition\n"
        "$osArch = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture\n"
        "\n"
        "if ($osArch -eq [System.Runtime.InteropServices.Architecture]::Arm64) {\n"
        f"    $url = '{base_url}/{win_arm}'\n"
        f"    $checksum = '{sha_arm}'\n"
        "} elseif ($osArch -eq [System.Runtime.InteropServices.Architecture]::X64) {\n"
        f"    $url = '{base_url}/{win_x64}'\n"
        f"    $checksum = '{sha_x64}'\n"
        "} else {\n"
        "    throw \"Unsupported Windows architecture for Rightstamp: $osArch (supported: X64, Arm64)\"\n"
        "}\n"
        "\n"
        "$packageArgs = @{\n"
        "    packageName    = $env:ChocolateyPackageName\n"
        "    unzipLocation  = $toolsDir\n"
        "    url64bit       = $url\n"
        "    checksum64     = $checksum\n"
        "    checksumType64 = 'sha256'\n"
        "}\n"
        "\n"
        "Install-ChocolateyZipPackage @packageArgs\n"
    )
    (tools_dir / "chocolateyinstall.ps1").write_text(install_ps1, encoding="utf-8", newline="\n")

    verification = (
        "VERIFICATION\n"
        "Verification is intended to assist Chocolatey moderators and community members\n"
        "in verifying that this package's downloaded archives are authentic.\n"
        "\n"
        f"1. Download the official release archives from:\n"
        f"   - x64:   {base_url}/{win_x64}\n"
        f"   - arm64: {base_url}/{win_arm}\n"
        f"   - sums:  {base_url}/SHA256SUMS\n"
        "\n"
        "2. Confirm their SHA-256 checksums match:\n"
        f"   - {win_x64}: {sha_x64}\n"
        f"   - {win_arm}: {sha_arm}\n"
    )
    (tools_dir / "VERIFICATION.txt").write_text(verification, encoding="utf-8", newline="\n")

    if license_path.is_file():
        shutil.copyfile(license_path, tools_dir / "LICENSE.txt")


def write_winget_manifests(version: str, repo: str, checksums: dict[str, str], out_dir: Path) -> None:
    base_url = f"https://github.com/{repo}/releases/download/v{version}"
    win_x64 = f"rightstamp-{version}-windows-x86_64.zip"
    win_arm = f"rightstamp-{version}-windows-arm64.zip"
    sha_x64 = require_checksum(checksums, win_x64).upper()
    sha_arm = require_checksum(checksums, win_arm).upper()
    repo_url = f"https://github.com/{repo}"

    out_dir.mkdir(parents=True, exist_ok=True)

    version_yaml = (
        f"# yaml-language-server: $schema=https://aka.ms/winget-manifest.version.{WINGET_MANIFEST_VERSION}.schema.json\n"
        "\n"
        "PackageIdentifier: ItergenSystems.Rightstamp\n"
        f"PackageVersion: {version}\n"
        "DefaultLocale: en-US\n"
        "ManifestType: version\n"
        f"ManifestVersion: {WINGET_MANIFEST_VERSION}\n"
    )

    installer_yaml = (
        f"# yaml-language-server: $schema=https://aka.ms/winget-manifest.installer.{WINGET_MANIFEST_VERSION}.schema.json\n"
        "\n"
        "PackageIdentifier: ItergenSystems.Rightstamp\n"
        f"PackageVersion: {version}\n"
        "InstallerType: zip\n"
        "NestedInstallerType: portable\n"
        "NestedInstallerFiles:\n"
        "  - RelativeFilePath: rightstamp.exe\n"
        "    PortableCommandAlias: rightstamp\n"
        "Installers:\n"
        "  - Architecture: x64\n"
        f"    InstallerUrl: {base_url}/{win_x64}\n"
        f"    InstallerSha256: {sha_x64}\n"
        "  - Architecture: arm64\n"
        f"    InstallerUrl: {base_url}/{win_arm}\n"
        f"    InstallerSha256: {sha_arm}\n"
        "ManifestType: installer\n"
        f"ManifestVersion: {WINGET_MANIFEST_VERSION}\n"
    )

    locale_yaml = (
        f"# yaml-language-server: $schema=https://aka.ms/winget-manifest.defaultLocale.{WINGET_MANIFEST_VERSION}.schema.json\n"
        "\n"
        "PackageIdentifier: ItergenSystems.Rightstamp\n"
        f"PackageVersion: {version}\n"
        "PackageLocale: en-US\n"
        "Publisher: Itergen Systems Ltd.\n"
        "PublisherUrl: https://itergen.co.uk\n"
        f"PublisherSupportUrl: {repo_url}/issues\n"
        "PackageName: Rightstamp\n"
        f"PackageUrl: {repo_url}\n"
        "License: Apache-2.0\n"
        f"LicenseUrl: {repo_url}/blob/main/LICENSE\n"
        "ShortDescription: Lightweight, IDE-agnostic C++20 CLI for managing git-backed copyright headers.\n"
        f"ReleaseNotesUrl: {repo_url}/releases/tag/v{version}\n"
        "Tags:\n"
        "  - cli\n"
        "  - copyright\n"
        "  - git\n"
        "  - license-headers\n"
        "  - spdx\n"
        "ManifestType: defaultLocale\n"
        f"ManifestVersion: {WINGET_MANIFEST_VERSION}\n"
    )

    (out_dir / "ItergenSystems.Rightstamp.yaml").write_text(version_yaml, encoding="utf-8", newline="\n")
    (out_dir / "ItergenSystems.Rightstamp.installer.yaml").write_text(installer_yaml, encoding="utf-8", newline="\n")
    (out_dir / "ItergenSystems.Rightstamp.locale.en-US.yaml").write_text(locale_yaml, encoding="utf-8", newline="\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="Release SemVer version (e.g. 0.1.1 or v0.1.1)")
    parser.add_argument("--checksums", required=True, type=Path, help="Path to release SHA256SUMS file")
    parser.add_argument("--repo", default="itergen-systems/Rightstamp", help="GitHub repository (owner/name)")
    parser.add_argument("--homebrew-out", type=Path, help="Output path for Formula/rightstamp.rb")
    parser.add_argument("--scoop-out", type=Path, help="Output path for bucket/rightstamp.json")
    parser.add_argument("--choco-dir", type=Path, help="Output directory for Chocolatey package files")
    parser.add_argument("--license", type=Path, default=Path("LICENSE"), help="Path to LICENSE file for Chocolatey")
    parser.add_argument("--winget-dir", type=Path, help="Output directory for Winget manifest files")
    args = parser.parse_args(argv)

    version = args.version.strip().lstrip("v")
    if not re.match(r"^\d+\.\d+\.\d+$", version):
        print(f"error: expected stable X.Y.Z version, got {args.version!r}", file=sys.stderr)
        return 1

    checksums = parse_checksums(args.checksums)
    # Always validate all 6 platform archives exist before writing any manifest.
    for asset in (
        f"rightstamp-{version}-macos-arm64.tar.gz",
        f"rightstamp-{version}-macos-x86_64.tar.gz",
        f"rightstamp-{version}-linux-aarch64.tar.gz",
        f"rightstamp-{version}-linux-x86_64.tar.gz",
        f"rightstamp-{version}-windows-x86_64.zip",
        f"rightstamp-{version}-windows-arm64.zip",
    ):
        require_checksum(checksums, asset)

    if args.homebrew_out:
        args.homebrew_out.parent.mkdir(parents=True, exist_ok=True)
        args.homebrew_out.write_text(render_homebrew(version, args.repo, checksums), encoding="utf-8", newline="\n")
        print(f"Wrote Homebrew formula: {args.homebrew_out}")

    if args.scoop_out:
        args.scoop_out.parent.mkdir(parents=True, exist_ok=True)
        args.scoop_out.write_text(render_scoop(version, args.repo, checksums), encoding="utf-8", newline="\n")
        print(f"Wrote Scoop manifest: {args.scoop_out}")

    if args.choco_dir:
        write_chocolatey_package(version, args.repo, checksums, args.choco_dir, args.license)
        print(f"Wrote Chocolatey package files: {args.choco_dir}")

    if args.winget_dir:
        write_winget_manifests(version, args.repo, checksums, args.winget_dir)
        print(f"Wrote Winget manifests: {args.winget_dir}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
