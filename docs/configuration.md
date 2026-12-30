# Configuration & Behaviour Reference

## 1. Config Discovery

When `--config <path>` is not provided, Rightstamp walks upward from the current working directory to the git repository root (supporting both `.git` directories and `.git` worktree/submodule files) and looks for:

1. `rightstamp.toml`
2. `.rightstamp.toml`

If an explicit `--config <path>` is given, Rightstamp validates that file directly and resolves relative `[[license]].file` paths against the config file's parent directory.

## 2. Schema Reference

Configuration validation is strict: unknown keys outside `[props]` and `[comment_styles.*]`, malformed globs, invalid RE2 regexes, unknown style names, missing referenced files, and template syntax errors are all reported in a single pass.

### IDE Autocomplete & JSON Schema

Every GitHub Release publishes `rightstamp.schema.json`. Add a `#:schema` directive at the top of `rightstamp.toml` for
completion, hover docs, and validation in JetBrains IDEs and VS Code (Taplo / Even Better TOML):

```toml
#:schema https://github.com/itergen-systems/Rightstamp/releases/latest/download/rightstamp.schema.json
```

### Top-Level Keys

```toml
min_version = "0.2.1"
preamble_blank_lines = 1
header_blank_lines = 1
excludes = ["vendor/**", "build/**", "regex:\\.generated\\."]
```

- `min_version` *(optional `string`, strict `X.Y.Z`)*: Minimum required Rightstamp SemVer version. Evaluated before all
  other configuration keys and templates so older local binaries immediately fail with an actionable upgrade message
  rather than reporting unknown-key or unknown-filter errors. Pre-release and development builds (`0.2.1-rc.1`,
  `0.2.1-dev+...`) satisfy `min_version = "0.2.1"`.
- `preamble_blank_lines` *(optional `integer`, `0` or `1`, default `1`)*: Number of blank lines inserted between a file preamble (such as `<?php`, `<?xml ... ?>`, `#!`, or Docker parser directives) and the copyright header. Can be overridden per `[[style]]` rule.
- `header_blank_lines` *(optional `integer`, `1` or `2`, default `1`)*: Number of blank lines inserted between the copyright header and the first line of the body (files with an empty body receive no trailing blank lines). Can be overridden per `[[style]]` rule.
- `excludes` *(optional `string[]`)*: Global exclusion patterns evaluated before every `[[license]]` rule.

### `[git]`

```toml
[git]
follow_renames = true
respect_gitignore = true
```

- `follow_renames` *(bool, default `true`)*: Trace file creation history across committed renames (`git log --follow` / `-M`) and uncommitted staged renames (`git mv`).
- `respect_gitignore` *(bool, default `true`)*: Respect `.gitignore` rules during full-repository scans and directory expansion.

### `[props]`

```toml
[props]
owner = "Itergen Systems Ltd."
internal = true
year_floor = 2020
tags = ["core", "cpp"]
```

Custom properties available in templates via `{{ props.<name> }}` (and top-level `{{ <name> }}` when not shadowed by a built-in). Supported value types: `string`, `bool`, `integer`, and `string[]`.

### `[[license]]`

At least one `[[license]]` table is required.

```toml
[[license]]
name = "proprietary"
includes = ["**/*"]
excludes = ["docs/**"]
text = """
Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }} All rights reserved.
"""
replaces = ['(?i)copyright \(c\) \d{4}(-\d{4})? Legacy Corp']

[license.props]
owner = "Override Owner"
```

- `name` *(required `string`)*: Unique, non-empty identifier (exposed to templates as `{{ license }}`).
- `includes` *(required `string[]`, non-empty)*: Glob or `regex:` patterns matching repository-relative paths.
- `excludes` *(optional `string[]`)*: Scope-level exclusions.
- `text` *(optional `string`)*: Inline licence template text.
- `file` *(optional `string`)*: Relative path to a regular licence template file confined within the config file's directory (absolute paths, parent-directory escapes outside the config directory, and symlinks are rejected). Mutually exclusive with `text`; exactly one of `text` or `file` is required.
- `replaces` *(optional `string[]`)*: RE2 regex patterns identifying legacy or existing headers to replace in place (tested against both raw and comment-stripped text).
- `props` *(optional table)*: Per-licence property overrides merged over top-level `[props]`.

