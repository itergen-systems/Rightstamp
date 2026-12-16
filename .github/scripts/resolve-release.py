#!/usr/bin/env python3
"""Resolve the next SemVer release version and generate release notes from Conventional Commits.

Follows the same SemVer regime model as Central-ERP:
- 0.x regime (while major == 0): breaking ('!') -> minor; feat/fix/perf/refactor/revert -> patch
- semver regime (major >= 1):    breaking ('!') -> major; feat -> minor; fix/perf/refactor/revert -> patch
- build, chore, ci, docs, style, test -> none (no release)
"""

from __future__ import annotations

import argparse
import os
import pathlib
import re
import subprocess
import sys
from dataclasses import dataclass

BUMP_ORDER = ("none", "patch", "minor", "major")

REGIME_RULES: dict[str, dict[str, str]] = {
    "0.x": {
        "breaking": "minor",
        "feat": "patch",
        "fix": "patch",
        "perf": "patch",
        "refactor": "patch",
        "revert": "patch",
    },
    "semver": {
        "breaking": "major",
        "feat": "minor",
        "fix": "patch",
        "perf": "patch",
        "refactor": "patch",
        "revert": "patch",
    },
}

VERSION_PATTERN = re.compile(
    r"^(?P<major>0|[1-9]\d*)\.(?P<minor>0|[1-9]\d*)\.(?P<patch>0|[1-9]\d*)(?:-rc\.(?P<rc>[1-9]\d*))?$"
)
CONVENTIONAL_PATTERN = re.compile(
    r"^(?P<type>[a-z]+)(?:\((?P<scope>[^)]*)\))?(?P<breaking>!)?: (?P<description>.+)$"
)
REVERT_SUBJECT_PATTERN = re.compile(r'^Revert "(?P<reverted>.+)"$')
BREAKING_FOOTER_PATTERN = re.compile(r"^\s*breaking[ -]change\s*:", re.IGNORECASE)


@dataclass(frozen=True)
class SemVer:
    major: int
    minor: int
    patch: int
    rc: int | None = None

    @property
    def is_prerelease(self) -> bool:
        return self.rc is not None

    @property
    def sort_key(self) -> tuple[int, int, int, int]:
        # Full release outranks its own release candidates (0.2.0 > 0.2.0-rc.2 > 0.2.0-rc.1)
        return (self.major, self.minor, self.patch, self.rc if self.rc is not None else sys.maxsize)

    def __str__(self) -> str:
        base = f"{self.major}.{self.minor}.{self.patch}"
        return f"{base}-rc.{self.rc}" if self.rc is not None else base


@dataclass(frozen=True)
class ReleaseTag:
    tag: str
    version: SemVer


@dataclass(frozen=True)
class CommitRecord:
    sha: str
    subject: str
    body: str
    type: str | None
    scope: str | None
    breaking: bool
    description: str


@dataclass(frozen=True)
class ReleasePlan:
    should_release: bool
    version: str = ""
    tag: str = ""
    prerelease: bool = False
    previous_tag: str = ""
    regime: str = ""
    bump: str = "none"
    notes: str = ""
    reason: str = ""


def parse_version(raw: str) -> SemVer | None:
    match = VERSION_PATTERN.match(raw)
    if not match:
        return None
    rc_raw = match.group("rc")
    return SemVer(
        major=int(match.group("major")),
        minor=int(match.group("minor")),
        patch=int(match.group("patch")),
        rc=int(rc_raw) if rc_raw is not None else None,
    )


def bump_rank(bump: str) -> int:
    if bump not in BUMP_ORDER:
        raise ValueError(f"Unknown bump '{bump}'")
    return BUMP_ORDER.index(bump)


def max_bump(a: str, b: str) -> str:
    return BUMP_ORDER[max(bump_rank(a), bump_rank(b))]


def regime_for(base: SemVer | None) -> str:
    if base is None or base.major == 0:
        return "0.x"
    return "semver"


def apply_bump(base: SemVer, bump: str) -> SemVer:
    if bump == "major":
        return SemVer(base.major + 1, 0, 0)
    if bump == "minor":
        return SemVer(base.major, base.minor + 1, 0)
    if bump == "patch":
        return SemVer(base.major, base.minor, base.patch + 1)
    raise ValueError(f"Cannot apply bump '{bump}'")


def bump_between(previous: SemVer, target: SemVer) -> str:
    if target.major != previous.major:
        return "major"
    if target.minor != previous.minor:
        return "minor"
    if target.patch != previous.patch:
        return "patch"
    return "none"


