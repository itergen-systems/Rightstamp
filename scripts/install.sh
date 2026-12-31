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

# Rightstamp installer for Linux, macOS, and Git for Windows (POSIX sh).
#
# Usage:
#   curl -fsSL https://github.com/itergen-systems/Rightstamp/releases/latest/download/install.sh | sh
#   curl -fsSL https://github.com/itergen-systems/Rightstamp/releases/latest/download/install.sh | sh -s -- --user --yes

set -eu

REPO="itergen-systems/Rightstamp"
SCOPE="${RIGHTSTAMP_SCOPE:-}"
VERSION="${RIGHTSTAMP_VERSION:-latest}"
CUSTOM_DIR="${RIGHTSTAMP_INSTALL_DIR:-}"
MODIFY_PATH="auto"
UNINSTALL=0
ASSUME_YES=0

usage() {
	cat <<'EOF'
Usage: install.sh [options]

Options:
  --user               Install for the current user (default in non-interactive mode)
  --system             Install system-wide for all users (requires sudo / Administrator)
  --scope <scope>      Explicit install scope: 'user' or 'system'
  --version <ver>      Version to install (e.g. '0.2.0' or 'latest'; default: 'latest')
  --to <dir>           Install binary directly into <dir> (overrides vendor layout)
  --modify-path        Append symlink bin dir to shell profile on Unix if missing from PATH
  --no-modify-path     Do not modify PATH (Windows Registry or Unix shell profiles)
  --uninstall          Remove Rightstamp from the selected scope (or --to directory)
  -y, --yes            Non-interactive mode; accept defaults without prompting
  -h, --help           Show this help message

Environment variables:
  RIGHTSTAMP_SCOPE        Default install scope ('user' or 'system')
  RIGHTSTAMP_VERSION      Default version to install
  RIGHTSTAMP_INSTALL_DIR  Custom target directory (equivalent to --to)
  GITHUB_TOKEN / GH_TOKEN Optional token for authenticated GitHub API requests
EOF
}

fail() {
	printf 'rightstamp-install: error: %s\n' "$*" >&2
	exit 1
}

info() {
	printf '  %s\n' "$*"
}

while [ "$#" -gt 0 ]; do
	case "$1" in
		--user)
			SCOPE="user"
			;;
		--system)
			SCOPE="system"
			;;
		--scope)
			[ "$#" -ge 2 ] || fail "--scope requires a value ('user' or 'system')"
			SCOPE="$2"
			shift
			;;
		--scope=*)
			SCOPE="${1#--scope=}"
			;;
		--version)
			[ "$#" -ge 2 ] || fail "--version requires a value"
			VERSION="$2"
			shift
			;;
		--version=*)
			VERSION="${1#--version=}"
			;;
		--to)
			[ "$#" -ge 2 ] || fail "--to requires a directory path"
			CUSTOM_DIR="$2"
			shift
			;;
		--to=*)
			CUSTOM_DIR="${1#--to=}"
			;;
		--modify-path)
			MODIFY_PATH="yes"
			;;
		--no-modify-path)
			MODIFY_PATH="no"
			;;
		--uninstall)
			UNINSTALL=1
			;;
		-y|--yes)
			ASSUME_YES=1
			;;
		-h|--help)
			usage
			exit 0
			;;
		*)
			fail "unknown option '$1' (run with --help for usage)"
			;;
	esac
	shift
done

detect_platform() {
	uname_s=$(uname -s 2>/dev/null || printf 'unknown')
	uname_m=$(uname -m 2>/dev/null || printf 'unknown')

	case "$uname_s" in
		Linux*)
			PLATFORM="linux"
			ARCHIVE_EXT="tar.gz"
			BIN_NAME="rightstamp"
			;;
		Darwin*)
			PLATFORM="macos"
			ARCHIVE_EXT="tar.gz"
			BIN_NAME="rightstamp"
			;;
		MINGW*|MSYS*|CYGWIN*)
			PLATFORM="windows"
			ARCHIVE_EXT="zip"
			BIN_NAME="rightstamp.exe"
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

