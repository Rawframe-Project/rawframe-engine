#!/usr/bin/env python3
"""Fuzzes one shard's share of the targets of a built sanitizer tree.

    fuzz_shard.py targets <tree> <shard> <of>            its build targets, one a line
    fuzz_shard.py fuzz <tree> <shard> <of> <seconds>     each for so long, two side by side
    fuzz_shard.py merge <tree> <shard> <of>              its corpora, minimized

A target's shard follows from its name alone, so a new target moves no other to
a shard that does not hold its corpus. The corpora lie in out/corpus, one
directory a target. Nothing printed tells a finding's input: tools/fuzz_target.sh
runs the targets and says what it keeps back.
"""

import concurrent.futures
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys

CORPUS = pathlib.Path("out/corpus")
MERGED = pathlib.Path("out/merged")
LOGS = pathlib.Path("out/fuzz-logs")
REPORTS = pathlib.Path("out/fuzz-reports")
# A runner has four threads on two cores.
SIDE_BY_SIDE = 2


def shard_of(target: str, of: int) -> int:
    return int(hashlib.sha256(target.encode()).hexdigest(), 16) % of


def tests(tree: str) -> dict[str, list[str]]:
    """Every fuzz target's command, empty until it is built, by its name: that
    of its test after rawframe_ (rawframe_module_fuzz)."""
    listed = subprocess.run(["ctest", "--test-dir", tree, "--show-only=json-v1", "-R", "_fuzz_"],
                            capture_output=True, text=True, check=True)
    found = {f"rawframe_{test['name']}": test.get("command", []) for test in json.loads(listed.stdout)["tests"]}
    if not found:
        sys.exit(f"fuzz_shard.py: {tree} has no fuzz target")
    return found


def fuzz(target: str, command: list[str], seconds: str) -> bool:
    """Runs one with the arguments its test gives it but the fixed seed and
    run count of the check."""
    corpus = CORPUS / target
    corpus.mkdir(parents=True, exist_ok=True)
    given = [each for each in command if not each.startswith(("-runs=", "-seed="))]
    return subprocess.run(["tools/fuzz_target.sh", *given, f"-max_total_time={seconds}", "-timeout=20", str(corpus)],
                          stdin=subprocess.DEVNULL).returncode == 0


def merge(target: str, command: list[str]) -> bool:
    """Into a fresh directory, swapped in only when the merge finished."""
    fresh = MERGED / target
    shutil.rmtree(fresh, ignore_errors=True)
    fresh.mkdir(parents=True)
    LOGS.mkdir(parents=True, exist_ok=True)
    with open(LOGS / f"{target}.merge.log", "wb") as log:
        done = subprocess.run([command[0], "-merge=1", str(fresh), str(CORPUS / target)],
                              stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    if done.returncode != 0:
        print(f"::error::{target}: the merge failed", flush=True)
        return False
    shutil.rmtree(CORPUS / target)
    fresh.rename(CORPUS / target)
    return True


def main() -> int:
    what, tree, shard, of, *rest = sys.argv[1:]
    mine = {name: command for name, command in sorted(tests(tree).items()) if shard_of(name, int(of)) == int(shard)}
    if what == "targets":
        print("\n".join(mine))
        return 0
    unbuilt = [name for name, command in mine.items() if not command]
    if unbuilt:
        sys.exit(f"fuzz_shard.py: not built: {' '.join(unbuilt)}")
    if what == "fuzz":
        shutil.rmtree(REPORTS, ignore_errors=True)
        run = lambda each: fuzz(*each, *rest)
    elif what == "merge":
        run = lambda each: merge(*each)
    else:
        sys.exit(__doc__)
    with concurrent.futures.ThreadPoolExecutor(SIDE_BY_SIDE) as pool:
        passed = list(pool.map(run, mine.items()))
    for report in sorted(REPORTS.glob("*.txt")) if what == "fuzz" else []:
        print(report.read_text(encoding="utf-8", errors="replace"))
    print(f"{sum(passed)} of {len(passed)} targets of shard {shard} of {of} passed")
    return 0 if all(passed) else 1


if __name__ == "__main__":
    sys.exit(main())
