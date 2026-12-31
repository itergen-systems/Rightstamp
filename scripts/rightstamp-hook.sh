#!/bin/sh

# Copyright (c) 2026 Itergen Systems Ltd.
# SPDX-License-Identifier: Apache-2.0
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# Self-bootstrapping Rightstamp git pre-commit hook (POSIX sh).
# Works identically across Linux, macOS, and Git for Windows — from both terminals and GUI IDEs.
#
# Drop into `.githooks/pre-commit` (chmod +x) and enable once per clone:
#   git config core.hooksPath .githooks
#
# Optional environment / configuration overrides:
#   RIGHTSTAMP_VERSION     Exact SemVer to pin (defaults to min_version in rightstamp.toml, else 'latest')
#   RIGHTSTAMP_HOOK_MODE   'fix' (default: auto-fix cleanly staged files, check partially-staged files) or 'check'

set -eu

REPO="itergen-systems/Rightstamp"
HOOK_MODE="${RIGHTSTAMP_HOOK_MODE:-fix}"

fail() {
	printf 'rightstamp-hook: error: %s\n' "$*" >&2
	exit 1
}

# Fast no-op exit when no Added/Copied/Modified/Renamed files are staged
STAGED_LIST=$(git diff --cached --name-only --diff-filter=ACMR)
if [ -z "$STAGED_LIST" ]; then
	exit 0
fi

REPO_ROOT=$(git rev-parse --show-toplevel 2>/dev/null || pwd)

detect_platform() {
	uname_s=$(uname -s 2>/dev/null || printf 'unknown')
	uname_m=$(uname -m 2>/dev/null || printf 'unknown')

	case "$uname_s" in
		Linux*)
			PLATFORM="linux"
			ARCHIVE_EXT="tar.gz"
			BIN_NAME="rightstamp"
			CACHE_BASE="${XDG_CACHE_HOME:-$HOME/.cache}/itergen-systems/rightstamp"
			;;
		Darwin*)
			PLATFORM="macos"
			ARCHIVE_EXT="tar.gz"
			BIN_NAME="rightstamp"
			CACHE_BASE="$HOME/Library/Caches/Itergen Systems/Rightstamp"
			;;
		MINGW*|MSYS*|CYGWIN*)
			PLATFORM="windows"
			ARCHIVE_EXT="zip"
			BIN_NAME="rightstamp.exe"
			local_app_data="${LOCALAPPDATA:-$HOME/AppData/Local}"
			if command -v cygpath >/dev/null 2>&1; then
				local_app_data=$(cygpath -u "$local_app_data")
			fi
			CACHE_BASE="${local_app_data}/Itergen Systems/Rightstamp/cache"
			;;
		*)
			fail "unsupported operating system '$uname_s'"
			;;
	esac

	case "$uname_m" in
		x86_64|amd64)
			ARCH="x86_64"
			;;
		aarch64|arm64)
			if [ "$PLATFORM" = "linux" ]; then
				ARCH="aarch64"
			else
				ARCH="arm64"
			fi
			;;
		*)
			fail "unsupported CPU architecture '$uname_m' on '$PLATFORM'"
			;;
	esac

	TARGET="${PLATFORM}-${ARCH}"
}

read_config_min_version() {
	for cfg_name in "rightstamp.toml" ".rightstamp.toml"; do
		cfg_file="${REPO_ROOT}/${cfg_name}"
		if [ -f "$cfg_file" ]; then
			ver=$(sed -nE 's/^[[:space:]]*min_version[[:space:]]*=[[:space:]]*"([0-9]+\.[0-9]+\.[0-9]+)".*/\1/p' "$cfg_file" | head -n 1)
			if [ -n "$ver" ]; then
				printf '%s\n' "$ver"
				return 0
			fi
		fi
	done
	return 1
}

# Compare two strict X.Y.Z core versions; returns 0 if $1 >= $2
semver_ge() {
	awk -v a="$1" -v b="$2" 'BEGIN {
		split(a, av, "."); split(b, bv, ".");
		for (i = 1; i <= 3; i++) {
			ai = av[i] + 0; bi = bv[i] + 0;
			if (ai > bi) exit 0;
			if (ai < bi) exit 1;
		}
		exit 0;
	}'
}

