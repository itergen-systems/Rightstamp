#!/usr/bin/env python3
"""Validate PR titles and label implications against Rightstamp's commit contract.

See .github/git-commit-instructions.md and .github/pull-request-instructions.md.
"""

from __future__ import annotations

import argparse
import os
import posixpath
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass

COMMIT_TYPES = (
    "build",
    "chore",
    "ci",
    "docs",
    "feat",
    "fix",
    "perf",
    "refactor",
    "revert",
    "style",
    "test",
)

HEADER_MAX_LENGTH = 99  # Strictly under 100 chars (GitHub appends " (#123)" on squash)
HEADER_PATTERN = re.compile(
    r"^(?P<type>[A-Za-z]+)(?:\((?P<scope>[^)]*)\))?(?P<breaking>!)?: (?P<description>.*)$"
)
SCOPE_PATTERN = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")
BREAKING_FOOTER_PATTERN = re.compile(r"^\s*breaking[ -]change\s*:", re.IGNORECASE)
CPP_EXT_PATTERN = re.compile(r"\.(c|cc|cpp|cxx|h|hh|hpp|hxx|ipp|tpp)$")
MAX_LISTED_FILES = 10


@dataclass(frozen=True)
class ParsedHeader:
    type: str
    scope: str | None
    breaking: bool
    description: str


def parse_header(header: str) -> ParsedHeader | None:
    match = HEADER_PATTERN.match(header)
    if not match:
        return None
    return ParsedHeader(
        type=match.group("type"),
        scope=match.group("scope"),
        breaking=match.group("breaking") == "!",
        description=match.group("description"),
    )


def validate_grammar(title: str, body: str = "") -> list[str]:
    violations: list[str] = []

    if not title or not title.strip():
        return ["PR title is empty"]

    normalized = title.replace("\r\n", "\n").rstrip("\n")
    if "\n" in normalized:
        violations.append("PR title must be a single line")
    header = normalized.split("\n", 1)[0]

    parsed = parse_header(header)
    if parsed is None:
        violations.append(
            f"'{header}' does not match '<type>[(scope)][!]: <description>' "
            "(note the mandatory colon and single space)"
        )
        return violations

    lowered_type = parsed.type.lower()
    if parsed.type != lowered_type and lowered_type in COMMIT_TYPES:
        violations.append(f"type '{parsed.type}' must be lowercase: '{lowered_type}'")
    elif parsed.type not in COMMIT_TYPES:
        violations.append(
            f"unknown type '{parsed.type}' - allowed types: {', '.join(COMMIT_TYPES)}"
        )

    if parsed.scope is not None:
        if parsed.scope == "":
            violations.append("scope '()' cannot be empty; omit the parentheses instead")
        elif any(ch.isspace() for ch in parsed.scope):
            violations.append(
                f"scope '({parsed.scope})' must be a single lowercase noun with no whitespace"
            )
        elif parsed.scope != parsed.scope.lower():
            violations.append(
                f"scope '({parsed.scope})' must be lowercase: '({parsed.scope.lower()})'"
            )
        elif not SCOPE_PATTERN.match(parsed.scope):
            violations.append(
                f"scope '({parsed.scope})' must use lowercase letters, digits, and hyphens only"
            )

    if not parsed.description.strip():
        violations.append("description cannot be empty")
    elif parsed.description != parsed.description.lstrip():
        violations.append("description must begin after a single space following ':'")

    if len(header) > HEADER_MAX_LENGTH:
        violations.append(
            f"header is {len(header)} characters - keep it under 100 characters "
            "(GitHub appends ' (#123)' on squash merge)"
        )

    if body:
        in_fence = False
        for line in body.replace("\r\n", "\n").split("\n"):
            stripped = line.lstrip()
            if stripped.startswith("```") or stripped.startswith("~~~"):
                in_fence = not in_fence
                continue
            if not in_fence and BREAKING_FOOTER_PATTERN.match(line):
                violations.append(
                    "do not use a 'BREAKING CHANGE:' footer in the PR description; "
                    "mark breaking changes with '!' in the PR title (e.g. 'feat(cli)!: ...')"
                )
                break

    return violations


