# Templating Reference

Rightstamp renders licence headers using a built-in templating engine supporting variable interpolation, local assignments, conditionals, loops, fallbacks, pipe filters, and RE2 regular expressions.

## 1. Syntax & Escaping

- **Expression interpolation:** `{{ expr }}` (whitespace inside braces is ignored)
- **Statements:**
  - `{% set name = expr %}`
  - `{% if cond %} ... {% elif cond %} ... {% else %} ... {% endif %}`
  - `{% for item in list %} ... {% endfor %}`
- **Literal delimiter escaping:**
  - `\{\{` -> `{{`
  - `\}\}` -> `}}`
  - `\{\%` -> `{%`
  - `\%\}` -> `%}`
  - Other backslashes in raw text are preserved verbatim.
- **Whitespace control:**
  - Lines containing **only** a `{% ... %}` statement tag (and optional indentation/trailing whitespace) automatically omit their line and newline so multi-line `set`/`if`/`for` blocks never leave stray blank lines.
  - Explicit trim markers (`{{- ... -}}`, `{%- ... -%}`) strip all adjacent whitespace/newlines on the marked side.

Example preserving pre-git copyright years from an existing header, falling back to git history:

```toml
text = """
=== {{ project }} ({{ filename }}) ===

{% set headerYear = originalComment | regexExtract("Copyright \\(c\\) (\\d{4})", 1) | toInt %}
{% set creationYear = headerYear ?? startYear %}
Copyright (c) {{ creationYear }}{% if endYear > creationYear %}-{{ endYear }}{% endif %} {{ props.owner }}.
{% if props.spdx %}
SPDX-License-Identifier: {{ props.spdx }}
{% endif %}
"""
```

