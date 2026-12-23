#!/usr/bin/env python3
"""Runs a built tree's tests labeled `quarantined`: those known to fail now
and then, each with its issue on the line above its label.

Each that fails is printed, its issue and the end of its output with it, and
is not counted: a known failure would hide the one beside it. Everything else
fails this program: ctest that does not run, a test that fails without the
label (a fixture), and a quarantined test that names no issue.

usage: quarantined.py <build tree> [ctest arguments...]
"""

import json
import pathlib
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ElementTree

LABEL = "quarantined"
# What is printed of a failed test: its last lines, cut short.
LINES = 60
LETTERS = 1200
# The label and the issue above it, the tests' names between.
QUARANTINE = re.compile(
    r"#[^\n]*?(https://\S+/issues/\d+)[^\n]*\n\s*set_tests_properties\(([^)]*?)\bPROPERTIES\b([^)]*)\)")


def issues(root: pathlib.Path) -> dict[str, str]:
    """The issue of every quarantined test, by the test's name."""
    found = {}
    listed = subprocess.run(["git", "-C", str(root), "ls-files", "--", "*CMakeLists.txt"],
                            capture_output=True, text=True, check=True)
    for name in listed.stdout.splitlines():
        for issue, tests, properties in QUARANTINE.findall((root / name).read_text(encoding="utf-8")):
            if LABEL in properties:
                found |= dict.fromkeys(tests.split(), issue)
    return found


def judged(results: ElementTree.Element, labeled: set[str], known: dict[str, str]) -> tuple[list[str], bool]:
    """What to print of ctest's results, and whether anything in them counts."""
    said = []
    counts = False
    for case in results.iter("testcase"):
        name = case.get("name", "")
        if name in labeled and name not in known:
            said.append(f"quarantined without an issue on the line above its label: {name}")
            counts = True
        if case.get("status") != "fail":
            continue
        forgiven = name in labeled
        counts = counts or not forgiven
        said.append(f"quarantined and failed: {name}, {known.get(name, 'no issue')}" if forgiven
                    else f"failed, and is not quarantined: {name}")
        # libFuzzer prints a finding's input, and CI's logs are public.
        if "_fuzz_" in name:
            said.append("    a fuzz target: run it locally to see the finding")
            continue
        lines = (case.findtext("system-out") or "").splitlines()
        said += [f"    {line[:LETTERS]}" for line in lines[-LINES:]]
    return said, counts


def run(tree: str, arguments: list[str], known: dict[str, str]) -> int:
    """Runs and judges them; the status to exit with."""
    chosen = ["ctest", "--test-dir", tree, "-L", f"^{LABEL}$", *arguments]
    listed = subprocess.run([*chosen, "--show-only=json-v1"], capture_output=True, text=True)
    if listed.returncode != 0:
        print(f"quarantined: ctest does not list the tests of {tree}\n{listed.stderr}")
        return 1
    labeled = {test["name"] for test in json.loads(listed.stdout)["tests"]
               for each in test.get("properties", []) if each["name"] == "LABELS" and LABEL in each["value"]}
    if not labeled:
        print("quarantined: no such test here")
        return 0
    with tempfile.TemporaryDirectory() as folder:
        written = pathlib.Path(folder) / "results.xml"
        ran = subprocess.run([*chosen, "--timeout", "1200", "--output-junit", str(written)],
                             capture_output=True, text=True, errors="replace")
        if not written.is_file():
            print(f"quarantined: ctest did not run\n{ran.stdout}{ran.stderr}")
            return 1
        results = ElementTree.parse(written).getroot()
    said, counts = judged(results, labeled, known)
    failed = sum(1 for case in results.iter("testcase") if case.get("status") == "fail")
    print("\n".join([f"quarantined: {len(labeled)} run, {failed} failed", *said]))
    # ctest failed, and none of its tests says why.
    return 1 if counts or (ran.returncode != 0 and failed == 0) else 0


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    return run(sys.argv[1], sys.argv[2:], issues(pathlib.Path(__file__).resolve().parent.parent))


if __name__ == "__main__":
    sys.exit(main())
