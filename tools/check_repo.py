#!/usr/bin/env python3
"""Repository rules the compiler cannot see.

1. Module boundaries: a module's or host's sources include only its own
   headers and the headers of modules on its line in tools/modules.txt.
2. File size: handwritten source fails at 1,500 lines and is
   reported from 1,000. Tables a tool writes under a `generated` directory
   are not handwritten and are not measured.
3. Owner rules: no em dash in any text file, added or not, and no
   attribution in any commit message: a `Co-authored-by:` or
   `claude-session:` trailer in its last paragraph, where git reads
   trailers, or a line that begins as a tool's footer does ("Generated
   with", "This PR was generated with"). A message that only names them,
   quoted or not, passes. The commits in ATTRIBUTION_ALLOWED are on main for
   good, each with the reason; only their em dashes are checked.
4. No `.value()` call in engine source: on a Result it throws on failure, and
   exceptions are disabled. Test for `has_value()` and
   dereference, or use RAWFRAME_TRY_ASSIGN.
5. The execution layer's bounds live only in rawframe/execution/bounds.h: no other
   execution source spells one of its capacities or builds a duration from a
   literal count of seconds or milliseconds.
6. The dedicated server's closure: nothing the `dedicated_server` line reaches, however far down,
   is a presentation, client, test-transport, or toolchain module: no audio,
   no localization, no authoring transactions, no client
   input, no loopback or browser transport, and no import, cook, or build
   tooling.
7. A fragment shader reads every input it declares: crossed to HLSL
   for Direct3D 12, an input never read is left out and the rest no longer
   line up with the vertex stage's outputs, which Direct3D 12 links by place.
8. The launcher family lives under launcher/,
   outside every engine closure: no module or host depends on a launcher
   unit, and only launcher sources include OpenSSL's TLS (openssl/ssl.h).
9. No runtime's closure reaches authoring tooling: the command layer, the session, and Studio are a tool's, never a
   game's, a client's, or a server's.
10. Studio's surface table holds its ten
   kinds and no other, keeps its budgets (fourteen panels, eight
   viewport modes, ten toolbar commands), and gives every surface a
   headless path, "none needed" where the contract says so.
11. The Python a tracked shell script or a workflow's `run:` block runs as
   `python3 -c '...'` compiles: an apostrophe in it ends the shell's quote
   and leaves Python a broken program, which only shows when the script
   runs, perhaps only at night.
12. No `std::random_device` in engine source: libstdc++ reads it from the
   processor's RDSEED, which AMD's Zen 5 answers with zero for many calls
   under load, so what it mints repeats. Fresh values come from
   rawframe/base/secure_random.h.
13. No C library transcendental in the source or the headers of a module
   whose results reach the simulation or a cooked output (`DETERMINISTIC`),
   however it is spelled (`sin`, `std::sin`, `::sin`, `::std::sin`, `sinf`,
   `sinl`): glibc, the
   MSVC runtime and Apple's libm each round the last bit of `sin`, `exp`,
   `pow` and the rest their own way, so a server and a client, or two
   machines cooking one game, would differ. Such code calls
   rawframe/base/elementary.h, and a length is `std::sqrt` of a sum of
   squares, never `std::hypot`. A line that only presents what it computes
   says so with `// presentation only`.

Exits non-zero on any failure and prints one line per finding.
"""

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE_SUFFIXES = {".h", ".hpp", ".cpp", ".cc", ".c"}
FAIL_LINES = 1500
REPORT_LINES = 1000
# So near the limit, two changes that each pass can go over it together on main.
NEAR_LINES = 1450
EM_DASH = chr(0x2014)
# Git takes a trailer's key with blanks before its colon too.
TRAILER = re.compile(r"(co-authored-by|claude-session)\s*:", re.IGNORECASE)
# A footer may follow marks of its own (an emoji, a dash, a bracket or an
# underscore of Markdown), but not a quote or a backtick, which make it a
# mention.
FOOTER = re.compile(r"(?:[^\w\"'`]|_)*(this pr was )?generated with\b", re.IGNORECASE)
# Commits already on main that carry such lines; history is not rewritten.
ATTRIBUTION_ALLOWED = {
    # v0.0.1's squash, merged with release-please's footer and GitHub's
    # Co-authored-by lines for the release bot and the owner.
    "e77003bd55a41a3c0aa57a4718842a085c5541a6",
    # v0.1.0's squash, which the manager's merge tool made from the release
    # pull request's body with release-please's footer still in it.
    "d0f7bda78f9c5cbf77537927612e2b5e49fa063b",
    # v0.9.0's squash, made the same way from release-please's body.
    "b1a43404296f1f455c07d9259c9fe679f8eaf0fc",
    # v0.11.0's squash, merged by hand with release-please's footer and
    # GitHub's Co-authored-by lines for the release bot and the owner.
    "136b2f5339f0e630e7a794a08a0a626e088c8f17",
}
# Commits on main merged with an em dash in their message, which history
# keeps: #597's squash, whose body's table marks an unchanged cell so.
EM_DASH_ALLOWED = {
    "9d8a5a58fbf9a3062790e4da9e6727ae408c4a4d",
}
VALUE_CALL = re.compile(r"\.value\(\s*\)")
RANDOM_DEVICE = re.compile(r"\bstd::random_device\b")
# What asks the disk and throws where it cannot answer, unless it is given an
# error code: a directory entry's questions, and the functions of one path.
RESOLVED = re.compile(r"\b(?:weakly_)?canonical\(")
ENTRY_CALL = re.compile(r"(?:->|\.)(is_regular_file|is_directory|is_symlink|is_other|file_size|last_write_time|symlink_status)\(\s*\)")
PATH_CALL = re.compile(r"\bstd::filesystem::(absolute|canonical|weakly_canonical|exists|is_regular_file|is_directory|is_symlink|is_empty|is_other|file_size|last_write_time|status|symlink_status|read_symlink|create_directory|create_directories|remove|remove_all)\(")
# The modules whose results reach a World, physics, navigation, replication,
# a checksum, or what the cook writes (docs/internals/determinism.md).
DETERMINISTIC = {
    "animation", "animation_import", "audio_import", "blockout", "build", "content", "cook", "font_import",
    "game_content", "kest", "material", "mesh", "mesh_import", "navigation", "physics", "physics2d", "physics3d",
    "scatter", "scene", "scene_bake", "sequence", "spline", "stand", "terrain", "texture", "texture_import", "tilemap",
    "input_kest", "vfx", "wind", "world", "world_animation", "world_kest", "world_replication", "world_runtime", "world_save",
    "world_snapshot",
}
# A call of one of the C library's transcendentals, qualified by std::, by
# the global namespace or by both, or not at all, in any precision (an f or an
# l after its name); a member's or another namespace's function of the same
# name is not one.
LIBM_CALL = re.compile(
    r"(?<![\w:.>])(?:::)?(?:std::)?"
    r"(sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|asinh|acosh|atanh|sincos|exp|exp2|expm1|log|log2|log10"
    r"|log1p|pow|cbrt|hypot|erf|erfc|tgamma|lgamma)[fl]?\s*\(")