*(To pick the earlier of the existing header year and git's first commit year, use `{% set creationYear = startYear | min(headerYear) %}`.)*

## 2. Variables

### Built-in Variables (`camelCase`)

| Variable | Type | Description |
|---|---|---|
| `startYear` | `int` | Start year from git history (following renames), or `currentYear` for untracked files |
| `endYear` | `int` | `currentYear` for untracked/dirty/staged files (or clean files written by `fix`); `lastCommitYear` for clean tracked files |
| `currentYear` | `int` | Current calendar year |
| `firstCommitYear` | `int` or `Undefined` | Raw earliest git commit year (`Undefined` for untracked files) |
| `lastCommitYear` | `int` or `Undefined` | Raw latest git commit year (`Undefined` for untracked files) |
| `originalComment` | `string` or `Undefined` | Comment-stripped text of the leading comment block after BOM/preambles (`Undefined` if none) |
| `filepath` | `string` | Normalised repo-relative POSIX path (`src/config/loader.cpp`) |
| `dir` | `string` | Parent directory relative to repo root (`src/config`, or `""` at root) |
| `filename` | `string` | Basename (`loader.cpp`) |
| `fileStem` | `string` | Filename without extension (`loader`) |
| `fileExt` | `string` | Extension without leading dot (`cpp`, or `""` if none) |
| `license` | `string` | Matching `[[license]].name` |
| `project` | `string` | `props.project` if set, otherwise repository root directory name |
| `authors` | `list` | Chronological deduplicated git authors (joins with `", "` if printed directly) |

### Custom & Scoped Variables

- **Lookup precedence:**
  1. Active `{% for %}` loop variables (innermost first)
  2. Template-level `{% set %}` variables
  3. Built-in variables above
  4. Merged `[props]` / `[license.props]` (always reachable unambiguously via `props.<name>`)
- Per-licence `[license.props]` override top-level `[props]`.

### Strict Undefined Behaviour

- Bare interpolation of an undefined variable (`{{ props.missing }}` or a typo) fails with a render error instead of stamping broken text.
- Conditionals (`{% if props.spdx %}`), boolean operators, `??`, and `default(...)` treat undefined variables as absent/falsy.
- Undefined values propagate cleanly through filter chains until caught by `default(...)` or `??` (e.g. `{{ props.team | upper | default("ENGINEERING") }}`).

## 3. Operators

Listed from lowest to highest precedence:

| Precedence | Operators | Notes |
|---|---|---|
| 1 | `??` | Fallback coalescing (evaluates RHS if LHS is undefined, `""`, or `[]`) |
| 2 | `or` | Short-circuit logical OR |
| 3 | `and` | Short-circuit logical AND |
| 4 | `not` | Unary logical NOT |
| 5 | `==`, `!=`, `<`, `<=`, `>`, `>=`, `in`, `not in`, `matches` | `in` tests list membership or substring; `matches` tests an RE2 regex |
| 6 | `\|` | Left-associative pipe filters |
| 7 | `-` | Unary minus for negative integers |
| 8 | Literals, variables, `[...]`, `(...)` | Strings (`'...'`, `"..."`), ints, `true`/`false`, lists |

## 4. Built-in Filters (`camelCase`)

### Fallback, Conversions & Ordering
- `default(fallback)` — returns `fallback` when input is undefined, `""`, or `[]`.
- `toInt` — parses a numeric string into an integer (passes integers through; returns `Undefined` if non-numeric).
- `toString` — converts any defined value to a string.
- `min(other)` — returns the smaller of `input` and `other` (returns `input` if `other` is `Undefined`; propagates `Undefined` if `input` is `Undefined`).
- `max(other)` — returns the larger of `input` and `other` (same `Undefined` rules as `min`).

### String Filters
- `upper` — ASCII uppercase.
- `lower` — ASCII lowercase.
- `trim` — strip leading and trailing whitespace.
- `title` — capitalise the first character of each word.
- `replace(from, to)` — literal substring replacement.
- `prefix(str)` — prepend `str`.
- `suffix(str)` — append `str`.

### List & Length Filters
- `join(sep)` — join list elements with `sep` (defaults to `", "` if omitted).
- `first` — first element of a list (undefined if empty).
- `last` — last element of a list (undefined if empty).
- `length` — element count of a list or byte length of a string.
- `sort` — lexicographically sorted copy of a list.
- `unique` — deduplicated copy of a list preserving first-seen order.

### Regex Filters (RE2)
- `regexReplace(pattern, replacement)` — global RE2 regex replacement (supports `\1`–`\9` capture groups).
- `regexExtract(pattern)` / `regexExtract(pattern, groupIndex)` — extracts full match (group `0`) or the given capture group; returns `Undefined` if there is no match (chains naturally with `| toInt`, `| default(...)`, or `??`).

Example:

```text
Module: {{ filepath | regexExtract('^modules/([^/]+)/', 1) | upper | default('CORE') }}
Authors: {{ authors | unique | join(', ') ?? props.owner }}
```

## 5. Resource Limits

To protect against runaway or malicious templates, the templating engine enforces the following default limits:

| Limit | Default | Description |
|---|---|---|
| Block nesting depth | `64` | Maximum nested `{% if %}` / `{% for %}` blocks (`elif` branches stay at the same depth) |
| Expression depth | `64` | Maximum expression nesting and AST depth (covers `(...)`, `[...]`, `not`, unary `-`, filter arguments, and chained `\|`, `or`, `and`, `??`) |
| Rendered output size | `1 MiB` | Maximum byte length of the rendered output |
| Intermediate value size | `1 MiB` | Maximum byte size of any string or list value produced during evaluation |
| Total `set` variable storage | `4 MiB` | Maximum combined byte size of all `{% set %}` variables in a single render |
| Evaluation steps | `100,000` | Maximum combined AST node, loop iteration, and expression evaluations per render |

Exceeding any limit fails cleanly with a parse or render error. Invalid `regexReplace` replacement strings (for example, referencing a nonexistent capture group such as `\9`) also return a render error.