### `[[style]]`

Overrides built-in comment styles for specific file extensions or exact filenames.

```toml
[[style]]
extensions = ["php", "js", "ts"]
filenames = ["CustomBuild"]
style = "slashstar"
accept = ["slashstar", "javadoc", "doubleslash"]
preamble_blank_lines = 0
header_blank_lines = 2
```

- `extensions` *(optional `string[]`)*: File extensions (leading `.` optional, matched case-insensitively).
- `filenames` *(optional `string[]`)*: Exact basenames (e.g. `Makefile`, `CMakeLists.txt`). At least one of `extensions` or `filenames` is required.
- `style` *(required `string`)*: Primary comment style name used when inserting or normalising headers.
- `accept` *(optional `string[]`)*: Comment styles recognised when scanning existing headers. Defaults to `[style]` when omitted; `style` is always accepted. Existing headers matched in another accepted style are normalised to `style` in `fix` mode.
- `preamble_blank_lines` *(optional `integer`, `0` or `1`)*: Overrides the top-level `preamble_blank_lines` setting for files matched by this rule. Inherits the top-level value (default `1`) when omitted.
- `header_blank_lines` *(optional `integer`, `1` or `2`)*: Overrides the top-level `header_blank_lines` setting for files matched by this rule. Inherits the top-level value (default `1`) when omitted.

### `[comment_styles.<name>]`

Defines a custom comment style (or overrides a built-in style):

```toml
[comment_styles.ocaml]
open = "(*"
line = " * "
close = " *)"

[comment_styles.hash_closed]
line = "# "
pad_bottom = true

[comment_styles.hash_framed]
line = "# "
pad_top = true
pad_bottom = true
```

A custom style must define either a non-empty `line` prefix containing at least one non-whitespace character (line style) or both `open` and `close` (block style, with optional `line` prefix).

- `open`, `close` *(optional `string`, block styles)*: Opening and closing delimiters; must either both be set or both be omitted.
- `line` *(optional `string`)*: Per-line prefix. Required (with non-whitespace characters) for line styles; optional for block styles.
- `pad_top`, `pad_bottom` *(optional `bool`, default `false`, line styles only)*: Emit a bare (right-trimmed) `line` prefix line above and/or below the header without turning the style into a block comment (e.g. `#` for `line = "# "`). Cannot be combined with `open` / `close`.

## 3. Scope Matching & Precedence

Paths are normalised to POSIX `/` separators and matched **case-sensitively** on all operating systems.

### Pattern Syntax
- **Globs (default):**
  - `*` matches any characters except `/`
  - `?` matches one character except `/`
  - `**` matches zero or more path segments (`src/**/test/*.cpp`, `vendor/**`, `**/*`)
  - `[abc]`, `[a-z]`, `[!a-z]` / `[^a-z]` character classes (never match `/`)
  - `{a,b}` brace expansion (including nested braces such as `{src,include}/**/*.{c,h}{,pp}`)
  - `\` escapes literal metacharacters
- **Regex (`regex:` prefix):**
  - Compiled with RE2 and matched with partial match (e.g. `"regex:^src/.*\\.gen\\.(cpp|hpp)$"`).

### Evaluation Order
1. `.git` and `.git/**` are always excluded implicitly.
2. Top-level `excludes` are evaluated next; matching files are excluded.
3. `[[license]]` blocks are evaluated top to bottom; **the first matching block wins**.
4. Files matching no block are skipped.

## 4. Built-in Comment Styles & Defaults

| Style | Kind | Delimiters |
|---|---|---|
| `slashstar` | Block | `/*` / ` * ` / ` */` |
| `javadoc` | Block | `/**` / ` * ` / ` */` |
| `doubleslash` | Line | `// ` |
| `hash` | Line | `# ` |
| `html` | Block | `<!--` / `  ` / `-->` |
| `sql` | Line | `-- ` |
| `semicolon` | Line | `; ` |
| `bat` | Line | `REM ` |

Block styles always render multi-line and trim trailing spaces on blank lines (` *`, `//`, `#`).