# A string, or a character: one character or one escape between quotes, not
# after a digit, so a digit separator (1'000'000, 0xFF'FF) is not one. Read
# from the left, whichever opens first, so '"' is a character and "'" a string.
LITERAL = re.compile(r'"(?:[^"\\]|\\.)*"' r"|(?<![0-9A-Fa-f])'(?:[^'\\]|\\(?:'|[^']+))'")
PRESENTATION_ONLY = "// presentation only"
# What a module's tests are compiled with, and in it a path into the builder's source
# tree, under any of CMake's names for it: RAWFRAME_TEST_FILES is where the files are on
# the machine that runs the tests, which may be a device (tools/android_tests.sh). A
# script for the builder's Python may be named so, since it runs on the builder alone.
TEST_DEFINITIONS = re.compile(r"target_compile_definitions\(\s*rawframe_\w+_tests\b[^()]*\)")
BUILDER_PATH = re.compile(r"\$\{\w*(?:SOURCE|LIST)_DIR\}[^\s\"';)]*")
CMAKE_COMMENT = re.compile(r"#[^\n]*")
BOUNDS_HEADER = Path("modules/execution/include/rawframe/execution/bounds.h")
BOUNDS_LITERAL = re.compile(r"\b(4096|1024)\b|from(Milli)?[Ss]econds\(\s*\d")
# Vendored providers stay behind their module: no public
# header includes one.
PROVIDER_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"](miniaudio\.h|opus\.h|opus/|msquic\.h|openssl/|maul2d/|maul3d/|kest/|zstd\.h|zstd_errors\.h|cgltf\.h|meshoptimizer\.h|maul-rhi/|maul-window/|maul-nav/|maul-audio/|maul-vfx/|maul-anim/)', re.MULTILINE)
# Maul RHI is declared by the rendering cluster alone, Maul Window by the
# window module alone, Maul UI by the UI module, Maul Nav by the
# navigation module, Maul Audio by the audio module, and Maul Anim by the
# animation module, and by the springs module for its springs:
# anywhere else, including one is refused.
CLUSTERS = {"maul-rhi/": {"render", "render_canvas", "render_canvas_gpu", "render_scene", "render_scene_gpu", "particles_gpu", "cover_gpu"}, "maul-window/": {"window"}, "maul-ui/": {"ui"}, "maul-nav/": {"navigation"}, "maul-audio/": {"audio"}, "maul-vfx/": {"particles"}, "maul-anim/": {"animation", "springs"}}
CLUSTER_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"](maul-rhi/|maul-window/|maul-ui/|maul-nav/|maul-audio/|maul-vfx/|maul-anim/)', re.MULTILINE)
SERVER = "dedicated_server"
NOT_IN_SERVER = {
    "audio", "world_audio", "localization", "world_localization", "authoring",
    "input", "input_kest", "network_loopback", "network_web", "window", "input_window", "window_host",
    "cook", "audio_import", "mesh_import", "animation_import", "texture_import", "font_import", "build", "render_canvas",
    "render", "render_canvas_gpu", "render_scene", "render_scene_gpu", "cover", "cover_gpu", "springs", "particles", "particles_gpu", "view", "ui", "world_ui",
    "xr",
}
# Source formats are decoded in import tooling only: no process
# that plays reaches an importer or the cook.
RUNTIMES = ("dedicated_server", "client", "web_client", "bots", "arena")
IMPORT_TOOLING = {"cook", "audio_import", "mesh_import", "animation_import", "texture_import", "font_import"}
AUTHORING_TOOLING = {"authoring", "authoring_session", "studio"}
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]rawframe/([a-z0-9_]+)/', re.MULTILINE)
SOURCE_ROOTS = ("modules", "hosts", "launcher")
TLS_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]openssl/(ssl|tls1)\.h', re.MULTILINE)
# A single-quoted shell string holds no quote, so one ends the program,
# unless it is spelled as the shell spells one there: '\'' or '"'"', the
# string ended, a quote quoted another way, and the string begun again.
INLINE_PYTHON = re.compile(r"""\bpython3?(?:\s+-[A-Za-z]+)*\s+-c\s+'((?:[^']|'\\''|'"'"')*)'""")
QUOTED_QUOTE = re.compile(r"""'\\''|'"'"'""")
# A workflow step's script: its `run:` key and a literal block.
RUN_BLOCK = re.compile(r"^(\s*(?:-\s+)?)run:\s*\|[-+]?\s*$")
# A workflow expression, which GitHub replaces with its value before the
# shell reads the script; a number stands in for it.
EXPRESSION = re.compile(r"\$\{\{.*?\}\}")