compute_default_paths() {
	req_scope="$1"
	case "$PLATFORM:$req_scope" in
		linux:user)
			data_root="${XDG_DATA_HOME:-$HOME/.local/share}"
			VENDOR_APP_DIR="${data_root}/itergen-systems/rightstamp"
			INSTALL_BIN_DIR="${VENDOR_APP_DIR}/bin"
			SYMLINK_DIR="${XDG_BIN_HOME:-$HOME/.local/bin}"
			;;
		linux:system)
			VENDOR_APP_DIR="/opt/itergen-systems/rightstamp"
			INSTALL_BIN_DIR="${VENDOR_APP_DIR}/bin"
			SYMLINK_DIR="/usr/local/bin"
			;;
		macos:user)
			VENDOR_APP_DIR="$HOME/Library/Application Support/Itergen Systems/Rightstamp"
			INSTALL_BIN_DIR="${VENDOR_APP_DIR}/bin"
			SYMLINK_DIR="$HOME/.local/bin"
			;;
		macos:system)
			VENDOR_APP_DIR="/Library/Application Support/Itergen Systems/Rightstamp"
			INSTALL_BIN_DIR="${VENDOR_APP_DIR}/bin"
			SYMLINK_DIR="/usr/local/bin"
			;;
		windows:user)
			local_app_data="${LOCALAPPDATA:-$HOME/AppData/Local}"
			if command -v cygpath >/dev/null 2>&1; then
				local_app_data=$(cygpath -u "$local_app_data")
			fi
			VENDOR_APP_DIR="${local_app_data}/Programs/Itergen Systems/Rightstamp"
			INSTALL_BIN_DIR="${VENDOR_APP_DIR}/bin"
			SYMLINK_DIR=""
			;;
		windows:system)
			prog_files="${PROGRAMFILES:-/c/Program Files}"
			if command -v cygpath >/dev/null 2>&1; then
				prog_files=$(cygpath -u "$prog_files")
			fi
			VENDOR_APP_DIR="${prog_files}/Itergen Systems/Rightstamp"
			INSTALL_BIN_DIR="${VENDOR_APP_DIR}/bin"
			SYMLINK_DIR=""
			;;
		*)
			fail "invalid install scope '$req_scope' (expected 'user' or 'system')"
			;;
	esac
}

describe_scope_path() {
	compute_default_paths "$1"
	if [ -n "$SYMLINK_DIR" ]; then
		printf '%s (symlinked into %s)' "$INSTALL_BIN_DIR" "$SYMLINK_DIR"
	else
		printf '%s' "$INSTALL_BIN_DIR"
	fi
}

has_interactive_tty() {
	[ "$ASSUME_YES" -eq 0 ] && [ -t 1 ] && ( : </dev/tty >/dev/tty ) 2>/dev/null
}

