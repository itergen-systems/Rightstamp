# Commit message instructions (Rightstamp)

[copilot-instructions.md](copilot-instructions.md) points here. VS Code does not find this file on its own: it applies
there only when `.vscode/settings.json` sets `github.copilot.chat.commitMessageGeneration.instructions` to it, and this
repository has no such settings file.

Messages follow [Conventional Commits](https://www.conventionalcommits.org/) with the narrower rules below. Pull request
titles and diff implications against `main` are validated by [lint-commits.yml](workflows/lint-commits.yml).

## Format

```
<type>[(scope)][!]: <description>
```

- The colon and the single space after it are mandatory.
- `scope` is optional: one lowercase noun, no whitespace, in parentheses, e.g. `fix(template):`, `feat(config):`.
- Keep the header **under 100 characters**. GitHub appends ` (#123)` to a squashed subject.
- A body is optional and MUST begin one blank line after the description. Prefer omitting it.

## The type list is CLOSED

`build` `chore` `ci` `docs` `feat` `fix` `perf` `refactor` `revert` `style` `test`

Nothing else, and always lowercase: `Fix:` and `feats:` are both wrong.

| Type       | Use for                                                                           |
|------------|-----------------------------------------------------------------------------------|
| `feat`     | New behaviour, CLI option, or config feature                                      |
| `fix`      | A bug fix                                                                         |
| `perf`     | A performance improvement with no change in behaviour                             |
| `refactor` | Restructured source with no change in behaviour                                   |
| `revert`   | Reverting an earlier commit                                                       |
| `style`    | Formatting only. If in doubt, use `refactor`                                      |
| `test`     | Tests only                                                                        |
| `docs`     | Documentation only                                                                |
| `ci`       | `.github/` only                                                                   |
| `build`    | `CMakeLists.txt`, presets, manifests, lockfiles, and other build/dependency files |
| `chore`    | Anything else that does not change the project's source                           |

## Breaking changes: `!` only, NEVER a footer

Write `feat(cli)!: ...`. **Never emit a `BREAKING CHANGE:` footer.** The header is the one line that every log view,
pull request list and squash merge keeps, so a breaking change marked anywhere else can be missed.

## One type per change

- When a diff fits two types, claim the stronger one. Strength order, weakest first:
  `chore`/`docs`/`test`/`ci`/`build`/`style` -> `refactor` -> `fix`/`perf` -> `feat` -> `!`
- A pull request carries one type. If the work is genuinely both a `fix` and a `feat`, split it.

## Examples

```
feat(template): support fallback values in variable expressions
fix(template): preserve escaped braces inside licence text
refactor(scanner): split preamble detection out of the header writer
perf(git): cache commit year lookups per repository tree
feat(cli)!: change the check mode exit code for outdated headers
test(template): cover nested conditionals and escaped braces
docs: document built-in template variables
ci: add the cross-platform build workflow
build: update CMake configuration and dependencies
```

Rejected, and why:

```
update stuff                           - no type; does not parse
feats(template): ...                   - 'feats' is not in the closed list
Fix(template): ...                     - types are lowercase
fix (template): ...                    - space before the parenthesis
fix(header writer): ...                - scope contains whitespace
docs: fix the year range bug           - 'docs' may not change source
feat: rename config key

BREAKING CHANGE: renamed owner option  - a footer, not the header; use 'feat!:'
```
