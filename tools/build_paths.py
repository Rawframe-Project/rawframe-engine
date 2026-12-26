#!/usr/bin/env python3
"""Whether what is given to players or authors tells whose machine built it.

    tools/build_paths.py <file or folder>...

Looks in every file for this repository's folder and for the home folder of who
runs it, however its slashes stand, in UTF-8 and UTF-16, and names each file
that holds one. Two of their folders one in the other are enough, as a relative
path may hold no more of them. A program holds the name of every source file
whose place it can log; the compiler is told to leave the root out
(cmake/rawframe.cmake, tools/build_quic.sh). Symbols (.pdb) hold them all, and
are given to nobody. A desktop entry names the folder it was packed into, for
the machine it is on.
"""
import itertools
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def plain(data: bytes) -> bytes:
    """The bytes with one kind of slash, one at a time, in lower case."""
    data = data.lower().replace(b"\\", b"/")
    while b"//" in data:
        data = data.replace(b"//", b"/")
    return data


def told(path: pathlib.Path, names: list[bytes]) -> str | None:
    """What of `names` the file holds, with some of what follows it."""
    data = path.read_bytes()
    for text in (plain(data), plain(data.replace(b"\0", b""))):
        for name in names:
            at = text.find(name)
            if at >= 0:
                return text[at : at + len(name) + 60].split(b"\0")[0].decode("utf-8", "replace")
    return None


def main(arguments: list[str]) -> int:
    if not arguments:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    # One alone, such as `/root` or a user called `rawframe`, would be found in
    # anything.
    names = sorted(
        {
            f"{one}/{next}/".lower().encode()
            for folder in (ROOT, pathlib.Path.home())
            for one, next in itertools.pairwise(folder.parts[1:])
        }
    )
    bad = 0
    looked = 0
    for argument in arguments:
        given = pathlib.Path(argument)
        for path in sorted(given.rglob("*")) if given.is_dir() else [given]:
            if not path.is_file() or path.suffix in (".pdb", ".desktop"):
                continue
            looked += 1
            if (found := told(path, names)) is not None:
                bad += 1
                print(f"build_paths: {path} holds {found}", file=sys.stderr)
    print(f"build_paths: {bad} of {looked} files name the machine that built them")
    return 1 if bad or not looked else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
