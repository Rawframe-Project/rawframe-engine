#!/usr/bin/env python3
"""Asks for the published security advisories of what third_party holds, and
prints each that covers a version here and is not in known_advisories.txt with
the reason it does not reach the engine. It ends with 3 where there is one.

The libraries, their upstreams and commits are those of the table of pins in
docs/operations/dependencies.md. Each is asked for twice, since neither place
has everything: OSV by its commit, and GitHub by the advisories its own
repository published. An entry of known_advisories.txt that covers nothing
here any more is printed too, so that the list stays as long as it has to be.
What a library holds of others in its turn is not asked for.

usage: advisories.py        (GH_TOKEN, where given, is shown to GitHub alone)
"""

import concurrent.futures
import json
import os
import pathlib
import re
import sys
import time
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
PIN = re.compile(r"^\| ([^|]+?) \| `([\w.-]+/[\w.-]+)`[^|]*\| [^|]*?`([0-9a-f]{40})`", re.MULTILINE)
NUMBER = re.compile(r"\d+(?:\.\d+)+")


def pins(table: str) -> list[tuple[str, str, str]]:
    """Name with version, repository and commit of every library that has them."""
    return PIN.findall(table)


def number(text: str) -> tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


def covers(version: str, affected: str, patched: str) -> bool:
    """Whether an advisory on GitHub covers a version. Both texts are written
    by hand, so what cannot be read covers it."""
    ours = number(version)
    mended = [number(one) for one in NUMBER.findall(patched)]
    if mended:
        # One for each series that is kept up: ours goes by its own.
        same = [one for one in mended if one[:2] == ours[:2]]
        return ours < max(same or mended)
    below = re.findall(r"<(=?)\s*v?(\d+(?:\.\d+)+)", affected)
    if below:
        return any(ours <= number(top) if with_it else ours < number(top) for with_it, top in below)
    named = [number(one) for one in NUMBER.findall(affected)]
    return not named or ours <= max(named)


def asked(url: str, body: dict | None = None, token: str = "") -> object:
    """A service's answer. One that does not come is asked for twice more,
    and then ends the program: no answer is no all-clear."""
    request = urllib.request.Request(url, headers={"User-Agent": "advisories"})
    if body is not None:
        request.data = json.dumps(body).encode()
    if token:
        request.add_header("Authorization", f"Bearer {token}")
    for wait in (5, 20, None):
        try:
            with urllib.request.urlopen(request, timeout=30) as answer:
                return json.load(answer)
        except OSError:
            if wait is None:
                raise
            time.sleep(wait)
    return None


def published(name: str, repository: str, commit: str) -> dict[str, str]:
    """What covers one library here: each advisory's name, and what it says."""
    found = {}
    said = asked("https://api.osv.dev/v1/query", {"commit": commit})
    for one in said.get("vulns", []):
        found[one["id"]] = one.get("summary") or one.get("details", "")[:120]
    version = NUMBER.search(name)
    for one in asked(f"https://api.github.com/repos/{repository}/security-advisories?per_page=100",
                     token=os.environ.get("GH_TOKEN", "")):
        parts = one["vulnerabilities"] or [{}]
        if version is None or any(covers(version[0], part.get("vulnerable_version_range") or "",
                                         part.get("patched_versions") or "") for part in parts):
            found[one["cve_id"] or one["ghsa_id"]] = one["summary"]
    return found


def judged(found: dict[str, dict[str, str]], known: dict[str, str]) -> list[str]:
    """What to print of it all; nothing where every advisory is known."""
    said = [f"- {name}: {entry}, {' '.join(text.split())}"
            for name, entries in found.items() for entry, text in entries.items() if entry not in known]
    named = {entry for entries in found.values() for entry in entries}
    return said + [f"- tools/known_advisories.txt: {entry} covers nothing here any more" for entry in known
                   if entry not in named]


def main() -> int:
    table = (ROOT / "docs/operations/dependencies.md").read_text(encoding="utf-8")
    listed = (ROOT / "tools/known_advisories.txt").read_text(encoding="utf-8")
    known = dict(line.split(" ", 1) for line in listed.splitlines() if line and not line.startswith("#"))
    libraries = pins(table)
    with concurrent.futures.ThreadPoolExecutor(8) as several:
        found = several.map(lambda library: published(*library), libraries)
        said = judged({name: entries for (name, _, _), entries in zip(libraries, found)}, known)
    print("\n".join(said) or f"no unknown advisory covers the {len(libraries)} libraries asked for")
    return 3 if said else 0


if __name__ == "__main__":
    sys.exit(main())