extract_binary_core_version() {
	bin="$1"
	out=$("$bin" --version 2>/dev/null | tr -d '\r' || true)
	# Output format: "rightstamp X.Y.Z[-...][+...]"
	ver=$(printf '%s\n' "$out" | sed -nE 's/^rightstamp ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' | head -n 1)
	[ -n "$ver" ] || return 1
	printf '%s\n' "$ver"
}

find_installed_candidate() {
	req_mode="$1" # exact | min | any
	req_ver="$2"

	# Check PATH as well as standard vendor-scoped & common bin locations (critical for GUI IDEs with stripped PATH)
	set --
	if command -v rightstamp >/dev/null 2>&1; then
		set -- "$@" "$(command -v rightstamp)"
	fi
	case "$PLATFORM" in
		linux)
			set -- "$@" \
				"${XDG_BIN_HOME:-$HOME/.local/bin}/rightstamp" \
				"${XDG_DATA_HOME:-$HOME/.local/share}/itergen-systems/rightstamp/bin/rightstamp" \
				"/usr/local/bin/rightstamp" \
				"/opt/itergen-systems/rightstamp/bin/rightstamp"
			;;
		macos)
			set -- "$@" \
				"$HOME/.local/bin/rightstamp" \
				"$HOME/Library/Application Support/Itergen Systems/Rightstamp/bin/rightstamp" \
				"/opt/homebrew/bin/rightstamp" \
				"/usr/local/bin/rightstamp" \
				"/Library/Application Support/Itergen Systems/Rightstamp/bin/rightstamp"
			;;
		windows)
			local_app_data="${LOCALAPPDATA:-$HOME/AppData/Local}"
			prog_files="${PROGRAMFILES:-/c/Program Files}"
			if command -v cygpath >/dev/null 2>&1; then
				local_app_data=$(cygpath -u "$local_app_data")
				prog_files=$(cygpath -u "$prog_files")
			fi
			set -- "$@" \
				"${local_app_data}/Programs/Itergen Systems/Rightstamp/bin/rightstamp.exe" \
				"${prog_files}/Itergen Systems/Rightstamp/bin/rightstamp.exe"
			;;
	esac

	for cand in "$@"; do
		[ -n "$cand" ] && [ -x "$cand" ] || continue
		cand_ver=$(extract_binary_core_version "$cand" || true)
		[ -n "$cand_ver" ] || continue
		case "$req_mode" in
			exact)
				if [ "$cand_ver" = "$req_ver" ]; then
					printf '%s\n' "$cand"
					return 0
				fi
				;;
			min)
				if semver_ge "$cand_ver" "$req_ver"; then
					printf '%s\n' "$cand"
					return 0
				fi
				;;
			any)
				printf '%s\n' "$cand"
				return 0
				;;
		esac
	done
	return 1
}

resolve_latest_version() {
	command -v curl >/dev/null 2>&1 || fail "'curl' is required to bootstrap Rightstamp automatically"
	token="${GITHUB_TOKEN:-${GH_TOKEN:-}}"
	tag=""
	case "$token" in
		""|*[!A-Za-z0-9._~+/=-]*)
			;;
		*)
			tag=$(printf 'header = "Authorization: Bearer %s"\n' "$token" \
				| curl -fsSL --config - "https://api.github.com/repos/${REPO}/releases/latest" 2>/dev/null \
				| grep -Eo '"tag_name"[[:space:]]*:[[:space:]]*"v[^"]+"' \
				| head -n 1 \
				| sed -E 's/.*"v([^"]+)"$/\1/' || true)
			;;
	esac
	if [ -z "$tag" ]; then
		eff_url=$(curl -fsSLI -o /dev/null -w '%{url_effective}' "https://github.com/${REPO}/releases/latest" 2>/dev/null || true)
		case "$eff_url" in
			*/releases/tag/v*)
				tag="${eff_url##*/releases/tag/v}"
				;;
		esac
	fi
	if [ -z "$tag" ]; then
		tag=$(curl -fsSL "https://api.github.com/repos/${REPO}/releases/latest" 2>/dev/null \
			| grep -Eo '"tag_name"[[:space:]]*:[[:space:]]*"v[^"]+"' \
			| head -n 1 \
			| sed -E 's/.*"v([^"]+)"$/\1/' || true)
	fi
	[ -n "$tag" ] || fail "failed to resolve latest Rightstamp release from GitHub"
	printf '%s\n' "$tag"
}