select_scope_interactive() {
	user_desc=$(describe_scope_path "user")
	sys_desc=$(describe_scope_path "system")
	action_label="Install"
	[ "$UNINSTALL" -eq 1 ] && action_label="Uninstall"

	# Attempt arrow-key ANSI TUI when terminal supports stty raw mode
	if [ "${TERM:-dumb}" != "dumb" ] && saved_stty=$(stty -g </dev/tty 2>/dev/null); then
		selected=0
		esc=$(printf '\033')
		restore_tty() {
			stty "$saved_stty" </dev/tty 2>/dev/null || true
			printf '%s[?25h' "$esc" >/dev/tty 2>/dev/null || true
		}
		trap 'restore_tty; exit 130' INT TERM

		render_menu() {
			if [ "$1" -eq 1 ]; then
				printf '%s[4A' "$esc" >/dev/tty
			fi
			if [ "$selected" -eq 0 ]; then
				printf '  %s[36;1m> User-scoped (Recommended)%s[0m\r\n' "$esc" "$esc" >/dev/tty
				printf '      %s\r\n' "$user_desc" >/dev/tty
				printf '    System-wide (requires sudo / Administrator)\r\n' >/dev/tty
				printf '      %s\r\n' "$sys_desc" >/dev/tty
			else
				printf '    User-scoped (Recommended)\r\n' >/dev/tty
				printf '      %s\r\n' "$user_desc" >/dev/tty
				printf '  %s[36;1m> System-wide (requires sudo / Administrator)%s[0m\r\n' "$esc" "$esc" >/dev/tty
				printf '      %s\r\n' "$sys_desc" >/dev/tty
			fi
		}

		printf '\n%s[1mRightstamp — Choose %s Scope%s[0m (Use Up/Down arrows, Enter to confirm)\n' "$esc" "$action_label" "$esc" >/dev/tty
		printf '%s[?25l' "$esc" >/dev/tty
		stty -icanon -echo min 1 time 0 </dev/tty 2>/dev/null || true
		render_menu 0

		while :; do
			key=$(dd bs=1 count=1 </dev/tty 2>/dev/null || printf '')
			case "$key" in
				""|"$(printf '\n')"|"$(printf '\r')")
					break
					;;
				1)
					selected=0
					render_menu 1
					;;
				2)
					selected=1
					render_menu 1
					;;
				k|K)
					selected=0
					render_menu 1
					;;
				j|J)
					selected=1
					render_menu 1
					;;
				q|Q)
					restore_tty
					printf '\nCancelled.\n' >/dev/tty
					exit 1
					;;
				"$esc")
					seq1=$(dd bs=1 count=1 </dev/tty 2>/dev/null || printf '')
					if [ "$seq1" = "[" ] || [ "$seq1" = "O" ]; then
						seq2=$(dd bs=1 count=1 </dev/tty 2>/dev/null || printf '')
						case "$seq2" in
							A)
								selected=0
								render_menu 1
								;;
							B)
								selected=1
								render_menu 1
								;;
						esac
					fi
					;;
			esac
		done

		restore_tty
		trap - INT TERM
		printf '\n' >/dev/tty
		if [ "$selected" -eq 0 ]; then
			SCOPE="user"
		else
			SCOPE="system"
		fi
		return 0
	fi

	# Fallback to numeric input when raw TTY mode is unavailable
	printf '\nRightstamp — Choose %s Scope:\n' "$action_label" >/dev/tty
	printf '  [1] User-scoped (Recommended): %s\n' "$user_desc" >/dev/tty
	printf '  [2] System-wide (sudo/Admin):  %s\n' "$sys_desc" >/dev/tty
	while :; do
		printf 'Select [1/2] (default: 1): ' >/dev/tty
		IFS= read -r answer </dev/tty || answer="1"
		case "$answer" in
			""|1|u|U|user|User)
				SCOPE="user"
				break
				;;
			2|s|S|system|System)
				SCOPE="system"
				break
				;;
			*)
				printf 'Please enter 1 or 2.\n' >/dev/tty
				;;
		esac
	done
}

run_privileged() {
	if [ "$SCOPE" = "system" ] && [ "$PLATFORM" != "windows" ] && [ "$(id -u)" -ne 0 ]; then
		command -v sudo >/dev/null 2>&1 || fail "system-wide install requires root privileges, and 'sudo' was not found"
		sudo "$@"
	else
		"$@"
	fi
}

