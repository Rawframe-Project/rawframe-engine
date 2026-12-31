#!/usr/bin/env python3
"""The tests a change can reach, for the check's push tier.

    tools/affected.py <build tree> [<base>]
    tools/affected.py --meets <head> [<main>]

Prints the names of the tests in <build tree> that the change since <base>
(the merge base with origin/main unless named), together with the working
tree's own changes, can reach, one per line, or nothing when it reaches
none. A test is reached when its directory is a changed module's or host's,
or a module's or host's that depends on a changed module by the module
graph (tools/modules.txt), however indirectly. The cross-module scenarios
run whenever any module is reached. A module or host whose line in the graph
changed counts as changed, as does a directory the build's own file only
adds. A change the graph cannot place (the build's own files otherwise, a
vendored library, a game, a template, a test harness) reaches every test;
one that no test reads (the check's own scripts, documents) reaches none,
the full check after the push running everything.

With --meets it says instead where <head> and what <main> (origin/main unless
named) has taken since <head> left it can break each other, each being right
alone: the modules and hosts, `scenarios` and `games` that one of the two
changed and the other's change reaches, one per line, or nothing. A vendored
library counts as the modules that link it, and a template as the program that
makes a game of it. `everything`
stands for a change the graph cannot place, and the line goes on with the first
file that made it so, of each side that has one. The graph is that of both sides
together, whatever is checked out. Where it prints nothing, no build of the two
together can fail that did not fail for one of them; the rules that count
lines or read documents still can.
"""

import io
import pathlib
import re
import subprocess
import sys
import tarfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Read by no test: the full check, which CI runs after every merge,
# covers them. setup_ci.sh is not among them: it installs what the tests need.
UNREAD = re.compile(r"^(tools/(check\.sh|bench\.sh|web_budget\.sh|soak\.sh|affected\.py|advisories\.py|package_studio\.sh"
                    r"|check_repo\.py|remote_build\.sh|update_\w+\.sh|check_wgsl\.mjs|known_advisories\.txt|\w+_test\.py)$"
                    r"|tools/hooks/|\.github/|bench/|README\.md|CHANGELOG\.md|.*\.md$)")


def run(*arguments):
    """What the command prints. One that fails ends the program: an empty list
    in its place would be a change that reaches no test."""
    done = subprocess.run(arguments, cwd=ROOT, capture_output=True, text=True, check=False)
    if done.returncode != 0:
        sys.exit(f"affected.py: {' '.join(map(str, arguments))} failed: {done.stderr.strip()}")
    return done.stdout


def merge_base():
    return run("git", "merge-base", "HEAD", "origin/main").strip()


def added_directories(base, directories):
    """Whether the build's own file changed only in the directories it adds,
    which are then changed themselves."""
    lines = [line for line in run("git", "diff", "-U0", base or merge_base(), "--", "CMakeLists.txt").splitlines()
             if line[:1] in "+-" and not line.startswith(("+++", "---"))]
    named = [re.match(r"^[+-]\s*add_subdirectory\(([\w/]+)\)\s*$", line) for line in lines]
    if not lines or not all(named):
        return False
    directories.update(match.group(1) for match in named)
    return True


def changed(base):
    """The paths changed since `base`, committed or not."""
    if not base:
        base = merge_base()
    paths = set(run("git", "diff", "--name-only", base).split())
    for line in run("git", "status", "--porcelain", "--untracked-files=all").splitlines():
        paths.add(line[3:].split(" -> ")[-1])
    return sorted(path for path in paths if path)


def graph(text=None):
    """Each module's and host's direct dependencies, by name: of the working
    tree, or of a modules.txt's `text`."""
    depends = {}
    for line in ((ROOT / "tools/modules.txt").read_text() if text is None else text).splitlines():
        line = line.split("#", 1)[0].strip()
        if ":" in line:
            name, _, deps = line.partition(":")
            depends[name.strip()] = set(deps.split())
    return depends