ensure_cached_version() {
	ver="$1"
	cached_bin="${CACHE_BASE}/${ver}/${BIN_NAME}"
	if [ -x "$cached_bin" ]; then
		printf '%s\n' "$cached_bin"
		return 0
	fi

	command -v curl >/dev/null 2>&1 || fail "'curl' is required to download Rightstamp ${ver}"
	release_tag="v${ver}"
	archive_name="rightstamp-${ver}-${TARGET}.${ARCHIVE_EXT}"
	base_url="https://github.com/${REPO}/releases/download/${release_tag}"

	mkdir -p "${CACHE_BASE}/${ver}"
	tmp_dir=$(mktemp -d "${CACHE_BASE}/dl.XXXXXX")
	trap 'rm -rf "$tmp_dir"' EXIT INT TERM

	printf 'rightstamp-hook: bootstrapping Rightstamp %s (%s)...\n' "$ver" "$TARGET" >&2
	curl -fsSL --retry 3 -o "${tmp_dir}/${archive_name}" "${base_url}/${archive_name}"
	curl -fsSL --retry 3 -o "${tmp_dir}/SHA256SUMS" "${base_url}/SHA256SUMS"

	expected=$(awk -v f="$archive_name" '{ sub(/\r$/, "", $2); if ($2 == f || $2 == "*"f) { print $1; exit } }' "${tmp_dir}/SHA256SUMS")
	[ -n "$expected" ] || fail "missing checksum entry for '$archive_name' in SHA256SUMS"

	if command -v sha256sum >/dev/null 2>&1; then
		actual=$(cd "$tmp_dir" && sha256sum "$archive_name" | awk '{print $1}')
	elif command -v shasum >/dev/null 2>&1; then
		actual=$(cd "$tmp_dir" && shasum -a 256 "$archive_name" | awk '{print $1}')
	else
		fail "neither 'sha256sum' nor 'shasum' is available to verify Rightstamp download"
	fi
	actual="${actual#\\}"
	[ "$actual" = "$expected" ] || fail "SHA-256 checksum mismatch for '$archive_name'"

	if [ "$ARCHIVE_EXT" = "zip" ]; then
		if command -v unzip >/dev/null 2>&1; then
			unzip -q -o "${tmp_dir}/${archive_name}" -d "$tmp_dir"
		elif command -v powershell.exe >/dev/null 2>&1; then
			win_zip="${tmp_dir}/${archive_name}"
			win_dst="$tmp_dir"
			if command -v cygpath >/dev/null 2>&1; then
				win_zip=$(cygpath -w "$win_zip")
				win_dst=$(cygpath -w "$win_dst")
			fi
			ZIP_SRC="$win_zip" ZIP_DST="$win_dst" powershell.exe -NoProfile -Command \
				'Expand-Archive -LiteralPath $env:ZIP_SRC -DestinationPath $env:ZIP_DST -Force'
		else
			fail "'unzip' is required to extract ${archive_name}"
		fi
	else
		tar -xzf "${tmp_dir}/${archive_name}" -C "$tmp_dir"
	fi

	[ -f "${tmp_dir}/${BIN_NAME}" ] || fail "downloaded archive did not contain '${BIN_NAME}'"
	if [ "$PLATFORM" != "windows" ]; then
		chmod 0755 "${tmp_dir}/${BIN_NAME}"
	fi
	if [ "$PLATFORM" = "macos" ] && command -v xattr >/dev/null 2>&1; then
		xattr -d com.apple.quarantine "${tmp_dir}/${BIN_NAME}" 2>/dev/null || true
	fi

	mv -f "${tmp_dir}/${BIN_NAME}" "$cached_bin"
	rm -rf "$tmp_dir"
	trap - EXIT INT TERM
	printf '%s\n' "$cached_bin"
}