def has_breaking_footer(body: str) -> bool:
    if not body:
        return False
    in_fence = False
    for line in body.replace("\r\n", "\n").split("\n"):
        stripped = line.lstrip()
        if stripped.startswith("```") or stripped.startswith("~~~"):
            in_fence = not in_fence
            continue
        if not in_fence and BREAKING_FOOTER_PATTERN.match(line):
            return True
    return False


def parse_commit(sha: str, subject: str, body: str = "") -> CommitRecord:
    clean_subject = subject.strip()
    match = CONVENTIONAL_PATTERN.match(clean_subject)
    if match:
        breaking = (match.group("breaking") == "!") or has_breaking_footer(body)
        return CommitRecord(
            sha=sha,
            subject=clean_subject,
            body=body,
            type=match.group("type"),
            scope=match.group("scope") or None,
            breaking=breaking,
            description=match.group("description").strip(),
        )

    revert_match = REVERT_SUBJECT_PATTERN.match(clean_subject)
    if revert_match:
        return CommitRecord(
            sha=sha,
            subject=clean_subject,
            body=body,
            type="revert",
            scope=None,
            breaking=has_breaking_footer(body),
            description=clean_subject,
        )

    return CommitRecord(
        sha=sha,
        subject=clean_subject,
        body=body,
        type=None,
        scope=None,
        breaking=has_breaking_footer(body),
        description=clean_subject,
    )


def commit_bump_for(commit: CommitRecord, regime: str) -> str:
    rules = REGIME_RULES[regime]
    if commit.breaking:
        return rules["breaking"]
    if commit.type and commit.type in rules:
        return rules[commit.type]
    return "none"


def analyze_commits(commits: list[CommitRecord], regime: str) -> str:
    highest = "none"
    for commit in commits:
        highest = max_bump(highest, commit_bump_for(commit, regime))
    return highest


def validate_manual_version(
    raw_version: str,
    releases: list[ReleaseTag],
) -> tuple[SemVer | None, list[str]]:
    violations: list[str] = []
    if raw_version.startswith("v"):
        violations.append(
            f"omit the leading 'v' in '{raw_version}' - pass strict 'X.Y.Z' or 'X.Y.Z-rc.N' (e.g. '{raw_version[1:]}')"
        )
        return None, violations

    parsed = parse_version(raw_version)
    if parsed is None:
        violations.append(
            f"'{raw_version}' is not a valid strict SemVer - expected 'X.Y.Z' or 'X.Y.Z-rc.N' (N >= 1)"
        )
        return None, violations

    existing_tags = {r.tag for r in releases}
    if f"v{parsed}" in existing_tags:
        violations.append(f"tag 'v{parsed}' already exists")

    latest_full = next((r for r in releases if not r.version.is_prerelease), None)
    if latest_full is not None and parsed.sort_key <= latest_full.version.sort_key:
        violations.append(
            f"version '{parsed}' must be greater than the latest full release '{latest_full.version}'"
        )

    if parsed.is_prerelease:
        same_core_rcs = [
            r
            for r in releases
            if (r.version.major, r.version.minor, r.version.patch)
            == (parsed.major, parsed.minor, parsed.patch)
        ]
        if same_core_rcs and parsed.sort_key <= same_core_rcs[0].version.sort_key:
            violations.append(
                f"pre-release '{parsed}' must advance past existing '{same_core_rcs[0].version}'"
            )

    return (parsed if not violations else None), violations


def select_previous_release(releases: list[ReleaseTag], target: SemVer) -> ReleaseTag | None:
    for rel in releases:
        if rel.version.sort_key < target.sort_key:
            if not target.is_prerelease and rel.version.is_prerelease:
                continue
            return rel
    return None


