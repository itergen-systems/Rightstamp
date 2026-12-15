# Copilot instructions (Rightstamp)

Auto-discovered and always-on, so this file stays short.

- **Git belongs to the maintainer**: never run mutating git commands and do not offer to.
- Rightstamp is a standalone C++20 binary. Unless asked otherwise, code examples are C++.
- **C++ style and naming**: modified K&R / 1TBS (`.clang-format`, tabs of 4), `camelCase` for functions, variables, C/C++ filenames, and source directories (uppercase acronyms allowed, e.g. `IOports.hpp`), and `PascalCase` for classes, structs, and enums (`.clang-tidy` + `cmake/checkFilenames.cmake`).

## The message contract

The full rules are in [git-commit-instructions.md](git-commit-instructions.md) (commits) and
[pull-request-instructions.md](pull-request-instructions.md) (PR titles and descriptions). Follow them whenever you
draft either. The four most often got wrong:

1. **The type list is closed**: `build` `chore` `ci` `docs` `feat` `fix` `perf` `refactor` `revert` `style` `test`,
   always lowercase. Nothing else.
2. **Breaking changes are `!` in the header, never a `BREAKING CHANGE:` footer.**
3. **One type per PR.** The title has to be true of the whole diff. If the work is both a `fix` and a `feat`, split it.
4. **When two types fit, claim the stronger one.**