def hosts():
    """Each host program's name to the directory that declares it."""
    named = {}
    for listing in list(ROOT.glob("hosts/*/CMakeLists.txt")) + list(ROOT.glob("launcher/*/CMakeLists.txt")):
        for name in re.findall(r"rawframe_host\(NAME (\w+)", listing.read_text()):
            named[name] = listing.parent.relative_to(ROOT).as_posix()
    return named


# What a library is built with where no file of third_party that is named after
# it says so.
BUILT_WITH = {"msquic": {"openssl", "quic"}, "openssl": {"quic"}}


def libraries(tree):
    """Each vendored library's name to the modules that link it in the commit
    `tree`, itself or another that is built with it. One that no module links is
    left out."""
    bare = lambda name: name.replace("_", "-").removeprefix("rawframe-")
    vendored = run("git", "ls-tree", "--name-only", tree, "third_party/").split()
    names = {library_of(path.split("/")[-1]) for path in vendored}
    telling = [path for path in run("git", "ls-tree", "-r", "--name-only", tree, "modules/").split()
               if re.fullmatch(r"modules/[^/]+/CMakeLists\.txt", path)]
    telling += [path for path in vendored if path.endswith(".cmake")]
    if not telling:
        return {}
    kept = subprocess.run(["git", "archive", tree, "--", *telling], cwd=ROOT, capture_output=True, check=True).stdout
    linked, beside = {}, {name: set(uses) for name, uses in BUILT_WITH.items()}
    with tarfile.open(fileobj=io.BytesIO(kept)) as files:
        for file in files.getmembers():
            if not file.isfile():
                continue
            path = pathlib.PurePosixPath(file.name)
            links = path.name == "CMakeLists.txt"
            text = files.extractfile(file).read().decode("utf-8")
            calls = re.findall(r"target_link_libraries\(([^)]*)\)" if links else r"(?m)^[^#\n]*", text)
            words = {bare(word) for call in calls for word in re.findall(r"[\w-]+", call)}
            found = {name for name in names if any(re.match(rf"{re.escape(name)}(-|$)", word) for word in words)}
            if links:
                linked[path.parent.name] = found
            else:
                # What a library's own file there names is built with it.
                beside.setdefault(library_of(path.name), set()).update(found)
    used = {}
    for module, direct in linked.items():
        for name in reaching_down(direct, beside):
            used.setdefault(name, set()).add(module)
    return used


def reaching_down(names, uses):
    """`names` and all that one of them uses, to the bottom."""
    found, left = set(), list(names)
    while left:
        name = left.pop()
        if name not in found:
            found.add(name)
            left.extend(uses.get(name, ()))
    return found


def tests_in(tree, directory):
    listed = run("ctest", "--test-dir", str(tree / directory), "-N")
    return re.findall(r"^\s*Test\s+#\d+: (\S+)", listed, re.MULTILINE)


def touched(paths, depends, programs, linked=None):
    """What a change of `paths` is in: modules and hosts by name, the scenarios,
    the games, which tests of several modules compile and play, and `everything`
    for what the graph cannot place. A library of `linked` is in the modules
    that link it, and a template in the program that makes a game of it."""
    owners = {directory: name for name, directory in programs.items()}
    linked = linked or {}
    names = set()
    for path in paths:
        parts = path.split("/")
        if UNREAD.match(path) or path == "tools/modules.txt":
            continue
        if parts[0] == "modules" and len(parts) > 1 and parts[1] in depends:
            names.add(parts[1])
        elif "/".join(parts[:2]) in owners:
            names.add(owners["/".join(parts[:2])])
        elif path.startswith("tests/scenarios/"):
            names.add("scenarios")
        elif parts[0] == "games":
            names.add("games")
        elif parts[0] == "templates" and "author" in programs:
            names.add("author")
        elif parts[0] == "third_party" and library_of(parts[1]) in linked:
            names |= linked[library_of(parts[1])]
        else:
            names.add("everything")
    return names