def repository_files():
    # Files not yet added count too, so a check before a commit sees them.
    listing = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"], cwd=ROOT,
                             capture_output=True, check=True)
    return [ROOT / name for name in listing.stdout.decode().split("\0") if name]


def read_modules():
    allowed = {}
    for line in (ROOT / "tools" / "modules.txt").read_text().splitlines():
        match = re.match(r"^([a-z0-9_]+):(.*)$", line)
        if match:
            allowed[match.group(1)] = set(match.group(2).split())
    return allowed


HOST_NAME = re.compile(r"rawframe_host\(NAME ([a-z0-9_]+)")


def row_of(relative):
    """A module's row is its directory's name; a host's is the name its
    CMakeLists.txt gives it, which may differ (hosts/build is build_tool),
    and so is a launcher program's."""
    if relative.parts[0] in ("hosts", "launcher"):
        found = HOST_NAME.search((ROOT / relative.parts[0] / relative.parts[1] / "CMakeLists.txt").read_text())
        if found:
            return found.group(1)
    return relative.parts[1]


def check_boundaries(files, allowed, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] not in SOURCE_ROOTS or path.suffix not in SOURCE_SUFFIXES:
            continue
        module = row_of(relative)
        if module not in allowed:
            findings.append(f"{relative}: module '{module}' is not listed in tools/modules.txt")
            continue
        permitted = allowed[module] | {module}
        # Tests may also use the harness.
        if len(relative.parts) > 2 and relative.parts[2] == "tests":
            permitted = permitted | {"test"}
        for included in INCLUDE.findall(path.read_text(errors="replace")):
            if included not in permitted:
                findings.append(f"{relative}: includes rawframe/{included}/, not allowed for module '{module}'")


