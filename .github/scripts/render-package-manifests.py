#!/usr/bin/env python3
"""Render Homebrew formula and Scoop manifest from a Rightstamp release SHA256SUMS file."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

SHA256_RE = re.compile(r"^[0-9a-f]{64}$")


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


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="Release SemVer version (e.g. 0.1.1 or v0.1.1)")
    parser.add_argument("--checksums", required=True, type=Path, help="Path to release SHA256SUMS file")
    parser.add_argument("--repo", default="itergen-systems/Rightstamp", help="GitHub repository (owner/name)")
    parser.add_argument("--homebrew-out", type=Path, help="Output path for Formula/rightstamp.rb")
    parser.add_argument("--scoop-out", type=Path, help="Output path for bucket/rightstamp.json")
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

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
