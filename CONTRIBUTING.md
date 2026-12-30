# Contributing to Rightstamp

Thank you for your interest in Rightstamp.

## Contribution Policy

Rightstamp is open source under the [Apache License, Version 2.0](LICENSE), and everyone is welcome to report bugs or request features via GitHub Issues.

However, **code contributions (pull requests) are restricted to Itergen Systems employees and explicitly approved contributors.** Outside contributors must open an issue first and receive explicit approval from a maintainer before starting work or requesting collaborator access to open a pull request. Pull request creation on this repository is restricted to collaborators only.

## Ways to Contribute

- **Bug reports and feature requests:** Open an issue with a clear description, your Rightstamp version and OS, and minimal reproduction steps where applicable.
- **Security vulnerabilities:** Do **not** open a public issue. Follow [SECURITY.md](SECURITY.md) instead.
- **Pull requests (employees & approved contributors only):** Create a branch for a single focused change and open a pull request against `main` once approved (or as an Itergen Systems team member).

## Development Setup

### Prerequisites

- CMake 3.25+
- Ninja
- A C++20 compiler (MSVC 2022+, GCC 12+, or Clang 15+)
- [vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT` set
- `clang-format` (and `clang-tidy` if running static analysis locally)

### Opt In to Shared Git Configuration

This repository ships a shared [`.gitconfig`](.gitconfig) that configures `.github/hooks` and GPG commit signing. Opt in once per clone:

```sh
git config --local include.path ../.gitconfig
git config --local user.signingkey <your-key-id>
```

All commits on this repository are signed. Ensure your GPG signing key is configured locally before committing.

### Build and Test

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

To build with the CI preset (warnings as errors):

```sh
cmake --preset ci
cmake --build --preset ci
ctest --preset ci --output-on-failure
```

## Code Style & Quality Checks

- **Formatting:** C/C++ code follows [`.clang-format`](.clang-format) (modified K&R / 1TBS, tabs of 4). The pre-commit hook and CI reject unformatted files under `src/` and `tests/`.
- **Naming:** Enforced by [`.clang-tidy`](.clang-tidy) and [`cmake/checkFilenames.cmake`](cmake/checkFilenames.cmake):
  - `camelCase` for functions, variables, C/C++ filenames, and source directories (leading uppercase acronyms are allowed, e.g. `IOports.hpp`).
  - `PascalCase` for classes, structs, and enums.
- **Static analysis:** The shared `pre-push` hook runs `clang-tidy` in parallel on changed `src/` files (and includers of changed headers) before pushing, using a configured build directory with `compile_commands.json` (such as `build/debug` or `build/ci`, or `RIGHTSTAMP_CLANG_TIDY_BUILD_DIR`). CI runs `clang-tidy` with warnings treated as errors on all `src/**/*.cpp`.
- **Copyright headers:** Source files carry Apache-2.0 headers enforced by [`rightstamp.toml`](rightstamp.toml). Run `rightstamp check` to verify or `rightstamp fix` to update headers.

## Commit Messages & Pull Requests

Follow [`.github/git-commit-instructions.md`](.github/git-commit-instructions.md) and [`.github/pull-request-instructions.md`](.github/pull-request-instructions.md). CI validates pull request titles and diff implications automatically.

Summary of the key rules:

- Format: `<type>[(scope)][!]: <description>` (header under 100 characters).
- The type list is closed and always lowercase: `build`, `chore`, `ci`, `docs`, `feat`, `fix`, `perf`, `refactor`, `revert`, `style`, `test`.
- Mark breaking changes with `!` in the header (e.g. `feat(cli)!: ...`) — **never** with a `BREAKING CHANGE:` footer.
- Use **one type per pull request** that accurately describes the entire diff. Split unrelated changes (e.g. a `fix` and a `feat`) into separate pull requests.

## License

By submitting a contribution, you agree that your contribution will be licensed under the [Apache License, Version 2.0](LICENSE).
