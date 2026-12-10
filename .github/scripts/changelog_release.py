#!/usr/bin/env python3
"""Utilidades para leer y validar versiones SemVer desde CHANGELOG.md."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

SEMVER_RE = re.compile(r"^(\d+)\.(\d+)\.(\d+)$")
HEADING_RE = re.compile(
    r"^## \[(\d+\.\d+\.\d+)\]\s*-\s*(\d{4}-\d{2}-\d{2})\s*$"
)
ANY_SECTION_RE = re.compile(r"^## \[")


def parse_semver(version: str) -> tuple[int, int, int]:
    match = SEMVER_RE.match(version.strip())
    if not match:
        raise ValueError(f"Versión SemVer inválida: {version!r}")
    return (int(match.group(1)), int(match.group(2)), int(match.group(3)))


def parse_latest_release(changelog_text: str) -> tuple[str, str, str]:
    """Devuelve (version, fecha, notas) de la primera entrada numérica en CHANGELOG.md."""
    lines = changelog_text.splitlines()
    start_idx = None
    version = ""
    release_date = ""

    for idx, line in enumerate(lines):
        match = HEADING_RE.match(line.strip())
        if match:
            start_idx = idx + 1
            version = match.group(1)
            release_date = match.group(2)
            break

    if start_idx is None:
        raise ValueError(
            "CHANGELOG.md no tiene una entrada con formato '## [X.Y.Z] - AAAA-MM-DD'."
        )

    notes_lines: list[str] = []
    for line in lines[start_idx:]:
        if ANY_SECTION_RE.match(line.strip()):
            break
        notes_lines.append(line)

    notes = "\n".join(notes_lines).strip()
    if not notes:
        raise ValueError(
            f"La entrada '## [{version}] - {release_date}' en CHANGELOG.md está vacía."
        )
    return version, release_date, notes


def highest_semver_tag(tags: list[str]) -> str | None:
    """Devuelve la mayor versión X.Y.Z entre tags con formato vX.Y.Z."""
    versions: list[tuple[tuple[int, int, int], str]] = []
    for tag in tags:
        clean = tag.strip()
        if clean.startswith("v"):
            candidate = clean[1:]
            if SEMVER_RE.match(candidate):
                versions.append((parse_semver(candidate), candidate))
    if not versions:
        return None
    versions.sort(key=lambda item: item[0])
    return versions[-1][1]


def validate_release_version(
    version: str, branch_name: str, existing_tags: list[str]
) -> list[str]:
    """Valida coherencia de versión con la rama (release/X.Y o hotfix/*) y tags existentes."""
    errors: list[str] = []
    try:
        parsed = parse_semver(version)
    except ValueError as exc:
        return [str(exc)]

    if branch_name.startswith("release/"):
        expected_prefix = branch_name.removeprefix("release/")
        if not version.startswith(f"{expected_prefix}."):
            errors.append(
                f"La rama '{branch_name}' requiere una versión '{expected_prefix}.Z' en "
                f"CHANGELOG.md, pero la primera entrada es '{version}'."
            )

    highest = highest_semver_tag(existing_tags)
    if highest is not None and parsed <= parse_semver(highest):
        errors.append(
            f"La versión '{version}' en CHANGELOG.md debe ser mayor que el último "
            f"tag publicado ('v{highest}')."
        )
    return errors


def list_git_tags(repo_root: Path) -> list[str]:
    result = subprocess.run(
        ["git", "tag", "--list", "v*"],
        cwd=repo_root,
        check=True,
        capture_output=True,
        text=True,
    )
    return [line.strip() for line in result.stdout.splitlines() if line.strip()]


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Valida CHANGELOG.md y extrae metadatos de release."
    )
    parser.add_argument(
        "--changelog", type=Path, default=Path("CHANGELOG.md")
    )
    parser.add_argument("--branch", required=True)
    parser.add_argument("--notes-out", type=Path)
    parser.add_argument("--allow-existing-tag", action="store_true")
    args = parser.parse_args()

    if not args.changelog.is_file():
        print(f"ERROR: no existe {args.changelog}.", file=sys.stderr)
        return 1

    try:
        version, release_date, notes = parse_latest_release(
            args.changelog.read_text(encoding="utf-8")
        )
    except ValueError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    tag = f"v{version}"
    existing_tags = list_git_tags(args.changelog.resolve().parent)
    already_exists = tag in existing_tags

    if already_exists and args.allow_existing_tag:
        print(f"El tag {tag} ya existe; no se crea otro.")
    else:
        errors = validate_release_version(version, args.branch, existing_tags)
        if errors:
            for err in errors:
                print(f"ERROR: {err}", file=sys.stderr)
            return 1

    if args.notes_out is not None:
        args.notes_out.parent.mkdir(parents=True, exist_ok=True)
        args.notes_out.write_text(notes + "\n", encoding="utf-8")

    github_output = os.environ.get("GITHUB_OUTPUT")
    if github_output:
        with Path(github_output).open("a", encoding="utf-8") as fh:
            fh.write(f"version={version}\n")
            fh.write(f"tag={tag}\n")
            fh.write(f"date={release_date}\n")
            fh.write(f"already_exists={'true' if already_exists else 'false'}\n")

    print(f"OK: versión {tag} ({release_date}) validada para rama '{args.branch}'.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