### Default Language Mappings
- **C-family** (`c`, `h`, `cc`, `hh`, `cpp`, `hpp`, `cxx`, `hxx`, `ixx`, `cppm`, `cs`, `java`, `js`, `jsx`, `mjs`, `cjs`, `ts`, `tsx`, `mts`, `cts`, `php`, `go`, `rs`, `swift`, `kt`, `kts`, `scala`, `css`, `scss`, `less`, `dart`, `groovy`, `gradle`, `proto`): `slashstar` accepting `["slashstar", "javadoc", "doubleslash"]`.
- **Hash-family** (`py`, `pyi`, `sh`, `bash`, `zsh`, `ksh`, `rb`, `pl`, `pm`, `r`, `yaml`, `yml`, `toml`, `cmake`, `mk`, `ps1`, `psm1`, `psd1`, `tf`, `tfvars`, `dockerfile`, plus `Makefile`, `GNUmakefile`, `Dockerfile`, `Containerfile`, `CMakeLists.txt`, `Jenkinsfile`, `Vagrantfile`, `Rakefile`, `Gemfile`): `hash`.
- **Markup** (`html`, `htm`, `xml`, `xhtml`, `xsd`, `xsl`, `xslt`, `vue`, `svelte`): `html`.
- **SQL / Lua / Haskell** (`sql`, `lua`, `hs`): `sql`.
- **Semicolon** (`ini`, `asm`, `s`, `lisp`, `cl`, `clj`, `cljs`, `el`): `semicolon`.
- **Batch** (`bat`, `cmd`): `bat`.

Files with no configured or built-in style (e.g. `.json`, `.lock`, `.txt`) are skipped safely.

## 5. Preambles, Header Detection & Year Calculation

### Preambles & Preservation
- Preserves UTF-8 BOM (`\xEF\xBB\xBF`) and the file's line ending (`\n` vs `\r\n`).
- Skips binary files (NUL byte in first 8 KiB), Git LFS v1 pointer files, empty/whitespace-only files, and symlinks.
- Inserts headers cleanly after single or stacked preambles: `#!` shebang, `<?php`, `<?xml ... ?>`, `<!DOCTYPE ...>`, Python PEP 263 `# coding:` comments, Go `//go:build` / `// +build` tags, and leading BuildKit Docker parser directives (`# syntax=`, `# escape=`, `# check=`) in Dockerfiles (`Dockerfile`, `Containerfile`, `*.dockerfile`, `*.containerfile`, `Dockerfile.*`, `Containerfile.*`).

### Leading Comment Classification
1. **Exact match** in primary style with canonical spacing -> unchanged (idempotent).
2. **Outdated or legacy header** (matches any `replaces` regex, or matches target text ignoring year ranges and accepted comment styles) -> replaced in place and normalised to `style`.
3. **Foreign third-party licence** (contains copyright/SPDX/licence indicators such as `Copyright`, `(c)`, `©`, `SPDX-License-Identifier`, `Licensed under`, `Permission is hereby granted`) -> left untouched.
4. **Ordinary code comment** -> header inserted above it without modifying the comment.

### Year & Author Semantics
- **Commit dates:** Extracted from git author date (`%aI`, recorded timezone — deterministic across CI/dev timezones and preserved across rebases).
- **`startYear`:** Earliest commit year in file history (following renames when enabled), or `currentYear` for untracked/uncommitted files.
- **`endYear`:**
  - Untracked, modified, or staged files: `currentYear` (no one-commit lag).
  - Clean tracked files in `check` mode: `lastCommitYear` (CI remains stable in future calendar years on untouched files).
  - Clean tracked files modified by `fix` (e.g. initial migration): `currentYear` so committing immediately matches CI.
- **`firstCommitYear` / `lastCommitYear`:** Raw git commit years (`Undefined` for untracked files).
- **`originalComment`:** Comment-stripped text of any existing leading comment block after BOM and preambles (`Undefined` if none), allowing templates to preserve pre-git years via `regexExtract` + `toInt`.
- **`authors`:** Deduplicated chronological list of `%aN` commit authors (respecting `.mailmap`), appending `git config user.name` on untracked or locally modified files.