def check_server_closure(allowed, findings):
    reached, pending = set(), [SERVER]
    while pending:
        module = pending.pop()
        for dependency in allowed.get(module, ()):
            if dependency not in reached:
                reached.add(dependency)
                pending.append(dependency)
    for module in sorted(reached & NOT_IN_SERVER):
        findings.append(f"tools/modules.txt: the dedicated server's closure reaches module '{module}', which it may not")


def check_runtime_closures(allowed, findings):
    for runtime in RUNTIMES:
        reached, pending = set(), [runtime]
        while pending:
            module = pending.pop()
            for dependency in allowed.get(module, ()):
                if dependency not in reached:
                    reached.add(dependency)
                    pending.append(dependency)
        for module in sorted(reached & IMPORT_TOOLING):
            findings.append(f"tools/modules.txt: {runtime}'s closure reaches import tooling '{module}', which it may not")
        for module in sorted(reached & AUTHORING_TOOLING):
            findings.append(
                f"tools/modules.txt: {runtime}'s closure reaches authoring tooling '{module}', which it may not")


def check_web_closure(allowed, findings):
    """Every module the web build holds is known, and so is each dependency."""
    lines = (ROOT / "tools" / "web_modules.txt").read_text().splitlines()
    web = {name for line in lines if line and not line.startswith("#") for name in line.split()}
    for module in sorted(web):
        if module not in allowed:
            findings.append(f"tools/web_modules.txt: '{module}' is not a module in tools/modules.txt")
            continue
        for dependency in sorted(set(allowed[module]) - web):
            findings.append(f"tools/web_modules.txt: '{module}' builds for the web but its dependency "
                            f"'{dependency}' does not")


def check_providers(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] not in ("modules", "launcher") or len(relative.parts) < 3 or relative.parts[2] != "include":
            continue
        for included in PROVIDER_INCLUDE.findall(path.read_text(errors="replace")):
            findings.append(f"{relative}: includes the provider {included} in a public header")


def check_clusters(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] not in SOURCE_ROOTS or path.suffix not in SOURCE_SUFFIXES:
            continue
        owner = row_of(relative)
        for included in CLUSTER_INCLUDE.findall(path.read_text(errors="replace")):
            if owner not in CLUSTERS[included]:
                findings.append(f"{relative}: includes {included} outside the modules that may declare it")


def check_value_calls(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] not in SOURCE_ROOTS or path.suffix not in SOURCE_SUFFIXES:
            continue
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            if VALUE_CALL.search(line.split("//")[0]):
                findings.append(f"{relative}:{number}: .value() call; test has_value() and dereference instead")


def check_random_device(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] not in SOURCE_ROOTS or path.suffix not in SOURCE_SUFFIXES:
            continue
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            if RANDOM_DEVICE.search(line.split("//")[0]):
                findings.append(f"{relative}:{number}: std::random_device; use base::secureRandomWord instead")