def library_of(name):
    """The library that a folder or a file of third_party is of."""
    return name.removesuffix(".cmake").replace("_", "-")


def reaching(names, depends):
    """`names` and all that depends on one of them, to the top."""
    reached = set(names)
    grown = True
    while grown:
        grown = False
        for name, deps in depends.items():
            if name not in reached and deps & reached:
                reached.add(name)
                grown = True
    if reached:
        reached |= {"scenarios", "games"}
    return reached


def unplaced(paths, depends, programs, linked):
    """The first of `paths` that the graph cannot place, if there is one."""
    return next((path for path in paths if "everything" in touched([path], depends, programs, linked)), None)


def meets(ours, theirs, depends):
    """Where one side's change is in what the other's reaches."""
    if not ours or not theirs:
        return set()
    if "everything" in ours | theirs:
        return {"everything"}
    return (reaching(ours, depends) & theirs) | (reaching(theirs, depends) & ours)


def print_meets(head, main_line):
    base = run("git", "merge-base", head, main_line).strip()
    graphs = [graph(run("git", "show", f"{side}:tools/modules.txt")) for side in (base, head, main_line)]
    depends = {}
    for each in graphs:
        for name, deps in each.items():
            depends.setdefault(name, set()).update(deps)
    # A host that is not checked out counts as everything.
    programs = hosts()
    linked = {}
    for side in (base, head, main_line):
        for name, modules in libraries(side).items():
            linked.setdefault(name, set()).update(modules)
    changes = []
    reasons = []
    for side, its in ((head, graphs[1]), (main_line, graphs[2])):
        paths = run("git", "diff", "--name-only", "--no-renames", base, side).split()
        names = touched(paths, depends, programs, linked)
        reasons.append(unplaced(paths, depends, programs, linked))
        # A module whose line changed is changed itself.
        changes.append(names | {name for name in depends if graphs[0].get(name) != its.get(name)})
    ours, theirs = changes
    for name in sorted(meets(ours, theirs, depends)):
        print(*([name, *filter(None, reasons)] if name == "everything" else [name]))


def main():
    if sys.argv[1] == "--meets":
        print_meets(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "origin/main")
        return
    tree = pathlib.Path(sys.argv[1])
    if not tree.is_absolute():
        tree = ROOT / tree
    base = sys.argv[2] if len(sys.argv) > 2 else ""
    depends = graph()
    programs = hosts()
    directories = set()
    reached = set()
    everything = False
    for path in changed(base):
        parts = path.split("/")
        if UNREAD.match(path):
            continue
        if parts[0] == "modules" and len(parts) > 1 and parts[1] in depends:
            reached.add(parts[1])
        elif parts[0] in ("hosts", "launcher") and len(parts) > 1:
            directories.add("/".join(parts[:2]))
        elif path == "tools/modules.txt":
            # A module or host whose line changed (a dependency added or
            # taken away, or the line new) is changed itself.
            for line in run("git", "diff", "-U0", base or merge_base(), "--", path).splitlines():
                named = re.match(r"^[+-](\w+):", line)
                if named:
                    reached.add(named.group(1))
        elif path == "CMakeLists.txt" and added_directories(base, directories):
            pass
        else:
            everything = True
    if everything:
        print("\n".join(tests_in(tree, ".")))
        return
    if not reached and not directories:
        return
    for name in reaching(reached, depends):
        if (ROOT / "modules" / name).is_dir():
            directories.add(f"modules/{name}")
        if name in programs:
            directories.add(programs[name])
    if any(directory.startswith("modules/") for directory in directories):
        directories.add("tests/scenarios")
    names = []
    for directory in sorted(directories):
        if (tree / directory).is_dir():
            names.extend(tests_in(tree, directory))
    if names:
        print("\n".join(sorted(set(names))))


if __name__ == "__main__":
    main()
