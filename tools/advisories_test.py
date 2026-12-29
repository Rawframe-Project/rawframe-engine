#!/usr/bin/env python3
"""Tests of advisories.py: which versions an advisory covers, by the texts
that repositories have published, and which libraries the table of pins gives
it. It asks nobody."""

import pathlib
import unittest

import advisories


class Advisories(unittest.TestCase):
    def test_a_version_is_held_against_what_repositories_write(self) -> None:
        for version, affected, patched, covered in (
                ("2.6.1", "<2.5.12, <2.6.3", "2.5.12, 2.6.3", True),
                ("2.6.3", "<2.5.12, <2.6.3", "2.5.12, 2.6.3", False),
                ("2.6.1", "", "2.5.10, 2.4.19", False),
                ("2.7.0", "< 2.6.5, < 2.5.14", "2.6.5, 2.5.14", False),
                ("14.5.1", ">= 5.3.0, <= 14.6.0", "", True),
                ("14.5.1", "8.5.0- 10.0.1", "", False),
                ("14.5.1", "None", "", True)):
            with self.subTest(version=version, affected=affected, patched=patched):
                self.assertEqual(advisories.covers(version, affected, patched), covered)

    def test_only_what_nobody_has_read_is_told(self) -> None:
        said = advisories.judged({"Lib 1.2": {"CVE-1": "read", "CVE-2": "new"}}, {"CVE-1": "why", "CVE-3": "gone"})
        self.assertEqual(said, ["- Lib 1.2: CVE-2, new",
                                "- tools/known_advisories.txt: CVE-3 covers nothing here any more"])

    def test_the_table_gives_every_library_with_a_commit(self) -> None:
        table = (advisories.ROOT / "docs/operations/dependencies.md").read_text(encoding="utf-8")
        named = [name.split()[0] for name, _, _ in advisories.pins(table)]
        # What is no code, is no copy, or is this repository.
        without = {"Library", "wasi-libc", "IBM", "Shader", "Rawframe"}
        rows = [line.split()[1] for line in table.split("## Moving a pin")[0].splitlines()
                if line.startswith("| ") and line.split()[1] not in without]
        self.assertEqual(named, rows)


if __name__ == "__main__":
    unittest.main()
