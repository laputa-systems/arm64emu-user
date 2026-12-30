#!/usr/bin/env python3
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import check_needs
import path_filter


class ClassifyTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.repo = Path(self.dir.name)
        self._git("init", "-q", "-b", "main")
        self._git("config", "user.email", "t@t.t")
        self._git("config", "user.name", "t")
        (self.repo / "code.rs").write_text("x\n", encoding="utf-8")
        (self.repo / "README.md").write_text("# doc\n", encoding="utf-8")
        self._commit("base")
        self.base = self._head()

    def tearDown(self):
        self.dir.cleanup()

    def _git(self, *args):
        subprocess.run(["git", *args], cwd=self.repo, check=True, capture_output=True)

    def _commit(self, message):
        self._git("add", "-A")
        self._git("commit", "-qm", message)
        return self._head()

    def _head(self):
        out = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=self.repo,
            check=True,
            capture_output=True,
            text=True,
        )
        return out.stdout.strip()

    def test_docs_only_is_not_code(self):
        (self.repo / "README.md").write_text("# more\n", encoding="utf-8")
        head = self._commit("docs")
        self.assertFalse(path_filter.classify(self.base, head, cwd=self.repo))

    def test_ticket_with_docs_is_not_code(self):
        (self.repo / "work/tickets").mkdir(parents=True)
        (self.repo / "work/tickets/AB-1.json").write_text("{}\n", encoding="utf-8")
        (self.repo / "README.md").write_text("# more\n", encoding="utf-8")
        head = self._commit("ticket")
        self.assertFalse(path_filter.classify(self.base, head, cwd=self.repo))
        (self.repo / "work/tickets/tool.py").write_text("x\n", encoding="utf-8")
        head = self._commit("tool")
        self.assertTrue(path_filter.classify(self.base, head, cwd=self.repo))

    def test_source_change_is_code(self):
        (self.repo / "code.rs").write_text("y\n", encoding="utf-8")
        head = self._commit("code")
        self.assertTrue(path_filter.classify(self.base, head, cwd=self.repo))

    def test_zero_and_empty_and_bogus_fail_closed(self):
        self.assertTrue(path_filter.classify("0" * 40, self.base, cwd=self.repo))
        self.assertTrue(path_filter.classify(self.base, self.base, cwd=self.repo))
        self.assertTrue(path_filter.classify("deadbeef" * 5, self.base, cwd=self.repo))


class CheckNeedsTest(unittest.TestCase):
    def test_skipped_and_success_pass(self):
        needs = {
            "changes": {"result": "success"},
            "a": {"result": "skipped"},
            "b": {"result": "success"},
        }
        self.assertEqual(check_needs.failed(needs), [])

    def test_failure_and_cancellation_fail(self):
        self.assertEqual(
            check_needs.failed({"changes": {"result": "success"}, "a": {"result": "failure"}}),
            ["a"],
        )
        self.assertEqual(
            check_needs.failed({"changes": {"result": "failure"}, "a": {"result": "skipped"}}),
            ["changes"],
        )
        self.assertEqual(check_needs.failed({"a": {"result": "cancelled"}}), ["a"])
        # A job abandoned before it ran (runner capacity) must fail the
        # aggregator, not slip through as neither pass nor fail.
        self.assertEqual(
            check_needs.failed({"changes": {"result": "success"}, "macos": {"result": "abandoned"}}),
            ["macos"],
        )


if __name__ == "__main__":
    unittest.main()
