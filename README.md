# Rightstamp

Rightstamp is a lightweight, IDE-agnostic CLI tool for managing copyright headers in git repositories. It replaces editor-specific copyright plugins with a single repository-level setup that works consistently across any editor, language, and operating system.

## Overview

- **Single self-contained binary:** No runtime dependencies (no JVM, Python, Node, or Docker). Built to run on Linux, macOS, and Windows (including Git for Windows `sh`).
- **One config per repository:** Define licence text, file scopes, and comment styles in a single repository config, including multiple licence scopes side by side (for example, proprietary code alongside a bundled open-source module).
- **Rich variables and templating:** Populate headers dynamically with a wide range of built-in and custom variables, conditionals, filters, fallbacks, and regex matching.
- **Smart header detection:** Recognises and replaces existing or legacy headers (including JetBrains-generated notices in any comment style) without creating duplicates, and updates existing notices in place.
- **Language and preamble aware:** Places headers cleanly after shebangs, `<?php` tags, XML declarations, doctypes, and similar preambles, with sensible default comment styles that can be customised per file type.
- **Plain git hooks and CI:** Works directly with standard git hooks (no hook framework required) and supports both in-place updates on staged files and read-only verification in CI, with idempotent output and script-friendly exit codes.

## Variables and Templating

Licence headers are rendered through a templating engine with a rich set of built-in variables (such as owner, project name, licence ID, authors, filename, and git-backed year values) as well as custom properties, conditionals, filters, fallbacks, and regex transformations.

Variables are declared using `{{<variable>}}`, for example:

```text
Copyright (c) {{years}} {{owner}}. All rights reserved.
```

To include a literal `{{` or `}}` in the rendered header, escape the braces with backslashes (`\{\{` and `\}\}`).

## Status

Rightstamp is currently in early development. Installation instructions, configuration reference, CLI usage, and hook examples will be added as the implementation takes shape.

## Copyright

Copyright (c) 2026 Itergen Systems Ltd.