def is_shipped_source(path: str) -> bool:
    return (
            path == "action.yml"
            or path.startswith("scripts/")
            or path.startswith("schemas/")
            or (path.startswith("src/") and bool(CPP_EXT_PATTERN.search(path)))
    )


def is_cpp_file(path: str) -> bool:
    return (path.startswith("src/") or path.startswith("tests/")) and bool(
        CPP_EXT_PATTERN.search(path)
    )


def is_allowed_for_type(commit_type: str, path: str) -> bool:
    base = posixpath.basename(path)
    if commit_type == "docs":
        return path.startswith("docs/") or path.endswith(".md")
    if commit_type == "test":
        return path.startswith("tests/")
    if commit_type == "ci":
        return path.startswith(".github/") or path == "action.yml"
    if commit_type == "build":
        return (
            base == "CMakeLists.txt"
            or path in ("CMakePresets.json", "CMakeUserPresets.json", "vcpkg.json", "vcpkg-configuration.json")
            or path.startswith("cmake/")
        )
    return True


def format_file_list(files: list[str]) -> str:
    shown = ", ".join(files[:MAX_LISTED_FILES])
    if len(files) > MAX_LISTED_FILES:
        return f"{shown}, ... ({len(files)} files)"
    return shown


def run_git(args: list[str], *, check: bool = True) -> subprocess.CompletedProcess[bytes]:
    return subprocess.run(
        ["git", *args],
        capture_output=True,
        check=check,
    )


