#!/usr/bin/env python3
"""What a Windows tree tells its compiler to optimize.

    tools/build_flags.py <build tree>

Prints each set of options once, with how many files get it, and fails where an
optimized file is not inlined in full: CMake's own flags for a build with debug
information hold that back (cmake/rawframe.cmake), and nothing else shows it.
"""
import collections
import json
import pathlib
import re
import sys

# The last one given counts, and /O2 stands for /Ob2 too.
OPTIMIZES = re.compile(r"(?<!\S)[/-](?:O[12dxtsib]\S*|clang:-O\S+|arch:\S+|clang:-m\S+|fp:\S+|clang:-ff\S*)")
INLINES = re.compile(r"(?<!\S)[/-](?:O[12x]|Ob\d)(?!\S)")


def main(arguments: list[str]) -> int:
    if len(arguments) != 1:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    commands = json.loads(pathlib.Path(arguments[0], "compile_commands.json").read_text(encoding="utf-8"))
    sets: dict[str, list[str]] = collections.defaultdict(list)
    held_back = []
    for each in commands:
        sets[" ".join(OPTIMIZES.findall(each["command"]))].append(each["file"])
        inlines = INLINES.findall(each["command"])
        if any(option[1:] in ("O1", "O2", "Ox") for option in inlines) and inlines[-1][1:] in ("Ob0", "Ob1"):
            held_back.append(each["file"])
    for options, files in sorted(sets.items(), key=lambda pair: -len(pair[1])):
        print(f"{len(files):6} files, {files[0]} first: {options or 'nothing'}")
    if held_back:
        print(f"build_flags: {len(held_back)} files are optimized and not inlined in full, {held_back[0]} first")
    return 1 if held_back else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
