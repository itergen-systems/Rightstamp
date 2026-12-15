# Pull request instructions (Rightstamp)

VS Code applies this file only when `.vscode/settings.json` sets
`github.copilot.chat.pullRequestDescriptionGeneration.instructions` to it, and this repository has no such settings
file.

## The title

Every rule in [git-commit-instructions.md](git-commit-instructions.md) applies to the title: closed type list,
lowercase type, `!` for breaking changes and never a footer. A squash merge makes the title the commit message on
`main`.

- **One type for the whole PR.** The title has to be true of the entire diff, not the last commit. If the branch
  contains both a `fix` and a `feat`, the PR is mis-scoped; split it rather than picking one.
- **Under 100 characters.** GitHub appends ` (#123)` to a squashed title.

Derive the title from the **whole diff against the base branch**, not from the branch's commit messages. If the branch's
commits disagree about type, take the strongest one and say so in the description.

## The description

Write it for the reviewer, and for anyone upgrading Rightstamp in their repositories:

- Lead with what changes for a user of Rightstamp, not a file-by-file walk of the diff.
- Call out any user-facing interface change: a renamed or removed CLI flag, a changed exit code or config option,
  altered template syntax, or different output for the same input. If it breaks existing workflows or configs, the
  title needs `!`.
- **Never write `BREAKING CHANGE:` in the description.** A breaking change is `!` in the title.
- Link the issue if there is one. Keep it short: a paragraph and a few bullets beats a wall.