def clang_format_bytes(clang_format: str, content: bytes, assume_filename: str) -> bytes | None:
    proc = subprocess.run(
        [clang_format, "--style=file", f"--assume-filename={assume_filename}"],
        input=content,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        return None
    return proc.stdout


def validate_implications(
    commit_type: str,
    files: list[str],
    *,
    merge_base: str | None = None,
    check_style_with_clang_format: bool = True,
) -> tuple[list[str], list[str]]:
    violations: list[str] = []
    warnings: list[str] = []

    if not files:
        return violations, warnings

    if commit_type in ("docs", "test", "ci", "build"):
        outside = [f for f in files if not is_allowed_for_type(commit_type, f)]
        if outside:
            violations.append(
                f"'{commit_type}' may only touch its own files - outside files: "
                f"{format_file_list(outside)}. Relabel to the stronger type or split the PR"
            )
    elif commit_type == "chore":
        shipped = [f for f in files if is_shipped_source(f)]
        if shipped:
            violations.append(
                f"'chore' must not change shipped source under src/ - found: "
                f"{format_file_list(shipped)}. Relabel (refactor/fix/feat) or split the PR"
            )
    elif commit_type == "style":
        cpp_files = [f for f in files if is_cpp_file(f)]
        if cpp_files and check_style_with_clang_format:
            if not merge_base:
                violations.append("cannot prove 'style' formatting-equivalence without a merge-base")
                return violations, warnings
            clang_format = shutil.which("clang-format")
            if not clang_format:
                violations.append(
                    "'style' requires clang-format to prove formatting-equivalence, "
                    "but clang-format was not found on PATH"
                )
                return violations, warnings
            for path in cpp_files:
                base_blob = run_git(["show", f"{merge_base}:{path}"], check=False)
                if base_blob.returncode != 0:
                    violations.append(f"'{path}' is new in this PR - adding a source file is not 'style'")
                    continue
                head_blob = run_git(["show", f"HEAD:{path}"], check=False)
                if head_blob.returncode != 0:
                    violations.append(f"'{path}' was removed in this PR - removing a source file is not 'style'")
                    continue
                base_formatted = clang_format_bytes(clang_format, base_blob.stdout, path)
                head_formatted = clang_format_bytes(clang_format, head_blob.stdout, path)
                if base_formatted is None or head_formatted is None:
                    violations.append(
                        f"'{path}' could not be formatted for comparison - the 'style' claim is unproven"
                    )
                elif base_formatted != head_formatted:
                    violations.append(
                        f"'{path}' changes more than formatting - clang-format-normalised content "
                        "differs between base and HEAD; relabel (refactor/fix/feat)"
                    )
    elif commit_type in ("feat", "fix", "perf", "refactor"):
        if not any(is_shipped_source(f) for f in files):
            warnings.append(
                f"'{commit_type}' claims a source change but touches no C/C++ files under src/ - "
                "consider chore/docs/test/ci/build if nothing shipped changed"
            )

    return violations, warnings


def cmd_grammar(title: str, body: str) -> int:
    violations = validate_grammar(title, body)
    if violations:
        print("PR title rejected:", file=sys.stderr)
        for violation in violations:
            print(f"- {violation}", file=sys.stderr)
        print(
            "\nSee .github/git-commit-instructions.md and .github/pull-request-instructions.md. "
            "Fix the PR title (squash-merge makes it the commit message on main).",
            file=sys.stderr,
        )
        return 1

    parsed = parse_header(title.replace("\r\n", "\n").split("\n", 1)[0])
    assert parsed is not None
    breaking = ", breaking" if parsed.breaking else ""
    print(f"PR title accepted (type: {parsed.type}{breaking}).")
    return 0


def cmd_implications(title: str, base_ref: str) -> int:
    header = title.replace("\r\n", "\n").split("\n", 1)[0]
    parsed = parse_header(header)
    if parsed is None or parsed.type not in COMMIT_TYPES:
        print(
            "PR title does not parse as a valid Conventional Commit - fix the grammar check first.",
            file=sys.stderr,
        )
        return 1

    merge_base_proc = run_git(["merge-base", base_ref, "HEAD"], check=False)
    merge_base = merge_base_proc.stdout.decode("utf-8", errors="replace").strip()
    if merge_base_proc.returncode != 0 or not merge_base:
        print(
            f"Cannot resolve merge-base of '{base_ref}' and HEAD "
            "(ensure checkout uses fetch-depth: 0 and the base ref is fetched).",
            file=sys.stderr,
        )
        return 1

    diff_proc = run_git(["diff", "--name-only", "--no-renames", "-z", f"{merge_base}..HEAD"], check=True)
    raw_files = diff_proc.stdout.decode("utf-8", errors="surrogateescape")
    files = [f for f in raw_files.split("\0") if f]

    violations, warnings = validate_implications(parsed.type, files, merge_base=merge_base)
    for warning in warnings:
        print(f"WARNING: {warning}")

    if violations:
        print(f"Label '{parsed.type}' is contradicted by the diff:", file=sys.stderr)
        for violation in violations:
            print(f"- {violation}", file=sys.stderr)
        print(
            "\nSee .github/git-commit-instructions.md and .github/pull-request-instructions.md. "
            "Fix the PR title or split the PR.",
            file=sys.stderr,
        )
        return 1

    suffix = ", with warnings" if warnings else ""
    print(f"Label '{parsed.type}' is consistent with the diff ({len(files)} changed file(s){suffix}).")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="mode", required=True)

    grammar_parser = subparsers.add_parser("grammar", help="Validate PR title and description grammar")
    grammar_parser.add_argument("--title", default=os.environ.get("PR_TITLE"))
    grammar_parser.add_argument("--body", default=os.environ.get("PR_BODY", ""))

    imp_parser = subparsers.add_parser("implications", help="Validate commit type against the PR diff")
    imp_parser.add_argument("--title", default=os.environ.get("PR_TITLE"))
    imp_parser.add_argument("--base", default=os.environ.get("BASE_REF", "origin/main"))

    args = parser.parse_args(argv)
    if args.title is None:
        print("Provide the PR title via --title or the PR_TITLE environment variable.", file=sys.stderr)
        return 2

    if args.mode == "grammar":
        return cmd_grammar(args.title, args.body)
    return cmd_implications(args.title, args.base)


if __name__ == "__main__":
    raise SystemExit(main())