def render_release_notes(
    *,
    version: SemVer,
    commits: list[CommitRecord],
    previous_tag: str,
    repo: str,
    manual: bool = False,
    underplay_warning: str | None = None,
) -> str:
    breaking: list[CommitRecord] = []
    features: list[CommitRecord] = []
    fixes: list[CommitRecord] = []
    performance: list[CommitRecord] = []
    other: list[CommitRecord] = []

    for commit in commits:
        if commit.breaking:
            breaking.append(commit)
        elif commit.type == "feat":
            features.append(commit)
        elif commit.type == "fix":
            fixes.append(commit)
        elif commit.type == "perf":
            performance.append(commit)
        elif commit.type in ("refactor", "revert"):
            other.append(commit)

    lines: list[str] = []
    if manual:
        lines.extend(["_Manually released via workflow_dispatch._", ""])
    if underplay_warning:
        lines.extend([underplay_warning, ""])

    sections = [
        ("Breaking Changes", breaking),
        ("Features", features),
        ("Bug Fixes", fixes),
        ("Performance", performance),
        ("Other Changes", other),
    ]

    rendered_any = False
    for title, entries in sections:
        if not entries:
            continue
        rendered_any = True
        lines.extend([f"### {title}", ""])
        for entry in entries:
            scope_prefix = f"**{entry.scope}:** " if entry.scope else ""
            short_sha = entry.sha[:10] if entry.sha else ""
            sha_suffix = f" ({short_sha})" if short_sha else ""
            lines.append(f"- {scope_prefix}{entry.description}{sha_suffix}")
        lines.append("")

    if not rendered_any:
        lines.extend(["- No user-facing source changes recorded since the previous release.", ""])

    tag = f"v{version}"
    lines.extend(
        [
            "### Verification",
            "",
            "Verify downloaded archives against `SHA256SUMS`:",
            "",
            "```sh",
            "sha256sum -c SHA256SUMS --ignore-missing",
            "```",
            "",
        ]
    )

    if repo and previous_tag:
        lines.append(f"**Full Changelog**: https://github.com/{repo}/compare/{previous_tag}...{tag}")
        lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def resolve_plan(
    *,
    releases: list[ReleaseTag],
    head_tags: set[str],
    get_commits_since: callable,
    explicit_version: str = "",
    bootstrap_version: str = "0.1.0",
    repo: str = "",
) -> ReleasePlan:
    sorted_releases = sorted(releases, key=lambda r: r.version.sort_key, reverse=True)
    latest_full = next((r for r in sorted_releases if not r.version.is_prerelease), None)

    if explicit_version:
        target, violations = validate_manual_version(explicit_version, sorted_releases)
        if violations or target is None:
            raise ValueError("Manual release version rejected:\n- " + "\n- ".join(violations))

        previous = select_previous_release(sorted_releases, target)
        previous_tag = previous.tag if previous else ""
        commits = get_commits_since(previous_tag)
        regime = regime_for(previous.version if previous else None)
        required_bump = analyze_commits(commits, regime)

        underplay_warning: str | None = None
        if previous is not None:
            actual_bump = bump_between(previous.version, target)
            if any(c.breaking for c in commits) and bump_rank(actual_bump) < bump_rank(required_bump):
                underplay_warning = (
                    f"> [!WARNING]\n"
                    f"> **Breaking changes present:** this manual version is a `{actual_bump}` bump from "
                    f"`{previous.tag}`, while commits since `{previous.tag}` require a `{required_bump}` "
                    f"bump under the `{regime}` regime."
                )

        notes = render_release_notes(
            version=target,
            commits=commits,
            previous_tag=previous_tag,
            repo=repo,
            manual=True,
            underplay_warning=underplay_warning,
        )
        return ReleasePlan(
            should_release=True,
            version=str(target),
            tag=f"v{target}",
            prerelease=target.is_prerelease,
            previous_tag=previous_tag,
            regime=regime,
            bump=required_bump,
            notes=notes,
            reason=f"Manual override release v{target}",
        )

    # Automatic path: skip if HEAD is already tagged with a full release
    for tag_name in sorted(head_tags):
        if tag_name.startswith("v"):
            ver = parse_version(tag_name[1:])
            if ver is not None and not ver.is_prerelease:
                return ReleasePlan(
                    should_release=False,
                    reason=f"HEAD is already tagged with full release '{tag_name}' — skipping.",
                )

    if latest_full is None:
        bootstrap = parse_version(bootstrap_version)
        if bootstrap is None or bootstrap.is_prerelease:
            raise ValueError(f"Invalid bootstrap version '{bootstrap_version}'")

        commits = get_commits_since("")
        regime = "0.x" if bootstrap.major == 0 else "semver"
        bump = analyze_commits(commits, regime)
        if bump == "none":
            return ReleasePlan(
                should_release=False,
                regime=regime,
                bump="none",
                reason="No release-qualifying commits in repository history yet — skipping bootstrap release.",
            )

        existing_tags = {r.tag for r in sorted_releases}
        if f"v{bootstrap}" in existing_tags:
            raise ValueError(f"Bootstrap tag 'v{bootstrap}' already exists")

        notes = render_release_notes(
            version=bootstrap,
            commits=commits,
            previous_tag="",
            repo=repo,
            manual=False,
        )
        return ReleasePlan(
            should_release=True,
            version=str(bootstrap),
            tag=f"v{bootstrap}",
            prerelease=False,
            previous_tag="",
            regime=regime,
            bump=bump,
            notes=notes,
            reason=f"Bootstrapping initial release v{bootstrap} ({len(commits)} commit(s) analyzed)",
        )

    regime = regime_for(latest_full.version)
    commits = get_commits_since(latest_full.tag)
    bump = analyze_commits(commits, regime)
    if bump == "none":
        return ReleasePlan(
            should_release=False,
            previous_tag=latest_full.tag,
            regime=regime,
            bump="none",
            reason=(
                f"No release-qualifying commits since {latest_full.tag} "
                f"({len(commits)} commit(s) inspected) — skipping release."
            ),
        )

    target = apply_bump(latest_full.version, bump)
    existing_tags = {r.tag for r in sorted_releases}
    if f"v{target}" in existing_tags:
        raise ValueError(f"Computed next tag 'v{target}' already exists")

    notes = render_release_notes(
        version=target,
        commits=commits,
        previous_tag=latest_full.tag,
        repo=repo,
        manual=False,
    )
    return ReleasePlan(
        should_release=True,
        version=str(target),
        tag=f"v{target}",
        prerelease=False,
        previous_tag=latest_full.tag,
        regime=regime,
        bump=bump,
        notes=notes,
        reason=(
            f"Resolved {latest_full.tag} -> v{target} "
            f"(bump: {bump}, regime: {regime}, {len(commits)} commit(s) analyzed)"
        ),
    )


