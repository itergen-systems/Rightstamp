# Security Policy

## Supported Versions

Only the latest `0.x` release receives security fixes.

| Version | Supported |
| ------- | --------- |
| Latest `0.x` release | Yes |
| Earlier versions | No |

## Reporting a Vulnerability

Please do **not** report security vulnerabilities through public GitHub issues or pull requests.

Report vulnerabilities privately using [GitHub Private Vulnerability Reporting](https://github.com/itergen-systems/Rightstamp/security/advisories/new).

When reporting an issue, please include:

- The affected Rightstamp version (`rightstamp --version`).
- Your operating system and CPU architecture.
- A minimal reproduction (sample `rightstamp.toml`, input files, and command invocation).
- A brief description of the security impact.

We aim to acknowledge reports promptly, investigate the issue, and coordinate disclosure before publishing details.

## Security Scope

Areas of particular interest for Rightstamp include:

- **Header and comment-delimiter injection:** Rendering untrusted metadata (such as git author names or template input) in a way that breaks out of comment delimiters or corrupts source files.
- **Path and symlink handling:** Escaping the repository root, unsafe handling of symlinks, or unsafe atomic file replacement.
- **External process invocation:** Command injection or unsafe executable resolution when invoking `git`.
- **Distribution integrity:** Bugs in release installers (`install.sh`, `install.ps1`), `rightstamp-hook.sh`, or the composite GitHub Action (`action.yml`) that weaken checksum verification or release validation.
