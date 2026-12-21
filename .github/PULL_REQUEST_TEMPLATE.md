## Summary

<!-- Lead with what changes for a user of Rightstamp. Link any related issue (e.g. Closes #123). -->

## Breaking / Interface Changes

<!-- Call out any changed/removed CLI flags, exit codes, config options, template syntax, or output changes.
Remember: breaking changes MUST be marked with `!` in the PR title (e.g. `feat(cli)!: ...`), never with a `BREAKING CHANGE:` footer. -->

None.

## Checklist

- [ ] Contributor is an Itergen Systems employee or has explicit maintainer approval on a linked issue
- [ ] PR title follows [`.github/git-commit-instructions.md`](.github/git-commit-instructions.md) (closed lowercase type, one type for the whole diff, under 100 characters)
- [ ] Built and tested locally (`cmake --preset debug && cmake --build --preset debug && ctest --preset debug --output-on-failure`)
- [ ] Formatting, naming, and static analysis checks satisfied (`.clang-format`, `.clang-tidy`, `cmake/checkFilenames.cmake`)
- [ ] Copyright headers pass (`rightstamp check`)
- [ ] Docs and [`schemas/rightstamp.schema.json`](schemas/rightstamp.schema.json) updated if configuration or CLI behaviour changed
- [ ] Commits are GPG-signed