def arguments_at(text, start):
    """The arguments of the call whose bracket opens before `start`."""
    arguments, depth, at = [""], 1, start
    while at < len(text):
        depth += (text[at] in "([{") - (text[at] in ")]}")
        if depth == 0:
            break
        if depth == 1 and text[at] == ",":
            arguments.append("")
        else:
            arguments[-1] += text[at]
        at += 1
    return arguments


def throwing_calls_in(text):
    """The calls of std::filesystem in a source that may throw, each as its
    line and its name. A status asked about is no question to the disk."""
    text = re.sub(r"//[^\n]*", "", text)
    found = [(match.start(), match.group(1)) for match in ENTRY_CALL.finditer(text)]
    for match in PATH_CALL.finditer(text):
        given = arguments_at(text, match.end())
        if len(given) == 1 and not re.search(r"[sS]tatus\w*(\(.*\))?$", given[0], re.DOTALL):
            found.append((match.start(), match.group(1)))
    return [(text.count("\n", 0, at) + 1, name) for at, name in sorted(found)]


def raw_joins_in(text):
    """The lines where a name joined to a folder is resolved by hand, which
    says nothing of a name that is no file of that folder's. A join in a
    statement before the call, or in a helper, is not found."""
    text = re.sub(r"//[^\n]*", "", text)
    return [text.count("\n", 0, match.start()) + 1 for match in RESOLVED.finditer(text)
            if re.search(r"\s/\s", arguments_at(text, match.end())[0])]


