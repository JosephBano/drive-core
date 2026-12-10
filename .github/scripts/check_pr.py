#!/usr/bin/env python3
"""Valida las reglas de contribución (ramas, commits, issues, milestone, labels y changelog) en PRs."""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from changelog_release import (  # noqa: E402
    list_git_tags,
    parse_latest_release,
    validate_release_version,
)

WORK_BRANCH_RE = re.compile(
    r"^(feature|bugfix|hotfix|chore)/([0-9]+)-[a-z0-9]([a-z0-9._-]*[a-z0-9])?$"
)
RELEASE_BRANCH_RE = re.compile(r"^release/([0-9]+)\.([0-9]+)$")

CLOSES_RE = re.compile(
    r"\b(?:closes?|closed|fix(?:es|ed)?|resolves?|resolved)\s+(#\d+(?:\s*[, ]\s*#\d+)*)",
    re.IGNORECASE,
)

CONVENTIONAL_COMMIT_RE = re.compile(
    r"^(feat|fix|refactor|docs|test|chore|ci|build|perf|style|revert)"
    r"(?:\([a-z0-9._/-]+\))?!?:\s+(.+)$"
)
EMPTY_DESC_RE = re.compile(
    r"^(wip|todo|test|pruebas?|cambios|arreglos|update|fix(es)?|minor|varios|bug|\.+)\.?$",
    re.IGNORECASE,
)

REGRESSION_LINE_RE = re.compile(
    r"^Prueba de regresión:[ \t]*(.*)$", re.MULTILINE | re.IGNORECASE
)
TEST_FILE_PATTERNS = (
    re.compile(r"^tests/[A-Za-z0-9_.-]+_test\.c$"),
    re.compile(r"^tests/test_[A-Za-z0-9_.-]+\.py$"),
    re.compile(r"^tests/check_[A-Za-z0-9_.-]+\.py$"),
    re.compile(r"^mobile/tests/[A-Za-z0-9_.-]+\.(?:test|spec)\.(?:m?js|ts)$"),
)

BOT_AUTHORS = {"dependabot[bot]", "renovate[bot]", "app/dependabot", "app/renovate"}

BRANCH_REQUIRED_LABELS: dict[str, set[str]] = {
    "feature": {"enhancement"},
    "bugfix": {"bug"},
    "hotfix": {"bug"},
    "chore": {"tech-debt", "documentation"},
}


def classify_branch(branch: str) -> tuple[str | None, int | None]:
    """Devuelve (tipo, issue_id) o (None, None) si no cumple la convención."""
    work_match = WORK_BRANCH_RE.match(branch)
    if work_match:
        return work_match.group(1), int(work_match.group(2))
    if RELEASE_BRANCH_RE.match(branch):
        return "release", None
    return None, None


def extract_closed_issues(body: str) -> set[int]:
    issues: set[int] = set()
    for match in CLOSES_RE.findall(body or ""):
        for num in re.findall(r"#(\d+)", match):
            issues.add(int(num))
    return issues


def validate_commit_subject(subject: str) -> str | None:
    """Devuelve mensaje de error si el asunto no cumple Conventional Commits, o None si es válido."""
    if len(subject) > 72:
        return f"Commit supera 72 caracteres ({len(subject)}): {subject}"
    match = CONVENTIONAL_COMMIT_RE.match(subject)
    if not match:
        return (
            "Commit no sigue Conventional Commits "
            f"('<tipo>(<alcance>): <descripción>'): {subject}"
        )
    desc = match.group(2).strip()
    if len(desc) < 10:
        return f"Descripción demasiado corta ({len(desc)} caracteres, mínimo 10): {subject}"
    if EMPTY_DESC_RE.match(desc):
        return f"Descripción poco descriptiva: {subject}"
    return None


def validate_labels(branch_kind: str, labels: set[str]) -> str | None:
    expected = BRANCH_REQUIRED_LABELS.get(branch_kind)
    if not expected:
        return None
    if labels.intersection(expected):
        return None
    expected_str = " o ".join(sorted(expected))
    return (
        f"Una rama '{branch_kind}/*' requiere el label {expected_str} en el PR "
        f"(labels actuales: {sorted(labels) or 'ninguno'})."
    )


def validate_regression_test(body: str, repo_root: Path) -> str | None:
    matches = REGRESSION_LINE_RE.findall(body or "")
    if not matches:
        return "Completa la línea 'Prueba de regresión: <ruta/al/test>' en la descripción del PR."
    rel_path = matches[0].strip().strip("`")
    if not rel_path:
        return "Indica la ruta relativa del archivo de prueba tras 'Prueba de regresión:'."
    if rel_path.startswith("/") or ".." in Path(rel_path).parts:
        return f"Ruta de prueba de regresión inválida: '{rel_path}'."
    if not any(pattern.match(rel_path) for pattern in TEST_FILE_PATTERNS):
        return (
            f"La prueba de regresión '{rel_path}' debe apuntar a un archivo de pruebas "
            "(tests/*_test.c, tests/test_*.py, tests/check_*.py o mobile/tests/*.test.mjs)."
        )
    if not (repo_root / rel_path).is_file():
        return f"El archivo de prueba de regresión '{rel_path}' no existe en el repositorio."
    return None