update_windows_registry_path() {
	mode="$1" # add | remove
	win_bin_dir="$2"
	reg_target="User"
	[ "$SCOPE" = "system" ] && reg_target="Machine"

	command -v powershell.exe >/dev/null 2>&1 || return 0
	TARGET_SCOPE="$reg_target" TARGET_DIR="$win_bin_dir" OP_MODE="$mode" powershell.exe -NoProfile -Command '
		$scope = $env:TARGET_SCOPE
		$dir = $env:TARGET_DIR.TrimEnd("\")
		$current = [Environment]::GetEnvironmentVariable("Path", $scope)
		$parts = @()
		if (-not [string]::IsNullOrEmpty($current)) {
			$parts = $current -split ";" | Where-Object { $_ -ne "" }
		}
		if ($env:OP_MODE -eq "add") {
			$exists = $parts | Where-Object { $_.TrimEnd("\") -ieq $dir }
			if (-not $exists) {
				$newPath = (($parts + $dir) -join ";")
				[Environment]::SetEnvironmentVariable("Path", $newPath, $scope)
			}
		} else {
			$filtered = @($parts | Where-Object { $_.TrimEnd("\") -ine $dir })
			if ($filtered.Count -ne $parts.Count) {
				[Environment]::SetEnvironmentVariable("Path", ($filtered -join ";"), $scope)
			}
		}
	' >/dev/null 2>&1 || true
}

resolve_version() {
	req="$1"
	req="${req#v}"
	if [ "$req" != "latest" ]; then
		case "$req" in
			*[!0-9A-Za-z.-]*|"")
				fail "invalid version '$1'"
				;;
		esac
		printf '%s\n' "$req"
		return 0
	fi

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
	[ -n "$tag" ] || fail "could not resolve latest Rightstamp release version (pass --version <X.Y.Z>)"
	printf '%s\n' "$tag"
}

verify_sha256() {
	file_path="$1"
	sums_path="$2"
	asset_name="$3"

	expected=$(awk -v f="$asset_name" '{ sub(/\r$/, "", $2); if ($2 == f || $2 == "*"f) { print $1; exit } }' "$sums_path")
	[ -n "$expected" ] || fail "missing checksum entry for '$asset_name' in SHA256SUMS"

	dir_part=$(dirname "$file_path")
	base_part=$(basename "$file_path")
	if command -v sha256sum >/dev/null 2>&1; then
		actual=$(cd "$dir_part" && sha256sum "$base_part" | awk '{print $1}')
	elif command -v shasum >/dev/null 2>&1; then
		actual=$(cd "$dir_part" && shasum -a 256 "$base_part" | awk '{print $1}')
	else
		fail "neither 'sha256sum' nor 'shasum' was found to verify download integrity"
	fi
	actual="${actual#\\}"

	[ "$actual" = "$expected" ] || fail "SHA-256 checksum mismatch for '$asset_name' (expected $expected, got $actual)"
}

toml_escape() {
	printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g'
}

write_install_receipt() {
	receipt_tmp="${TMP_DIR}/install.toml"
	receipt_app_dir="$VENDOR_APP_DIR"
	receipt_bin_dir="$INSTALL_BIN_DIR"
	receipt_symlink=""
	if [ -n "$SYMLINK_DIR" ]; then
		receipt_symlink="${SYMLINK_DIR}/${BIN_NAME}"
	fi

	if [ "$PLATFORM" = "windows" ] && command -v cygpath >/dev/null 2>&1; then
		[ -n "$receipt_app_dir" ] && receipt_app_dir=$(cygpath -w "$receipt_app_dir")
		receipt_bin_dir=$(cygpath -w "$receipt_bin_dir")
	fi

	receipt_modify_path="false"
	if [ "$PLATFORM" = "windows" ]; then
		if [ "$MODIFY_PATH" != "no" ] && [ -z "$CUSTOM_DIR" ]; then
			receipt_modify_path="true"
		fi
	elif [ "$MODIFY_PATH" = "yes" ]; then
		receipt_modify_path="true"
	fi

	receipt_scope="$SCOPE"
	if [ -z "$VENDOR_APP_DIR" ]; then
		receipt_scope="custom"
	fi

	{
		printf 'schema_version = 1\n'
		printf 'install_method = "standalone"\n'
		printf 'scope = "%s"\n' "$(toml_escape "$receipt_scope")"
		printf 'modify_path = %s\n' "$receipt_modify_path"
		if [ -n "$receipt_app_dir" ]; then
			printf 'app_dir = "%s"\n' "$(toml_escape "$receipt_app_dir")"
		fi
		printf 'bin_dir = "%s"\n' "$(toml_escape "$receipt_bin_dir")"
		if [ -n "$receipt_symlink" ]; then
			printf 'symlink_path = "%s"\n' "$(toml_escape "$receipt_symlink")"
		fi
	} > "$receipt_tmp"

	if [ -n "$VENDOR_APP_DIR" ]; then
		receipt_dest="${VENDOR_APP_DIR}/install.toml"
	else
		receipt_dest="${INSTALL_BIN_DIR}/.rightstamp-install.toml"
	fi
	run_privileged cp "$receipt_tmp" "$receipt_dest"
	if [ "$PLATFORM" != "windows" ]; then
		run_privileged chmod 0644 "$receipt_dest"
	fi
}

detect_platform
command -v curl >/dev/null 2>&1 || fail "'curl' is required to download Rightstamp"

if [ -n "$CUSTOM_DIR" ]; then
	SCOPE="${SCOPE:-custom}"
	VENDOR_APP_DIR=""
	INSTALL_BIN_DIR="$CUSTOM_DIR"
	SYMLINK_DIR=""
else
	if [ -z "$SCOPE" ]; then
		if has_interactive_tty; then
			select_scope_interactive
		else
			SCOPE="user"
		fi
	fi
	case "$SCOPE" in
		user|User|USER) SCOPE="user" ;;
		system|System|SYSTEM) SCOPE="system" ;;
		*) fail "invalid scope '$SCOPE' (expected 'user' or 'system')" ;;
	esac
	compute_default_paths "$SCOPE"
fi

# On Windows system-wide scope from Git Bash, verify elevation or delegate via PowerShell UAC
if [ "$PLATFORM" = "windows" ] && [ "$SCOPE" = "system" ]; then
	is_admin=$(powershell.exe -NoProfile -Command '([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)' 2>/dev/null | tr -d '\r[:space:]' || printf 'False')
	if [ "$is_admin" != "True" ]; then
		fail "system-wide installation on Windows requires an elevated Administrator shell (or run install.ps1 for interactive UAC elevation)"
	fi
fi

DEST_BIN="${INSTALL_BIN_DIR}/${BIN_NAME}"

if [ "$UNINSTALL" -eq 1 ]; then
	if [ -n "$SYMLINK_DIR" ] && [ -L "${SYMLINK_DIR}/${BIN_NAME}" ]; then
		run_privileged rm -f "${SYMLINK_DIR}/${BIN_NAME}"
		info "Removed symlink ${SYMLINK_DIR}/${BIN_NAME}"
	fi
	if [ -n "$VENDOR_APP_DIR" ] && [ -d "$VENDOR_APP_DIR" ]; then
		run_privileged rm -rf "$VENDOR_APP_DIR"
		vendor_parent=$(dirname "$VENDOR_APP_DIR")
		run_privileged rmdir "$vendor_parent" 2>/dev/null || true
		info "Removed ${VENDOR_APP_DIR}"
	elif [ -f "$DEST_BIN" ]; then
		run_privileged rm -f "$DEST_BIN"
		if [ -f "${INSTALL_BIN_DIR}/.rightstamp-install.toml" ]; then
			run_privileged rm -f "${INSTALL_BIN_DIR}/.rightstamp-install.toml"
		fi
		info "Removed ${DEST_BIN}"
	else
		info "Rightstamp was not installed at ${DEST_BIN}"
	fi

	if [ "$PLATFORM" = "windows" ] && [ "$MODIFY_PATH" != "no" ]; then
		win_dir="$INSTALL_BIN_DIR"
		if command -v cygpath >/dev/null 2>&1; then
			win_dir=$(cygpath -w "$INSTALL_BIN_DIR")
		fi
		update_windows_registry_path "remove" "$win_dir"
	fi
	printf 'Rightstamp uninstalled.\n'
	exit 0
fi

RESOLVED_VERSION=$(resolve_version "$VERSION")
RELEASE_TAG="v${RESOLVED_VERSION}"
ARCHIVE_NAME="rightstamp-${RESOLVED_VERSION}-${TARGET}.${ARCHIVE_EXT}"
BASE_URL="https://github.com/${REPO}/releases/download/${RELEASE_TAG}"

TMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/rightstamp-install.XXXXXX")
trap 'rm -rf "$TMP_DIR"' EXIT INT TERM

printf 'Installing Rightstamp %s (%s)...\n' "$RESOLVED_VERSION" "$TARGET"
curl -fsSL --retry 3 -o "${TMP_DIR}/${ARCHIVE_NAME}" "${BASE_URL}/${ARCHIVE_NAME}"
curl -fsSL --retry 3 -o "${TMP_DIR}/SHA256SUMS" "${BASE_URL}/SHA256SUMS"
verify_sha256 "${TMP_DIR}/${ARCHIVE_NAME}" "${TMP_DIR}/SHA256SUMS" "$ARCHIVE_NAME"

EXTRACT_DIR="${TMP_DIR}/extracted"
mkdir -p "$EXTRACT_DIR"
if [ "$ARCHIVE_EXT" = "zip" ]; then
	if command -v unzip >/dev/null 2>&1; then
		unzip -q -o "${TMP_DIR}/${ARCHIVE_NAME}" -d "$EXTRACT_DIR"
	elif command -v powershell.exe >/dev/null 2>&1; then
		win_zip="${TMP_DIR}/${ARCHIVE_NAME}"
		win_ext="$EXTRACT_DIR"
		if command -v cygpath >/dev/null 2>&1; then
			win_zip=$(cygpath -w "$win_zip")
			win_ext=$(cygpath -w "$win_ext")
		fi
		ZIP_SRC="$win_zip" ZIP_DST="$win_ext" powershell.exe -NoProfile -Command \
			'Expand-Archive -LiteralPath $env:ZIP_SRC -DestinationPath $env:ZIP_DST -Force'
	else
		fail "'unzip' is required to extract ${ARCHIVE_NAME}"
	fi
else
	tar -xzf "${TMP_DIR}/${ARCHIVE_NAME}" -C "$EXTRACT_DIR"
fi

[ -f "${EXTRACT_DIR}/${BIN_NAME}" ] || fail "archive did not contain '${BIN_NAME}'"

run_privileged mkdir -p "$INSTALL_BIN_DIR"
run_privileged cp "${EXTRACT_DIR}/${BIN_NAME}" "$DEST_BIN"
if [ "$PLATFORM" != "windows" ]; then
	run_privileged chmod 0755 "$DEST_BIN"
fi
if [ "$PLATFORM" = "macos" ] && command -v xattr >/dev/null 2>&1; then
	run_privileged xattr -d com.apple.quarantine "$DEST_BIN" 2>/dev/null || true
fi

EFFECTIVE_BIN="$DEST_BIN"
PATH_CHECK_DIR="$INSTALL_BIN_DIR"

if [ -n "$SYMLINK_DIR" ]; then
	run_privileged mkdir -p "$SYMLINK_DIR"
	run_privileged ln -sf "$DEST_BIN" "${SYMLINK_DIR}/${BIN_NAME}"
	EFFECTIVE_BIN="${SYMLINK_DIR}/${BIN_NAME}"
	PATH_CHECK_DIR="$SYMLINK_DIR"
fi

write_install_receipt

info "Installed binary: ${DEST_BIN}"
if [ -n "$SYMLINK_DIR" ]; then
	info "Linked command:   ${EFFECTIVE_BIN}"
fi

if [ "$PLATFORM" = "windows" ]; then
	if [ "$MODIFY_PATH" != "no" ] && [ -z "$CUSTOM_DIR" ]; then
		win_dir="$INSTALL_BIN_DIR"
		if command -v cygpath >/dev/null 2>&1; then
			win_dir=$(cygpath -w "$INSTALL_BIN_DIR")
		fi
		update_windows_registry_path "add" "$win_dir"
		info "Added '${win_dir}' to Windows ${SCOPE} PATH (restart open terminals to apply)."
	fi
else
	case ":${PATH}:" in
		*":${PATH_CHECK_DIR}:"*)
			;;
		*)
			if [ "$MODIFY_PATH" = "yes" ]; then
				profile_file="$HOME/.profile"
				case "${SHELL:-}" in
					*/zsh) profile_file="$HOME/.zshrc" ;;
					*/bash) [ -f "$HOME/.bashrc" ] && profile_file="$HOME/.bashrc" ;;
				esac
				export_line="export PATH=\"${PATH_CHECK_DIR}:\$PATH\""
				if [ ! -f "$profile_file" ] || ! grep -Fq "$PATH_CHECK_DIR" "$profile_file"; then
					printf '\n# Rightstamp\n%s\n' "$export_line" >> "$profile_file"
					info "Added '${PATH_CHECK_DIR}' to ${profile_file}"
				fi
			else
				printf '\nNote: "%s" is not currently on your PATH. Add it with:\n' "$PATH_CHECK_DIR"
				printf '  export PATH="%s:$PATH"\n' "$PATH_CHECK_DIR"
			fi
			;;
	esac
fi

printf 'Rightstamp %s is ready!\n' "$RESOLVED_VERSION"