def check_filesystem_calls(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if (relative.parts[0] not in ("modules", "hosts") or "tests" in relative.parts
                or path.suffix not in SOURCE_SUFFIXES):
            continue
        if relative.parts[1] != "content":
            for number in raw_joins_in(path.read_text(errors="replace")):
                findings.append(f"{relative}:{number}: a name resolved under a folder by hand; ask content::fileWithin")
        if relative.parts[0] != "modules":
            continue
        for number, called in throwing_calls_in(path.read_text(errors="replace")):
            findings.append(f"{relative}:{number}: {called} without an error code throws, which ends the program")


def libm_call_in(line):
    """The transcendental a line of source calls, if it calls one and does
    not say it only presents what it computes."""
    if PRESENTATION_ONLY in line:
        return None
    # Literals first, so a string that holds `//` (shader text a module
    # writes) is not read as a comment, nor what follows it as code, and a
    # '"' does not open a string.
    blank = LITERAL.sub(lambda literal: literal.group(0)[0] * 2, line)
    found = LIBM_CALL.search(blank.split("//")[0])
    return found.group(1) if found else None


def check_libm_calls(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if (relative.parts[0] != "modules" or len(relative.parts) < 3 or relative.parts[1] not in DETERMINISTIC
                or relative.parts[2] not in ("src", "include") or path.suffix not in SOURCE_SUFFIXES):
            continue
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            called = libm_call_in(line)
            if called is not None:
                findings.append(f"{relative}:{number}: the C library's {called}, whose last bit differs between "
                                "platforms; call rawframe/base/elementary.h, or say `// presentation only`")


def builder_files_in(text):
    """The lines of a CMakeLists.txt that give a module's tests a file by the builder's path."""
    text = CMAKE_COMMENT.sub("", text)
    return [text.count("\n", 0, block.start() + found.start()) + 1
            for block in TEST_DEFINITIONS.finditer(text)
            for found in BUILDER_PATH.finditer(block.group()) if not found.group().endswith(".py")]


def check_test_files(files, findings):
    for path in files:
        if path.name == "CMakeLists.txt" and path.relative_to(ROOT).parts[0] == "modules":
            for number in builder_files_in(path.read_text()):
                findings.append(f"{path.relative_to(ROOT)}:{number}: a test reads its files from "
                                "${RAWFRAME_TEST_FILES}, which a device has too")


def check_bounds_literals(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[:2] != ("modules", "execution") or "tests" in relative.parts or relative == BOUNDS_HEADER:
            continue
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            if BOUNDS_LITERAL.search(line.split("//")[0]):
                findings.append(f"{relative}:{number}: an execution bound spelled outside bounds.h")


def check_sizes(files, findings, notes):
    long = 0
    for path in files:
        if path.suffix not in SOURCE_SUFFIXES or "third_party" in path.parts or "generated" in path.parts:
            continue
        lines = path.read_text(errors="replace").count("\n")
        relative = path.relative_to(ROOT)
        if lines >= FAIL_LINES:
            findings.append(f"{relative}: {lines} lines, the limit is {FAIL_LINES}")
        elif lines >= NEAR_LINES:
            notes.append(f"{relative}: {lines} lines, near the limit of {FAIL_LINES}: move something out before adding")
        elif lines >= REPORT_LINES:
            long += 1
    if long:
        notes.append(f"{long} more files have {REPORT_LINES} lines or more: add no unrelated behavior to them")


def check_launcher(files, allowed, findings):
    launcher = set()
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] == "launcher" and len(relative.parts) > 2 and path.suffix in SOURCE_SUFFIXES:
            launcher.add(row_of(relative))
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] in ("modules", "hosts") and path.suffix in SOURCE_SUFFIXES:
            row = row_of(relative)
            for dependency in sorted(allowed.get(row, set()) & launcher):
                findings.append(f"tools/modules.txt: '{row}' depends on the launcher's '{dependency}', which no "
                                "module or host may")
            if TLS_INCLUDE.search(path.read_text(errors="replace")):
                findings.append(f"{relative}: includes OpenSSL's TLS, which only the launcher may")


# Slang is the one first-party GPU language: a shader's
# source is Slang, and every target language is compiled from it.
OTHER_GPU_SOURCES = {".vert", ".frag", ".comp", ".geom", ".tesc", ".tese", ".glsl", ".hlsl", ".wgsl", ".metal"}


def check_gpu_language(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if relative.parts[0] in ("modules", "hosts") and path.suffix in OTHER_GPU_SOURCES:
            findings.append(f"{relative}: a GPU source not in Slang, the one first-party GPU language")


SURFACES = Path("modules/studio/src/surfaces.h")
SURFACE_KINDS = ["Frame", "Command", "Panel", "DocumentEditor", "ViewportMode", "Overlay", "Play", "Dialog", "Service",
                 "ExternalTool"]
SURFACE = re.compile(r'\{\s*"([^"]*)",\s*SurfaceKind::(\w+),\s*"([^"]*)",\s*"([^"]*)",\s*"([^"]*)"\s*\}')


def check_surfaces(findings):
    text = (ROOT / SURFACES).read_text(errors="replace")
    kinds = re.search(r"enum class SurfaceKind[^{]*\{([^}]*)\}", text)
    if kinds is None or [kind.strip() for kind in kinds.group(1).split(",") if kind.strip()] != SURFACE_KINDS:
        findings.append(f"{SURFACES}: SurfaceKind is not the ten kinds")
    surfaces = SURFACE.findall(text)
    if not surfaces:
        findings.append(f"{SURFACES}: no surfaces read")
    names = [name for name, *_ in surfaces]
    for name in sorted({name for name in names if names.count(name) > 1}):
        findings.append(f"{SURFACES}: '{name}' is in the table twice")
    for name, kind, place, headless, _ in surfaces:
        if not headless.strip():
            findings.append(f"{SURFACES}: '{name}' stands on no headless path")
        if not place.strip():
            findings.append(f"{SURFACES}: '{name}' has no place")
    for kind, place, most in (("Panel", None, 14), ("ViewportMode", None, 8), ("Command", "Toolbar", 10)):
        count = sum(1 for _, each, where, _, _ in surfaces if each == kind and (place is None or where == place))
        if count > most:
            findings.append(f"{SURFACES}: {count} of kind {kind}{' in the ' + place if place else ''}, the budget "
                            f"is {most}")


def check_owner_rules(files, findings):
    for path in files:
        # Vendored code is upstream's own text (docs/operations/dependencies.md).
        if path.relative_to(ROOT).parts[0] == "third_party":
            continue
        try:
            text = path.read_text()
        except (UnicodeDecodeError, IsADirectoryError):
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if EM_DASH in line:
                findings.append(f"{path.relative_to(ROOT)}:{number}: em dash")
    # One record a commit, apart at NUL, which no message can hold: its
    # hash, then its message, so no line of a message is taken for a hash.
    log = subprocess.run(["git", "log", "-z", "--format=%H%n%B"], cwd=ROOT, capture_output=True, text=True)
    for record in filter(None, log.stdout.split("\0")):
        full, _, message = record.lstrip("\n").partition("\n")
        commit = full[:12]
        if full not in ATTRIBUTION_ALLOWED:
            for line in attribution_in(message):
                findings.append(f"commit {commit}: AI attribution in message: {line.strip()}")
        if EM_DASH in message and full not in EM_DASH_ALLOWED:
            findings.append(f"commit {commit}: em dash in message")


def inline_python_in(text):
    """The line and the error of each `python3 -c '...'` program in a shell
    script's text that does not compile."""
    broken = []
    for found in INLINE_PYTHON.finditer(text):
        try:
            compile(QUOTED_QUOTE.sub("'", found.group(1)), "<inline>", "exec")
        except SyntaxError as error:
            broken.append((text.count("\n", 0, found.start()) + 1, error.msg))
    return broken


def run_blocks(text):
    """Each `run: |` block of a workflow's text as the shell is given it:
    the number of its first line and its lines without the block's
    indentation, the first of its lines with text setting it."""
    lines = text.splitlines()
    blocks = []
    at = 0
    while at < len(lines):
        found = RUN_BLOCK.match(lines[at])
        at += 1
        if not found:
            continue
        key = len(found.group(1))
        first = at + 1
        indent = None
        body = []
        while at < len(lines):
            line = lines[at]
            if line.strip():
                width = len(line) - len(line.lstrip(" "))
                # The block ends at the first line no deeper than its key.
                if width <= key:
                    break
                if indent is None:
                    indent = width
            body.append(line[indent:] if line.strip() else "")
            at += 1
        blocks.append((first, "\n".join(body)))
    return blocks


def check_inline_python(files, findings):
    for path in files:
        relative = path.relative_to(ROOT)
        if path.suffix == ".sh" and relative.parts[0] != "third_party":
            scripts = [(1, path.read_text())]
        elif relative.parts[:2] == (".github", "workflows") and path.suffix in {".yml", ".yaml"}:
            scripts = [(first, EXPRESSION.sub("0", block)) for first, block in run_blocks(path.read_text())]
        else:
            continue
        for first, script in scripts:
            for line, error in inline_python_in(script):
                findings.append(f"{relative}:{first + line - 1}: inline Python does not compile: {error}")


def attribution_in(message):
    """The lines of a commit message that attribute it: a trailer in its last
    paragraph, or a line that begins as a tool's footer does."""
    lines = message.splitlines()
    # Git takes a line of blanks for an empty one.
    while lines and not lines[-1].strip():
        lines.pop()
    last = len(lines)
    while last > 0 and lines[last - 1].strip():
        last -= 1
    return [line for at, line in enumerate(lines) if (at >= last and TRAILER.match(line)) or FOOTER.match(line)]


def main():
    files = [path for path in repository_files() if path.is_file()]
    findings, notes = [], []
    modules = read_modules()
    check_boundaries(files, modules, findings)
    check_server_closure(modules, findings)
    check_runtime_closures(modules, findings)
    check_web_closure(modules, findings)
    check_providers(files, findings)
    check_clusters(files, findings)
    check_launcher(files, modules, findings)
    check_gpu_language(files, findings)
    check_value_calls(files, findings)
    check_random_device(files, findings)
    check_filesystem_calls(files, findings)
    check_libm_calls(files, findings)
    check_bounds_literals(files, findings)
    check_test_files(files, findings)
    check_sizes(files, findings, notes)
    check_owner_rules(files, findings)
    check_surfaces(findings)
    check_inline_python(files, findings)
    for note in notes:
        print(f"note: {note}")
    for finding in findings:
        print(f"error: {finding}")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
