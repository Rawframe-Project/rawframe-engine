#!/usr/bin/env python3
"""Tests of quarantined.py: which failures it forgives, in a tree of made-up
tests that ctest runs without a build."""

import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

import quarantined

ISSUE = "https://example.org/issues/7"
KNOWN = {"shaky": ISSUE}
FAILS = "-c \"print('why it failed'); raise SystemExit(1)\""
TREE = f"""add_test(shaky "{pathlib.Path(sys.executable).as_posix()}" {FAILS})
set_tests_properties(shaky PROPERTIES LABELS "integration;quarantined")
"""
# One that the quarantined test needs, and that has no label of its own.
FIXTURE = f"""add_test(prepared "{pathlib.Path(sys.executable).as_posix()}" {FAILS})
set_tests_properties(prepared PROPERTIES FIXTURES_SETUP ground)
set_tests_properties(shaky PROPERTIES FIXTURES_REQUIRED ground)
"""


def ran(tests: str, known: dict[str, str]) -> tuple[int, str]:
    with tempfile.TemporaryDirectory() as tree:
        pathlib.Path(tree, "CTestTestfile.cmake").write_text(tests, encoding="utf-8")
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            status = quarantined.run(tree, [], known)
        return status, said.getvalue()


class Quarantined(unittest.TestCase):
    def test_only_a_known_failure_is_forgiven(self) -> None:
        status, said = ran(TREE, KNOWN)
        self.assertEqual(status, 0, said)
        self.assertIn(f"quarantined and failed: shaky, {ISSUE}", said)
        self.assertIn("why it failed", said)
        self.assertEqual(ran(TREE, {})[0], 1)
        self.assertEqual(ran(TREE + FIXTURE, KNOWN)[0], 1)


if __name__ == "__main__":
    unittest.main()