def run_git(args: list[str]) -> str:
    proc = subprocess.run(
        ["git", *args],
        capture_output=True,
        check=True,
    )
    return proc.stdout.decode("utf-8", errors="replace")


def git_list_releases() -> list[ReleaseTag]:
    raw = run_git(["tag", "-l", "v*"])
    releases: list[ReleaseTag] = []
    for line in raw.splitlines():
        tag = line.strip()
        if not tag.startswith("v"):
            continue
        ver = parse_version(tag[1:])
        if ver is not None:
            releases.append(ReleaseTag(tag=tag, version=ver))
    return sorted(releases, key=lambda r: r.version.sort_key, reverse=True)


def git_tags_at_head() -> set[str]:
    raw = run_git(["tag", "--points-at", "HEAD"])
    return {line.strip() for line in raw.splitlines() if line.strip()}


def git_commits_since(base_tag: str) -> list[CommitRecord]:
    rev_range = f"{base_tag}..HEAD" if base_tag else "HEAD"
    raw = run_git(["log", rev_range, "--format=%H%x1f%s%x1f%b%x1e"])
    commits: list[CommitRecord] = []
    for record in raw.split("\x1e"):
        record = record.strip()
        if not record:
            continue
        parts = record.split("\x1f")
        sha = parts[0].strip() if len(parts) > 0 else ""
        subject = parts[1].strip() if len(parts) > 1 else ""
        body = parts[2] if len(parts) > 2 else ""
        commits.append(parse_commit(sha, subject, body))
    return commits


def write_github_outputs(output_path: str, plan: ReleasePlan) -> None:
    if not output_path:
        return
    lines = [
        f"should_release={'true' if plan.should_release else 'false'}",
        f"version={plan.version}",
        f"tag={plan.tag}",
        f"prerelease={'true' if plan.prerelease else 'false'}",
        f"previous_tag={plan.previous_tag}",
        f"regime={plan.regime}",
        f"bump={plan.bump}",
    ]
    with open(output_path, "a", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--version",
        default=os.environ.get("INPUT_VERSION", ""),
        help="Explicit SemVer override (X.Y.Z or X.Y.Z-rc.N); empty for automatic Conventional Commits resolution",
    )
    parser.add_argument(
        "--bootstrap-version",
        default="0.1.0",
        help="Initial version minted when no full release tags exist yet (default: 0.1.0)",
    )
    parser.add_argument(
        "--repo",
        default=os.environ.get("GITHUB_REPOSITORY", ""),
        help="GitHub owner/repo slug for changelog comparison links",
    )
    parser.add_argument(
        "--notes-out",
        default="",
        help="Optional path to write generated Markdown release notes",
    )
    parser.add_argument(
        "--github-output",
        default=os.environ.get("GITHUB_OUTPUT", ""),
        help="Path to GITHUB_OUTPUT file",
    )

    args = parser.parse_args(argv)
    explicit = args.version.strip()

    try:
        plan = resolve_plan(
            releases=git_list_releases(),
            head_tags=git_tags_at_head(),
            get_commits_since=git_commits_since,
            explicit_version=explicit,
            bootstrap_version=args.bootstrap_version,
            repo=args.repo.strip(),
        )
    except ValueError as exc:
        print(str(exc), file=sys.stderr)
        return 1

    print(plan.reason)
    if plan.should_release and args.notes_out:
        out_path = pathlib.Path(args.notes_out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(plan.notes, encoding="utf-8", newline="\n")
        print(f"\n----- release notes ({plan.tag}) -----\n{plan.notes}-------------------------------------")

    write_github_outputs(args.github_output, plan)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
