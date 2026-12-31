# Rightstamp

[![Release](https://img.shields.io/github/v/release/itergen-systems/Rightstamp)](https://github.com/itergen-systems/Rightstamp/releases/latest)
[![GitHub Marketplace](https://img.shields.io/badge/Marketplace-Rightstamp-blue?logo=github)](https://github.com/marketplace/actions/rightstamp)
[![Build & Test](https://github.com/itergen-systems/Rightstamp/actions/workflows/build-and-test.yml/badge.svg)](https://github.com/itergen-systems/Rightstamp/actions/workflows/build-and-test.yml)
[![Lint](https://github.com/itergen-systems/Rightstamp/actions/workflows/lint.yml/badge.svg)](https://github.com/itergen-systems/Rightstamp/actions/workflows/lint.yml)
[![License](https://img.shields.io/github/license/itergen-systems/Rightstamp)](LICENSE)

Rightstamp is a lightweight, IDE-agnostic CLI tool for managing copyright headers in git repositories. It replaces editor-specific copyright plugins with a single repository-level setup that works consistently across any editor, language, and operating system.

## Overview

- **Single self-contained binary:** No runtime dependencies (no JVM, Python, Node, or Docker). Built in C++20 for Linux, macOS, and Windows (including Git for Windows `sh`).
- **One config per repository:** Define licence scopes, custom properties, and comment styles in `rightstamp.toml` (or `.rightstamp.toml`), including multiple licence scopes side by side.
- **Git-backed years:** Exposes `startYear`, `endYear`, `firstCommitYear`, `lastCommitYear`, `currentYear`, and `originalComment` (tracing history through both committed and staged `git mv` renames with zero one-commit lag and CI stability across calendar years) so templates compose the exact year format you want.
- **Rich templating:** Dynamic `camelCase` built-in variables, `[props]` custom properties, local assignments (`set`), conditionals (`if`/`elif`/`else`), loops (`for`), fallbacks (`default`, `??`), pipe filters (`toInt`, `min`, `max`, etc.), and RE2 regex operations.
- **Smart header detection:** Replaces outdated headers and JetBrains legacy notices across accepted comment styles without duplicating, preserves third-party licences and ordinary docblocks, and respects file preambles (`#!`, `<?php`, `<?xml`, `<!DOCTYPE`, Python coding comments, Go build tags, Docker parser directives).
- **Plain git hooks and CI:** Works directly from `.githooks/pre-commit` with no hook framework required, plus read-only CI verification with shallow-clone detection and script-friendly exit codes.

## Installation

### Homebrew (macOS & Linux)

```sh
brew install itergen-systems/tap/rightstamp
```

### Scoop (Windows)

```powershell
scoop bucket add itergen-systems https://github.com/itergen-systems/scoop-bucket
scoop install rightstamp
```

### APT (Debian / Ubuntu)

Starting with the next release after `v0.1.1`, packages are published to our signed APT repository:

```sh
sudo install -d -m 0755 /usr/share/keyrings
curl -fsSL https://itergen-systems.github.io/apt/itergen-systems.gpg | sudo tee /usr/share/keyrings/itergen-systems.gpg >/dev/null
echo "deb [signed-by=/usr/share/keyrings/itergen-systems.gpg] https://itergen-systems.github.io/apt stable main" | sudo tee /etc/apt/sources.list.d/itergen-systems.list >/dev/null
sudo apt update && sudo apt install rightstamp
```

### Winget (Windows)

*(Pending initial submission to `microsoft/winget-pkgs`)*

```powershell
winget install ItergenSystems.Rightstamp
```

### Chocolatey (Windows)

*(Pending initial submission to the Chocolatey Community Repository)*

```powershell
choco install rightstamp
```

### Debian / Ubuntu (`.deb`) & Fedora / RHEL (`.rpm`)

Starting with the next release after `v0.1.1`, `.deb` and `.rpm` packages (`amd64`/`x86_64` and `arm64`/`aarch64`) are
attached directly to each [GitHub Release](https://github.com/itergen-systems/Rightstamp/releases/latest):

```sh
# Debian / Ubuntu
sudo apt install ./rightstamp_<version>_amd64.deb

# Fedora / RHEL
sudo dnf install ./rightstamp-<version>-1.x86_64.rpm
```

### Quick Install Script (Linux, macOS, and Git for Windows `sh`)

```sh
curl -fsSL https://github.com/itergen-systems/Rightstamp/releases/latest/download/install.sh | sh
```

### Quick Install Script (Windows PowerShell)

```powershell
irm https://github.com/itergen-systems/Rightstamp/releases/latest/download/install.ps1 | iex
```

Interactive terminals present an arrow-key selector to choose between a **User-scoped** install (no admin required) and
a **System-wide** install (`sudo` / UAC Administrator), installing under native vendor-scoped `Itergen Systems`
directories. For headless scripts, pass `--user --yes` (or `-Scope User -Yes` in PowerShell).

Standalone installations can be updated or removed directly from the CLI:

```sh
rightstamp self update --check     # check if a newer stable release is available
rightstamp self update             # update in place to the latest stable release
rightstamp self update 0.2.0       # install or roll back to a specific X.Y.Z release
rightstamp self uninstall          # remove the standalone installation (pass -y to skip prompt)
```

Installations managed by Homebrew, Scoop, APT, Winget, or Chocolatey should be upgraded and removed through their
respective package managers (`rightstamp self update --check` still reports available updates and shows the matching
package manager command).

## Building from Source

Requires CMake 3.25+, Ninja, a C++20 compiler (MSVC 2022+, GCC 12+, or Clang 15+), and [vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT` set.

```sh
# Debug build with Catch2 test suite
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure

# Optimised static single binary (Linux / macOS)
cmake --preset release
cmake --build --preset release

# Optimised static single binary (Windows, zero sidecar DLLs)
cmake --preset release-windows
cmake --build --preset release-windows
```

The built binary is written to `build/<preset>/bin/rightstamp` (or `rightstamp.exe`).

## Quick Start

Create a `rightstamp.toml` in your repository root (including the `#:schema` directive gives autocomplete and inline
validation in JetBrains IDEs and VS Code):

```toml
#:schema https://github.com/itergen-systems/Rightstamp/releases/latest/download/rightstamp.schema.json
min_version = "0.2.1"
preamble_blank_lines = 1 # set to 0 for no blank line after <?php, <?xml, #!, or Docker directives
header_blank_lines = 1   # set to 2 for two blank lines between the header and body
excludes = ["vendor/**", "node_modules/**", "rightstamp.toml"]

[git]
follow_renames = true
respect_gitignore = true

[props]
owner = "Example Ltd."

[comment_styles.hash_framed]
line = "# "
pad_top = true
pad_bottom = true

[[license]]
name = "oss-lib"
includes = ["modules/oss-lib/**"]
text = """
Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }}
SPDX-License-Identifier: MIT
"""

[[license]]
name = "proprietary"
includes = ["**/*"]
text = """
{% set headerYear = originalComment | regexExtract("Copyright \\(c\\) (\\d{4})", 1) | toInt %}
{% set creationYear = headerYear ?? startYear %}
Copyright (c) {{ creationYear }}{% if endYear > creationYear %}-{{ endYear }}{% endif %} {{ props.owner }} All rights reserved.
"""
replaces = ['(?i)copyright \(c\) \d{4}(-\d{4})? Legacy Corp']

[[style]]
extensions = ["php"]
style = "slashstar"
accept = ["slashstar", "javadoc", "doubleslash"]
preamble_blank_lines = 0
header_blank_lines = 2

[[style]]
extensions = ["sh"]
style = "hash_framed"
accept = ["hash_framed", "hash"]
```

## CLI Usage

```text
Usage: rightstamp <command> [options] [-- <paths>...]

Commands:
  check              Verify copyright headers without modifying files
  fix                Insert or update copyright headers in place
  self               Manage a standalone Rightstamp installation

Options:
  -c, --config <path>  Path to rightstamp.toml config file
      --allow-shallow  Allow running in a shallow git clone
      --dry-run        Preview changes without writing (fix mode only)
  -q, --quiet          Suppress normal output (errors still print to stderr)
  -v, --verbose        Show unchanged and skipped files with reasons
  -h, --help           Show this help message
  -V, --version        Show the Rightstamp version
```

For standalone installation management:

```text
Usage: rightstamp self <subcommand> [options]

Subcommands:
  update [version]   Update a standalone installation to the latest stable
                     release (or a specific X.Y.Z version)
  uninstall          Remove a standalone Rightstamp installation

Options:
      --check        Check for a newer stable release without updating (update only)
  -y, --yes          Skip confirmation prompts (uninstall only)
  -q, --quiet        Suppress normal output (errors still print to stderr)
  -v, --verbose      Show detailed diagnostic output
  -h, --help         Show this help message
```

### Exit Codes

| Code | Meaning |
|---|---|
| `0` | All files compliant (or updated successfully in `fix` mode) |
| `1` | One or more files need header updates (`check` or `fix --dry-run`) |
| `2` | Invalid CLI usage, config error, shallow clone, git/template/I/O error |

## Rollout

### Pre-commit Hook (`.githooks/pre-commit`)

#### Option A: Zero-setup self-bootstrapping hook (Recommended for teams)

Commit `rightstamp-hook.sh` as `.githooks/pre-commit`. On a teammate's first commit — whether from a terminal or a GUI
IDE (CLion, PhpStorm, VS Code) — it resolves the required version (`RIGHTSTAMP_VERSION` → `min_version` in
`rightstamp.toml` → `latest`), reuses any matching local install, or downloads and SHA-256-verifies Rightstamp into the
OS vendor cache directory in ~1s. It automatically stamps and re-stages cleanly staged files while falling back to
read-only `rightstamp check` if a file is partially staged (`git add -p`):

```sh
mkdir -p .githooks
curl -fsSL https://github.com/itergen-systems/Rightstamp/releases/latest/download/rightstamp-hook.sh -o .githooks/pre-commit
chmod +x .githooks/pre-commit
git config core.hooksPath .githooks
```

#### Option B: Minimal 2-line hook (when `rightstamp` is already on `PATH`)

Works with plain POSIX `sh` on Linux, macOS, and Git for Windows (passing `--` with zero paths is a clean no-op, so macOS `xargs -0` works safely even without GNU `-r`):

```sh
#!/bin/sh
set -e
git diff --cached --name-only -z --diff-filter=ACMR | xargs -0 rightstamp fix --
git diff --cached --name-only -z --diff-filter=ACMR | xargs -0 git --literal-pathspecs add --
```

Enable the hook directory once per clone:

```sh
git config core.hooksPath .githooks
```

### CI Verification

Always fetch full commit history (`fetch-depth: 0`) so first-commit years and rename chains resolve accurately. On GitHub Actions, use the built-in action (runs `rightstamp check` by default across Linux, macOS, and Windows runners, verifying `SHA256SUMS` and caching the binary):

```yaml
- uses: actions/checkout@v7
  with:
    fetch-depth: 0

- name: Check copyright headers
  uses: itergen-systems/Rightstamp@v0
```

You can also pin an exact release version, pass custom CLI arguments, or install `rightstamp` onto `PATH` for later steps:

```yaml
- uses: itergen-systems/Rightstamp@v0
  with:
    version: '0.1.0'                  # optional; defaults to the action ref's version
    args: 'check --config custom.toml' # or set install-only: 'true' to only add to PATH
```

### Migrating an Existing Repository

1. Add `rightstamp.toml` and `.githooks/pre-commit`.
2. Preview changes: `rightstamp fix --dry-run`
3. Apply across the repository: `rightstamp fix`
4. Review the diff and commit it as a single commit.
5. Add that commit SHA to `.git-blame-ignore-revs` so `git blame` stays clean.

## Reference Documentation

- [Configuration, Scopes, Comment Styles & Years](docs/configuration.md)
- [Templating, Built-in Variables & Filters](docs/templating.md)

## License

Licensed under the [Apache License, Version 2.0](LICENSE).

Copyright (c) 2026 Itergen Systems Ltd.

See [CONTRIBUTING.md](CONTRIBUTING.md), [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md), and [SECURITY.md](SECURITY.md) for contribution policies, community guidelines, and vulnerability reporting.