def github_get_json(api_url: str, path: str, token: str) -> dict:
    request = Request(
        f"{api_url.rstrip('/')}{path}",
        headers={
            "Accept": "application/vnd.github+json",
            "Authorization": f"Bearer {token}",
            "X-GitHub-Api-Version": "2022-11-28",
        },
    )
    try:
        with urlopen(request, timeout=20) as response:
            return json.load(response)
    except HTTPError as exc:
        raise RuntimeError(
            f"GitHub API respondió HTTP {exc.code} en {path}."
        ) from exc
    except (URLError, TimeoutError, ValueError) as exc:
        raise RuntimeError(f"Error consultando GitHub API en {path}: {exc}") from exc


def list_pr_commits(base_sha: str, head_sha: str, repo_root: Path) -> list[str]:
    result = subprocess.run(
        ["git", "log", "--no-merges", "--format=%s", f"{base_sha}..{head_sha}"],
        cwd=repo_root,
        check=True,
        capture_output=True,
        text=True,
    )
    return [line.strip() for line in result.stdout.splitlines() if line.strip()]


def main() -> int:
    event_path = os.environ.get("GITHUB_EVENT_PATH")
    if not event_path or not Path(event_path).is_file():
        print("ERROR: GITHUB_EVENT_PATH no está definido.", file=sys.stderr)
        return 1

    event = json.loads(Path(event_path).read_text(encoding="utf-8"))
    pr = event.get("pull_request")
    if not pr:
        print("ERROR: este script solo se ejecuta en eventos pull_request.", file=sys.stderr)
        return 1

    author = (pr.get("user") or {}).get("login", "")
    if author in BOT_AUTHORS:
        print(f"OK: PR automático de '{author}'; validaciones de flujo omitidas.")
        return 0

    repo_root = Path.cwd()
    head_branch = pr["head"]["ref"]
    base_branch = pr["base"]["ref"]
    body = pr.get("body") or ""
    labels = {label["name"] for label in pr.get("labels", [])}
    pr_milestone = pr.get("milestone")
    errors: list[str] = []

    print(f"PR #{pr['number']}: {head_branch} -> {base_branch}")

    if base_branch != "main":
        errors.append(
            f"El PR debe apuntar a 'main' (destino actual: '{base_branch}')."
        )

    branch_kind, branch_issue = classify_branch(head_branch)
    if branch_kind is None:
        errors.append(
            f"La rama '{head_branch}' no sigue la convención de DriveCore:\n"
            "  feature/<id>-slug | bugfix/<id>-slug | hotfix/<id>-slug | "
            "chore/<id>-slug | release/<mayor>.<menor>"
        )

    if not pr_milestone:
        errors.append("Asigna un milestone al PR (es obligatorio).")

    closed_issues = extract_closed_issues(body)
    if branch_kind and branch_kind != "release":
        if not closed_issues:
            errors.append("Vincula el issue correspondiente con 'Closes #<id>' en el PR.")
        elif branch_issue is not None and branch_issue not in closed_issues:
            errors.append(
                f"El PR debe cerrar el issue #{branch_issue} indicado en la rama '{head_branch}' "
                "(agrega 'Closes #" + str(branch_issue) + "')."
            )

    if branch_kind:
        label_error = validate_labels(branch_kind, labels)
        if label_error:
            errors.append(label_error)

    if branch_kind in {"bugfix", "hotfix"}:
        regression_error = validate_regression_test(body, repo_root)
        if regression_error:
            errors.append(regression_error)

    token = os.environ.get("GITHUB_TOKEN", "")
    repo_full = os.environ.get("GITHUB_REPOSITORY", "")
    api_url = os.environ.get("GITHUB_API_URL", "https://api.github.com")
    if token and repo_full and closed_issues:
        for issue_num in sorted(closed_issues):
            try:
                issue = github_get_json(
                    api_url, f"/repos/{repo_full}/issues/{issue_num}", token
                )
            except RuntimeError as exc:
                errors.append(str(exc))
                continue
            issue_milestone = issue.get("milestone")
            if pr_milestone and issue_milestone:
                if issue_milestone["number"] != pr_milestone["number"]:
                    errors.append(
                        f"El milestone del PR ('{pr_milestone['title']}') no coincide con "
                        f"el del issue #{issue_num} ('{issue_milestone['title']}')."
                    )
            elif pr_milestone and not issue_milestone:
                errors.append(
                    f"El issue #{issue_num} no tiene milestone; asigna '{pr_milestone['title']}'."
                )

    base_sha = pr["base"]["sha"]
    head_sha = pr["head"]["sha"]
    commits = list_pr_commits(base_sha, head_sha, repo_root)
    if not commits:
        errors.append("El PR no aporta commits.")
    else:
        for subject in commits:
            commit_error = validate_commit_subject(subject)
            if commit_error:
                errors.append(commit_error)

    if branch_kind in {"release", "hotfix"}:
        changelog_path = repo_root / "CHANGELOG.md"
        if not changelog_path.is_file():
            errors.append("Falta CHANGELOG.md para cortar una versión o hotfix.")
        else:
            try:
                version, _, _ = parse_latest_release(
                    changelog_path.read_text(encoding="utf-8")
                )
            except ValueError as exc:
                errors.append(str(exc))
            else:
                tags = list_git_tags(repo_root)
                errors.extend(validate_release_version(version, head_branch, tags))

    if errors:
        print("\nValidación de PR fallida:", file=sys.stderr)
        for err in errors:
            print(f"- {err}", file=sys.stderr)
        return 1

    print("OK: rama, issues, milestone, labels, commits y reglas de versión verificados.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
