import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / ".github" / "scripts"))

import changelog_release  # noqa: E402
import check_pr  # noqa: E402


class TestPRChecks(unittest.TestCase):
    def test_branch_classification(self):
        self.assertEqual(check_pr.classify_branch("feature/16-serializador-v3"), ("feature", 16))
        self.assertEqual(check_pr.classify_branch("bugfix/42-fix-timeout"), ("bugfix", 42))
        self.assertEqual(check_pr.classify_branch("hotfix/99-ecu-crash"), ("hotfix", 99))
        self.assertEqual(check_pr.classify_branch("chore/50-ci-sonarqube"), ("chore", 50))
        self.assertEqual(check_pr.classify_branch("release/0.1"), ("release", None))

        for bad in ("main", "develop", "feature/no-id", "fix/12-mal-prefijo", "release/1.2.3"):
            self.assertEqual(check_pr.classify_branch(bad), (None, None), bad)

    def test_closed_issues_extraction(self):
        body = "Resumen\nCloses #16\nAlso fixes #17, #18\n"
        self.assertEqual(check_pr.extract_closed_issues(body), {16, 17, 18})
        self.assertEqual(check_pr.extract_closed_issues("Sin referencia"), set())

    def test_conventional_commits(self):
        valid = [
            "feat(firmware): serialize telemetry-v3 records from catalog",
            "fix(vehicle-db): reject formulas with undefined variables",
            "chore(ci): add gitleaks and sonarqube cloud checks",
            "refactor!: decouple device cycle from elm327 adapter",
        ]
        for msg in valid:
            self.assertIsNone(check_pr.validate_commit_subject(msg), msg)

        invalid = [
            "wip",
            "fix: bug",
            "feat: cambios",
            "Validar sin prefijo conventional commits",
            "feat(firmware): " + "a" * 60,
            "unknown(scope): valid length description here",
        ]
        for msg in invalid:
            self.assertIsNotNone(check_pr.validate_commit_subject(msg), msg)

    def test_labels_mapping(self):
        self.assertIsNone(check_pr.validate_labels("feature", {"enhancement", "firmware"}))
        self.assertIsNotNone(check_pr.validate_labels("feature", {"bug"}))
        self.assertIsNone(check_pr.validate_labels("bugfix", {"bug"}))
        self.assertIsNone(check_pr.validate_labels("hotfix", {"bug", "safety"}))
        self.assertIsNone(check_pr.validate_labels("chore", {"tech-debt"}))
        self.assertIsNone(check_pr.validate_labels("chore", {"documentation"}))
        self.assertIsNotNone(check_pr.validate_labels("chore", {"firmware"}))
        self.assertIsNone(check_pr.validate_labels("release", set()))

    def test_regression_test_validation(self):
        body_ok = "Prueba de regresión: tests/obd_policy_test.c\n"
        self.assertIsNone(check_pr.validate_regression_test(body_ok, ROOT))

        body_mobile = "Prueba de regresión: `mobile/tests/syncClient.test.mjs`\n"
        self.assertIsNone(check_pr.validate_regression_test(body_mobile, ROOT))

        for bad_body in (
            "Sin linea de regresion",
            "Prueba de regresión:\n",
            "Prueba de regresión: ../README.md\n",
            "Prueba de regresión: README.md\n",
            "Prueba de regresión: tests/no_existe_test.c\n",
        ):
            self.assertIsNotNone(check_pr.validate_regression_test(bad_body, ROOT), bad_body)


class TestChangelogRelease(unittest.TestCase):
    def test_parse_latest_release(self):
        sample = (
            "# Changelog\n\n"
            "## [Unreleased]\n\n"
            "- Borrador\n\n"
            "## [0.2.0] - 2026-12-15\n\n"
            "### Añadido\n"
            "- Serializador v3.\n\n"
            "## [0.1.0] - 2026-12-10\n\n"
            "### Añadido\n"
            "- Versión inicial.\n"
        )
        version, date, notes = changelog_release.parse_latest_release(sample)
        self.assertEqual(version, "0.2.0")
        self.assertEqual(date, "2026-12-15")
        self.assertIn("Serializador v3.", notes)
        self.assertNotIn("Versión inicial.", notes)

    def test_validate_release_version(self):
        self.assertEqual(
            changelog_release.validate_release_version("0.1.0", "release/0.1", []),
            [],
        )
        self.assertEqual(
            changelog_release.validate_release_version("0.1.1", "hotfix/5-crash", ["v0.1.0"]),
            [],
        )
        self.assertTrue(
            changelog_release.validate_release_version("0.2.0", "release/0.1", ["v0.1.0"])
        )
        self.assertTrue(
            changelog_release.validate_release_version("0.1.0", "release/0.1", ["v0.1.0"])
        )
        self.assertTrue(
            changelog_release.validate_release_version("0.1.9", "hotfix/5-x", ["v0.1.10"])
        )

    def test_empty_entry_fails(self):
        with self.assertRaises(ValueError):
            changelog_release.parse_latest_release("## [0.1.0] - 2026-12-10\n\n## [0.0.1] - 2026-12-01\n- x\n")

    def test_notes_out_tempfile(self):
        with tempfile.TemporaryDirectory() as tmp:
            changelog = Path(tmp) / "CHANGELOG.md"
            changelog.write_text("## [0.1.0] - 2026-12-10\n\n- Primer corte.\n", encoding="utf-8")
            version, _, notes = changelog_release.parse_latest_release(changelog.read_text(encoding="utf-8"))
            self.assertEqual(version, "0.1.0")
            self.assertEqual(notes, "- Primer corte.")


if __name__ == "__main__":
    unittest.main()