resolve_rightstamp_binary() {
	if [ -n "${RIGHTSTAMP_VERSION:-}" ]; then
		pin="${RIGHTSTAMP_VERSION#v}"
		if [ "$pin" = "latest" ]; then
			latest_ver=$(resolve_latest_version)
			if cand=$(find_installed_candidate "exact" "$latest_ver"); then
				printf '%s\n' "$cand"
			else
				ensure_cached_version "$latest_ver"
			fi
			return 0
		fi
		if cand=$(find_installed_candidate "exact" "$pin"); then
			printf '%s\n' "$cand"
		else
			ensure_cached_version "$pin"
		fi
		return 0
	fi

	if min_ver=$(read_config_min_version); then
		if cand=$(find_installed_candidate "min" "$min_ver"); then
			printf '%s\n' "$cand"
			return 0
		fi
		# Check cached versions >= min_ver before hitting the network
		if [ -d "$CACHE_BASE" ]; then
			for entry in "$CACHE_BASE"/*/"$BIN_NAME"; do
				[ -x "$entry" ] || continue
				c_ver=$(extract_binary_core_version "$entry" || true)
				if [ -n "$c_ver" ] && semver_ge "$c_ver" "$min_ver"; then
					printf '%s\n' "$entry"
					return 0
				fi
			done
		fi
		latest_ver=$(resolve_latest_version)
		if ! semver_ge "$latest_ver" "$min_ver"; then
			fail "rightstamp.toml requires min_version = \"${min_ver}\", while latest published release is ${latest_ver}"
		fi
		ensure_cached_version "$latest_ver"
		return 0
	fi

	if cand=$(find_installed_candidate "any" ""); then
		printf '%s\n' "$cand"
		return 0
	fi
	if [ -d "$CACHE_BASE" ]; then
		for entry in "$CACHE_BASE"/*/"$BIN_NAME"; do
			if [ -x "$entry" ]; then
				printf '%s\n' "$entry"
				return 0
			fi
		done
	fi
	latest_ver=$(resolve_latest_version)
	ensure_cached_version "$latest_ver"
}

has_partially_staged_files() {
	unstaged=$(git diff --name-only)
	[ -n "$unstaged" ] || return 1
	printf '%s\n' "$STAGED_LIST" | while IFS= read -r staged_path; do
		[ -n "$staged_path" ] || continue
		if printf '%s\n' "$unstaged" | grep -Fxq "$staged_path"; then
			exit 0
		fi
	done
}

detect_platform
RIGHTSTAMP_BIN=$(resolve_rightstamp_binary)

case "$HOOK_MODE" in
	check)
		if ! git diff --cached --name-only -z --diff-filter=ACMR | xargs -0 "$RIGHTSTAMP_BIN" check --; then
			fail "one or more staged files have missing or outdated copyright headers (run: rightstamp fix)"
		fi
		;;
	fix)
		if has_partially_staged_files; then
			printf 'rightstamp-hook: partially staged file(s) detected (git add -p); running read-only check to preserve unstaged changes\n' >&2
			if ! git diff --cached --name-only -z --diff-filter=ACMR | xargs -0 "$RIGHTSTAMP_BIN" check --; then
				fail "partially staged file(s) need copyright header updates; run 'rightstamp fix' and stage your hunks again"
			fi
		else
			git diff --cached --name-only -z --diff-filter=ACMR | xargs -0 "$RIGHTSTAMP_BIN" fix --
			git diff --cached --name-only -z --diff-filter=ACMR | xargs -0 git --literal-pathspecs add --
		fi
		;;
	*)
		fail "invalid RIGHTSTAMP_HOOK_MODE='$HOOK_MODE' (expected 'fix' or 'check')"
		;;
esac
