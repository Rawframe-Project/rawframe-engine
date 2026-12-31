#!/usr/bin/env python3
# Builds the engine's shader containers offline, as a cook would: no
# shipped build compiles a shader. Each container's source is
# NAME.slang, Slang being the one first-party GPU language:
# slangc compiles every entry into one SPIR-V module and into WGSL,
# from the one source; the pinned compiler's version is checked, and
# RAWFRAME_SLANGC names it where it is not on the path. spirv-val checks
# the module for Vulkan 1.3, and Maul RHI's container writer
# (third_party/maul-rhi/tools/mrhi_container.py) writes the containers a
# build's driver reads, each with the SPIR-V and each entry in WGSL,
# which the writer asks of every container: NAME.mrsc, for Vulkan and
# WebGPU; NAME.metal.mrsc, with each entry in Metal's language too, crossed
# from the SPIR-V by Maul RHI's mrhi_msl.py through SPIRV-Cross; and
# NAME.d3d12.mrsc, with each entry's DXIL, crossed to HLSL and compiled by
# DXC through its mrhi_dxil.py. They land in the module's
# src/generated, and the build embeds the one its driver reads
# (rawframe_shader_containers in cmake/rawframe.cmake). The check runs none
# of these tools; the containers are committed, and this is run again
# whenever a source changes. spirv-cross and dxc must be on the path.
#
# Each directory of containers has a stamp, containers.stamp: the flags
# its DXC compiles passed, and each container's SHA-256 beside that of the
# sources it was built from, the modules it imports among them, and a
# digest of the cook that made it (toolsDigest). Each line says the last
# for itself, since git joins the lines of two branches that cooked with
# other tools without a conflict. The container format has no place for
# them, and DXIL compiled without -Gis cannot be told apart by its bytes.
# DXC without -Gis marks every float operation fast and folds the math, so
# D3D12 computes other than the source and the other APIs. An interface
# asks for that with "d3d12_math": "free"; for all others this refuses to
# cook, a game's material too, when Maul RHI's mrhi_dxil.py passes no
# -Gis. `--check`, which the check runs and which needs no tool,
# refuses a stamp without -Gis or with other flags than the vendored
# mrhi_dxil.py passes, and a container that is missing, unstamped, not the
# bytes stamped, of another cook than this tree's, or built from sources
# that have changed since. It also refuses a container in a module's
# generated directory that no source gives, and a name a module's CMake
# files embed that this does not make. A move of Maul RHI therefore cooks
# the containers again where it changes the tools, and not where it
# changes the driver alone.
#
# A cook also reads the size of every block its shaders read out of the
# SPIR-V and refuses an interface whose `min_size` is another: WebGPU alone
# takes that number, and refuses the pipeline where it is wrong. It refuses
# one whose `stages` leave out a stage that reads a resource, too.
#
# With `--material`, the three containers of each container linked with a
# material, the scene's and the shadow's, are built linked with the
# material module given in place of the engine's own, and written to the
# directory given, as the cook builds them for a game's material.
#
#
# A toolchain laid out as Studio's package lays one has the programs
# in a `bin` beside `tools`: they are taken first, its Slang compiler before
# the one RAWFRAME_SLANGC names, as the cook takes them.
#
# `--tools` prints each tool a cook runs beside its pin and exits 1 when
# any is not its pin: Slang's compiler, the SPIR-V tools this runs, and the
# spirv-cross and DXC of the Vulkan SDK Maul RHI pins
# (third_party/maul-rhi/tools/shader_tools.py). Studio's package bundles
# those tools only (tools/package_studio.sh). A cook of the engine's own
# containers asks the same first and stops where one is not its pin.
# `--program-scene` writes in the directory given the digest of the scene
# every material's program is linked with, as `--material` writes it beside
# one, and builds nothing: the cook asks it which programs it may keep.
# `--fetch-sdk` installs the Vulkan SDK's of these on Linux and macOS in the
# directory given, by Maul RHI's fetcher. `--fetch-slang` installs the
# pinned Slang compiler for this host in the directory given, for one user,
# from its release archive checked against the SHA-256 kept here, and
# prints the RAWFRAME_SLANGC that names it.
#
# usage: tools/gen_shaders.py
#        tools/gen_shaders.py --material <material.slang> <directory>
#        tools/gen_shaders.py --program-scene <directory>
#        tools/gen_shaders.py --check [root]
#        tools/gen_shaders.py --tools
#        tools/gen_shaders.py --fetch-slang <directory>
#        tools/gen_shaders.py --fetch-sdk <directory>

import ast
import concurrent.futures
import contextlib
import ctypes
import functools
import glob
import hashlib
import importlib.util
import io
import json
import os
import platform
import re
import shutil
import signal
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import tokenize
import urllib.request
import uuid
import zipfile

# Before the first import of ours: no bytecode goes beside this file, into the
# vendored tree, or into a package.
sys.dont_write_bytecode = True

from shader_containers import CONTAINERS, TEST_MATERIALS

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHARED = os.path.join(ROOT, "modules", "render", "shaders")
BIN = os.path.join(ROOT, "bin")
if os.path.isdir(BIN):
    os.environ["PATH"] = BIN + os.pathsep + os.environ.get("PATH", "")
WRITER = os.path.join(ROOT, "third_party", "maul-rhi", "tools", "mrhi_container.py")
METAL = os.path.join(ROOT, "third_party", "maul-rhi", "tools", "mrhi_msl.py")
DXIL = os.path.join(ROOT, "third_party", "maul-rhi", "tools", "mrhi_dxil.py")
# The Slang compiler every container is built with: its exact release, as
# the language is defined by the pinned compiler until it is ratified.
SLANGC = os.environ.get("RAWFRAME_SLANGC", "slangc")
for packaged in (os.path.join(BIN, "slangc"), os.path.join(BIN, "slangc.exe")):
    if os.path.isfile(packaged):
        SLANGC = packaged
SLANG_VERSION = "2026.19"
# Its release archive for each host (platform.system(), platform.machine()),
# and the SHA-256 the release publishes for it. A move of SLANG_VERSION
# moves these with it.
SLANG_FILES = {
    ("Linux", "x86_64"): ("linux-x86_64.tar.gz", "bd6cfc47b7353b2cffa36a866b1584749f76f4b2dbebf6dda26bc3fb40dc3c0e"),
    ("Linux", "aarch64"): ("linux-aarch64.tar.gz", "eeefa4e52ca322cf3c037ee0d273b0ee68f4161fa422eda1bb704126073b69b4"),
    ("Darwin", "x86_64"): ("macos-x86_64.tar.gz", "490b6447e3ea6c8fa9dfc45b1dc227db7cf80a60981c4390ed0fdc8ddbedee11"),
    ("Darwin", "arm64"): ("macos-aarch64.tar.gz", "fa46822c92d81404a7951de3746093985c1e6f520f4b533e2aa3bea576f0f2f0"),
    ("Windows", "AMD64"): ("windows-x86_64.zip", "fc922f214b5d115f663932e59e80e0f6b6cc6fae140979cf307da6459b6f8f33"),
    ("Windows", "ARM64"): ("windows-aarch64.zip", "6ddc5a56d22690d2077f91edea884f88f8ea35cba4d2f717fc84bf1c2ded766f"),
}
# The SPIR-V tools this runs itself, which the Vulkan SDK Maul RHI pins
# ships as its SPIRV-Tools release.
SPIRV_TOOLS = ("spirv-val", "spirv-dis", "spirv-as")
# The containers whose vertex position must be invariant.
INVARIANT = ("scene",)
# Containers whose shading reads its surface through a material:
# the scene declares its material extern and is linked with
# the module that exports it, the blob's for the containers the engine
# ships, beside the module of what a material is, and the scene's also with
# its lighting model, what it gives back of the light from all around, the air
# it is seen through, the ways a place of a light volume is asked, and what
# stands outside a room.
LINKED = {"scene": ("blob_material", "material", "light", "lighting", "lamps", "air", "ways", "outside", "mesh",
                    "painted", "split_sum", "wind", "pcg"),
          "shadow": ("blob_material", "material", "mesh", "painted", "wind", "pcg")}
# Where each of a mesh's two sets of values is handed to a linked container's
# fragment entries, for a material that reads it there.
VALUES_AT = (11, 12)
# And where the scene hands the model's rows, for one whose transform reads them.
ROWS_AT = (8, 9, 10)
# And what the material itself works out once a vertex, evenly and flat.
HANDED_AT = (13, 14)
# The bytes a vertex of each may hand on to its pixels beside its place on the
# target, for a material that asks for none of the above. A phone's GPU and a
# Mac's write all of it to memory and read it back, for every vertex drawn: 60
# bytes fewer were a tenth of a whole picture's time and more. So a new input of
# a pixel is paid for by every model; what a pixel can work out itself, or what
# only some materials read, stays out.
HANDED_MOST = {"scene": 80, "shadow": 32}
# Each linked container's vertex entry and the fragment entries drawn with
# it, whose inputs D3D12 asks be exactly its outputs: a material may leave
# an input unread, which Slang drops from the entry.
DRAWN_WITH = {"scene": ("vs", ("fs", "fsDecaled", "cut", "normal", "cutNormal")), "shadow": ("vsCut", ("cut",))}
# The stamp beside each directory of containers, and the containers a
# source gives: SPIR-V and WGSL, with Metal, with DXIL.
STAMP = "containers.stamp"
SUFFIXES = ("", ".metal", ".d3d12")
# Beside the engine's scene container, and beside a material `--material`
# builds: the digest of the scene's sources a material's program is linked
# with, and of the cook that made it. The renderer draws none linked with
# others than its own.
PROGRAM_SCENE = "program_scene.digest"


def dxcFlags(root):
    """The DXC_FLAGS the vendored mrhi_dxil.py assigns, read from its
    source without running it; None when it assigns no tuple of strings."""
    script = os.path.join(root, "third_party", "maul-rhi", "tools", "mrhi_dxil.py")
    with open(script, encoding="utf-8") as file:
        tree = ast.parse(file.read())
    for node in tree.body:
        if (isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name) and
                node.targets[0].id == "DXC_FLAGS"):
            try:
                flags = ast.literal_eval(node.value)
            except ValueError:
                return None
            if isinstance(flags, tuple) and all(isinstance(flag, str) for flag in flags):
                return flags
            return None
    return None


# Maul RHI's tools that shape no container: they fetch tools and write glue.
SHAPELESS = ("fetch_shader_tools.py", "gen_web_glue.py")


# What `build` reaches that says when a tool runs, and shapes no container.
WHEN = ("JOBS", "RUNNING", "beside")


def codeOf(path):
    """A script's text without its comments and empty lines, whose change makes
    no other container. Not as Python's own tree of it, whose text differs from
    one version of Python to the next."""
    with open(path, encoding="utf-8") as file:
        text = file.read()
    lines = text.split("\n")
    for token in tokenize.generate_tokens(io.StringIO(text).readline):
        if token.type == tokenize.COMMENT:
            row, column = token.start
            lines[row - 1] = lines[row - 1][:column].rstrip()
    return "\n".join(line for line in lines if line.strip())


def cookOf(root):
    """The code of root's gen_shaders.py that shapes a container: `build` and
    every definition it reaches but those of WHEN, with the pinned Slang's
    version. Without its comments, whose change makes no other container."""
    with open(os.path.join(root, "tools", "gen_shaders.py"), encoding="utf-8") as file:
        text = file.read()
    defined = {}
    for node in ast.parse(text).body:
        if isinstance(node, ast.FunctionDef):
            defined[node.name] = node
        elif isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name):
            defined[node.targets[0].id] = node
    reached, left = set(), ["build", "SLANG_VERSION"]
    while left:
        name = left.pop()
        if name in defined and name not in reached and name not in WHEN:
            reached.add(name)
            left += [each.id for each in ast.walk(defined[name]) if isinstance(each, ast.Name)]
    lines = text.splitlines()
    return "\n".join(line for name in sorted(reached)
                     for line in lines[defined[name].lineno - 1:defined[name].end_lineno]
                     if line.strip() and not line.lstrip().startswith("#"))


def toolsDigest(root):
    """One digest of all that shapes a container beside its sources: Maul
    RHI's tools, which hold the pins of DXC and SPIRV-Cross, the options
    they are run with, the Metal versions and the container's format; what
    its writer reads of the contract; and this script's own cook, with
    Slang's pin and options. A comment in any of them is no part of it."""
    folder = os.path.join(root, "third_party", "maul-rhi", "tools")
    whole = hashlib.sha256()
    for path in sorted(glob.glob(os.path.join(folder, "*.py"))):
        if os.path.basename(path) not in SHAPELESS:
            code = codeOf(path)
            whole.update(f"{os.path.basename(path)} {len(code)}\n{code}".encode())
    # The writer says which of the contract's values it reads.
    loaded = importlib.util.spec_from_file_location("mrhi_container", os.path.join(folder, "mrhi_container.py"))
    writer = importlib.util.module_from_spec(loaded)
    loaded.loader.exec_module(writer)
    with open(writer.CONTRACT, encoding="utf-8") as file:
        whole.update(writer.Enums(json.load(file)).canonical())
    whole.update(cookOf(root).encode())
    return whole.hexdigest()


def strictFlags():
    """The vendored DXC flags, when they keep the float math strict."""
    flags = dxcFlags(ROOT)
    if flags is None or "-Gis" not in flags:
        sys.exit(f"{DXIL} compiles DXIL without -Gis: D3D12 would fold the float math the other APIs keep")
    return flags


def containers(root):
    """Each directory of containers and the names of those it holds."""
    held = {}
    for module, name in TEST_MATERIALS:
        directory = os.path.join(root, "modules", module, "tests", "generated")
        held.setdefault(directory, []).extend(f"{name}.{linked}{suffix}.mrsc" for linked in LINKED
                                              for suffix in SUFFIXES)
    for module, name in CONTAINERS:
        directory = os.path.join(root, "modules", module, "src", "generated")
        held.setdefault(directory, []).extend(f"{name}{suffix}.mrsc" for suffix in SUFFIXES)
    return held


def withImports(root, shared, shaders, sources, interfaces):
    """The sources, every module any of them imports, however deep, and those
    of the interfaces that are there."""
    files, left = set(), list(sources)
    while left:
        path = left.pop()
        if path in files:
            continue
        if not os.path.isfile(path):
            sys.exit(f"gen_shaders: {os.path.relpath(path, root)} is built or imported, and is not there")
        files.add(path)
        with open(path, encoding="utf-8") as file:
            text = file.read()
        text = re.sub(r"//[^\n]*|/\*.*?\*/", " ", text, flags=re.S)
        followed = r"\bimport\s+(\w+)\s*;"
        # Any other way to another file would go unseen here, and so into no
        # digest. `build` holds this against what the compiler read.
        unseen = re.search(r"\b(?:import|include|__include|__import|implementing)\b[^\n]*", re.sub(followed, " ", text))
        if unseen:
            sys.exit(f"gen_shaders: {os.path.relpath(path, root)} takes another file by \"{unseen[0].strip()}\"; "
                     "write `import <module>;`")
        left += [moduleOf(shaders, name, shared) for name in re.findall(followed, text)]
    # A container may have no interface of its own.
    return files | {path for path in interfaces if os.path.isfile(path)}


def sourcesOf(root):
    """The files each container is built from, by its directory and its name
    less its suffix: its source, its interface, what it is linked with, and
    every module any of them imports, however deep. Ends at a module that is
    nowhere a build looks: left out, a change of it would pass unseen."""
    shared = os.path.join(root, "modules", "render", "shaders")
    made = {}
    for module, name in CONTAINERS:
        shaders = os.path.join(root, "modules", module, "shaders")
        sources = [moduleOf(shaders, each, shared) for each in (name, *LINKED.get(name, ()))]
        made[(os.path.join(root, "modules", module, "src", "generated"), name)] = withImports(
            root, shared, shaders, sources, [os.path.join(shaders, f"{name}.json")])
    shaders = os.path.join(root, "modules", "render_scene_gpu", "shaders")
    for module, name in TEST_MATERIALS:
        tests = os.path.join(root, "modules", module, "tests")
        given = os.path.join(tests, "materials", name)
        for linked in LINKED:
            # The material stands in place of the engine's own.
            sources = [f"{given}.slang", *(moduleOf(shaders, each, shared) for each in (linked, *LINKED[linked][1:]))]
            made[(os.path.join(tests, "generated"), f"{name}.{linked}")] = withImports(
                root, shared, shaders, sources, [f"{given}.json", os.path.join(shaders, f"{linked}.json")])
    return made


def digestOfSources(root, files):
    """One digest of the files' names and texts, whatever a checkout ends
    their lines with."""
    whole = hashlib.sha256()
    for path in sorted(files):
        with open(path, "rb") as file:
            text = file.read().replace(b"\r\n", b"\n")
        whole.update(f"{os.path.relpath(path, root).replace(os.sep, '/')} {len(text)}\n".encode())
        whole.update(text)
    return whole.hexdigest()


def sourceDigests(root, directory):
    """By container in the directory, the digest of what it is built from."""
    return {f"{name}{suffix}.mrsc": told
            for (held, name), files in sourcesOf(root).items() if held == directory
            for told in (digestOfSources(root, files),) for suffix in SUFFIXES}


def programScene(root):
    """The digest of what every material's program is linked with: each
    linked container's sources but the material's own, its interface, and the
    cook that makes both: a depth tested for equal is no longer so between two
    programs that were compiled or rewritten otherwise. 128 bits, as text."""
    shared = os.path.join(root, "modules", "render", "shaders")
    shaders = os.path.join(root, "modules", "render_scene_gpu", "shaders")
    files = set()
    for linked, modules in LINKED.items():
        files |= withImports(root, shared, shaders,
                             [moduleOf(shaders, each, shared) for each in (linked, *modules[1:])],
                             [os.path.join(shaders, f"{linked}.json")])
    return hashlib.sha256(f"{digestOfSources(root, files)} {toolsDigest(root)}".encode()).hexdigest()[:32]


def writeProgramScene(directory):
    with open(os.path.join(directory, PROGRAM_SCENE), "w", encoding="utf-8", newline="\n") as file:
        file.write(programScene(ROOT) + "\n")


def digest(path):
    with open(path, "rb") as file:
        return hashlib.sha256(file.read()).hexdigest()


def stamp(directory, names, flags):
    lines = [
        "# Written by tools/gen_shaders.py and read by its --check: the flags its DXC",
        "# compiles passed, and each container's SHA-256, then that of its sources,",
        "# then a digest of the cook that made it.",
        f"dxc-flags {' '.join(flags)}",
    ]
    sources = sourceDigests(ROOT, directory)
    tools = toolsDigest(ROOT)
    lines += [f"container {name} {digest(os.path.join(directory, name))} {sources[name]} {tools}"
              for name in sorted(names)]
    with open(os.path.join(directory, STAMP), "w", encoding="utf-8", newline="\n") as file:
        file.write("\n".join(lines) + "\n")


def embeddedNames(root):
    """Each (listing, module, name) a rawframe_shader_containers call names,
    in every CMakeLists.txt and .cmake file under modules/: the command in
    any case, with space before its parenthesis, and NAMES wherever it
    stands among the arguments, as CMake reads it."""
    listings = glob.glob(os.path.join(root, "modules", "**", "CMakeLists.txt"), recursive=True)
    listings += glob.glob(os.path.join(root, "modules", "**", "*.cmake"), recursive=True)
    for listing in sorted(listings):
        module = os.path.relpath(listing, os.path.join(root, "modules")).split(os.sep)[0]
        with open(listing, encoding="utf-8") as file:
            text = re.sub(r"#.*", "", file.read())
        for call in re.finditer(r"\brawframe_shader_containers\s*\(([^)]*)\)", text, re.I):
            words = call.group(1).split()
            at = 0
            while at < len(words):
                if words[at] == "NAMES":
                    at += 1
                    while at < len(words) and words[at] != "TARGET":
                        yield listing, module, words[at]
                        at += 1
                else:
                    at += 2 if words[at] == "TARGET" else 1


def problems(root):
    """What in root's containers no longer matches their stamps; empty
    when every one is current."""
    found = []
    flags = dxcFlags(root)
    tools = toolsDigest(root)
    for directory, names in containers(root).items():
        path = os.path.join(directory, STAMP)
        shown = os.path.relpath(path, root)
        if not os.path.isfile(path):
            found.append(f"{shown}: missing; run tools/gen_shaders.py")
            continue
        with open(path, encoding="utf-8") as file:
            text = file.read()
        cooked = re.search(r"^dxc-flags (.*)$", text, re.M)
        if cooked is None or "-Gis" not in cooked.group(1).split():
            found.append(f"{shown}: its DXIL was compiled without -Gis")
        elif flags is None or cooked.group(1) != " ".join(flags):
            found.append(f"{shown}: its DXIL was compiled with {cooked.group(1)}, the vendored mrhi_dxil.py "
                         f"passes {' '.join(flags) if flags else 'no flags it states'}")
        told = re.findall(r"^container (\S+) ([0-9a-f]{64}) ([0-9a-f]{64})(?: ([0-9a-f]{64}))?$", text, re.M)
        hashes = {name: made for name, made, _, _ in told}
        cookedFrom = {name: sources for name, _, sources, _ in told}
        others = sorted(name for name, _, _, by in told if by != tools)
        if others:
            found.append(f"{shown}: {len(others)} of {len(told)} containers were cooked by other tools than this "
                         f"tree's, {others[0]} the first; run tools/gen_shaders.py")
        current = sourceDigests(root, directory)
        for name in names:
            held = os.path.join(directory, name)
            if not os.path.isfile(held):
                found.append(f"{os.path.relpath(held, root)}: missing")
            elif name not in hashes:
                found.append(f"{os.path.relpath(held, root)}: not in {STAMP}")
            elif hashes[name] != digest(held):
                found.append(f"{os.path.relpath(held, root)}: not the bytes {STAMP} names")
            elif cookedFrom[name] != current[name]:
                found.append(f"{os.path.relpath(held, root)}: its sources have changed since it was cooked; "
                             f"run tools/gen_shaders.py")
        for name in sorted(set(hashes) - set(names)):
            found.append(f"{shown}: names {name}, which no source gives")
    path = os.path.join(root, "modules", "render_scene_gpu", "src", "generated", PROGRAM_SCENE)
    told = None
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as file:
            told = file.read()
    if told != programScene(root) + "\n":
        found.append(f"{os.path.relpath(path, root)}: not the digest of what a material's program is linked with; "
                     f"run tools/gen_shaders.py")
    # A container on disk that no source gives is stamped by nothing; the
    # build would embed it all the same if CMake named it.
    held = containers(root)
    for path in sorted(glob.glob(os.path.join(root, "modules", "*", "*", "generated", "*.mrsc"))):
        if os.path.basename(path) not in held.get(os.path.dirname(path), ()):
            found.append(f"{os.path.relpath(path, root)}: no source gives it, so no stamp vouches for it")
    # What each module's build embeds (rawframe_shader_containers in
    # cmake/rawframe.cmake) is a container this makes.
    made = set(CONTAINERS)
    for listing, module, name in embeddedNames(root):
        if (module, name) not in made:
            found.append(f"{os.path.relpath(listing, root)}: embeds {name}, which tools/gen_shaders.py does not make")
    return found


def check(root):
    found = problems(root)
    for problem in found:
        print(f"gen_shaders --check: {problem}")
    return 1 if found else 0


def workingIn(folder):
    """The folder by a path that every tool can open. On Windows Slang does not
    write its WGSL, nor spirv-val, spirv-dis, spirv-as and spirv-cross read a
    module, where a letter of the path is not ASCII, and the folder for temporary
    files lies under the user's name. The short name Windows keeps for such a
    folder is ASCII."""
    if os.name != "nt" or folder.isascii():
        return folder
    short = ctypes.create_unicode_buffer(1 << 15)
    if not ctypes.windll.kernel32.GetShortPathNameW(folder, short, len(short)) or not short.value.isascii():
        sys.exit(f"gen_shaders: the shader tools cannot work in {ascii(folder)}: its path has letters that are not "
                 "ASCII, and Windows keeps no short names there. Set TMP to a folder without such letters")
    return short.value


def endWithParent():
    """Ends with the cook that started this one, however that ends. Every tool
    runs in a group of its own, a job on Windows and a session elsewhere, which
    is ended whole: what a tool has started ends with it. None starts after that,
    so what runs here leaves by its own way and clears its folders."""
    parent = int(os.environ.get("RAWFRAME_PARENT") or 0)
    if parent == 0:
        return
    ended = threading.Event()
    running = []
    starting = threading.Lock()
    system = job = None
    if os.name == "nt":
        system = ctypes.WinDLL("kernel32")
        system.OpenProcess.restype = system.CreateJobObjectW.restype = ctypes.c_void_p
        job = ctypes.c_void_p(system.CreateJobObjectW(None, None))
        # JOBOBJECT_EXTENDED_LIMIT_INFORMATION, with KILL_ON_JOB_CLOSE alone: the
        # job's members end with this process too, should it be killed itself.
        limits = ctypes.create_string_buffer(144)
        struct.pack_into("<I", limits, 16, 0x2000)
        system.SetInformationJobObject(job, 9, limits, len(limits))

    class Tool(subprocess.Popen):
        def __init__(self, *given, **named):
            if ended.is_set():
                sys.exit("gen_shaders: the cook that asked is no more")
            if job is None:
                named["start_new_session"] = True
            super().__init__(*given, **named)
            if job is not None:
                system.AssignProcessToJobObject(job, ctypes.c_void_p(int(self._handle)))
            with starting:
                running[:] = [each for each in running if each.returncode is None] + [self]

    def watch():
        if job is not None:
            # SYNCHRONIZE, and no end to the wait.
            held = system.OpenProcess(0x00100000, False, parent)
            if held:
                system.WaitForSingleObject(ctypes.c_void_p(held), 0xFFFFFFFF)
        else:
            while os.getppid() == parent:
                time.sleep(0.25)
        ended.set()
        # Again and again: one may have been starting.
        while True:
            if job is not None:
                system.TerminateJobObject(job, 1)
            else:
                for tool in [each for each in running if each.returncode is None]:
                    with contextlib.suppress(ProcessLookupError):
                        os.killpg(tool.pid, signal.SIGKILL)
            time.sleep(0.25)

    # Maul RHI's scripts run tools too.
    subprocess.Popen = Tool
    threading.Thread(target=watch, daemon=True).start()


# How many tools run at once in all, whoever asks for them.
JOBS = max(1, int(os.environ.get("JOBS") or min(8, os.cpu_count() or 1)))
RUNNING = threading.BoundedSemaphore(JOBS)


def run(*command, cwd=None):
    with RUNNING:
        result = subprocess.run(command, capture_output=True, text=True, cwd=cwd)
    if result.returncode != 0:
        sys.exit(f"{command[0]} failed:\n{result.stdout}{result.stderr}")


def signature(dxil, which):
    # A DXIL entry's input or output signature as dxc lists it: each
    # element's name, index, and register.
    listed = subprocess.run(["dxc", "-dumpbin", dxil], capture_output=True, text=True)
    if listed.returncode != 0:
        sys.exit(f"dxc cannot list {dxil}:\n{listed.stderr}")
    heading = f"; {which} signature:"
    if heading not in listed.stdout:
        return []
    rows = []
    for line in listed.stdout.split(heading, 1)[1].splitlines():
        parts = line[1:].split()
        if len(parts) >= 4 and parts[1].isdigit() and parts[3].isdigit():
            rows.append((parts[0], parts[1], parts[3]))
        elif rows and not parts:
            break
    return rows


# What a pixel shader reads from the rasterizer, not from the vertex shader.
RASTERIZED = ("SV_IsFrontFace", "SV_PrimitiveID", "SV_SampleIndex")


def checkDrawnWith(dxil, name, free):
    # D3D12 refuses a pipeline whose pixel shader's inputs are not the
    # first of its vertex shader's outputs, element for element, where
    # Vulkan, Metal, and WebGPU draw it; those it leaves off the end it
    # need not read.
    # The values the rasterizer makes (the face drawn) are no vertex
    # shader's to give, and are left out of the comparison.
    vertex, fragments = DRAWN_WITH[name]
    suffix = ".free.dxil" if free else ".dxil"
    outputs = signature(os.path.join(dxil, f"{vertex}{suffix}"), "Output")
    for fragment in fragments:
        inputs = [row for row in signature(os.path.join(dxil, f"{fragment}{suffix}"), "Input")
                  if row[0] not in RASTERIZED]
        if inputs != outputs[: len(inputs)]:
            sys.exit(f"{name}: {fragment} reads {inputs}, where {vertex} gives {outputs}: D3D12 refuses the pair")


def invariantPosition(spirv, wgsl):
    # Slang 2026.19 cannot say a vertex position is invariant, which the
    # scene's depth prepass and lit pass need to meet exactly: the
    # SPIR-V's position is decorated Invariant, and the WGSL's vertex
    # output marked @invariant, after Slang compiles them.
    listed = subprocess.run(["spirv-dis", "--raw-id", spirv], capture_output=True, text=True)
    if listed.returncode != 0:
        sys.exit(f"spirv-dis failed:\n{listed.stderr}")
    lines = []
    for line in listed.stdout.split("\n"):
        lines.append(line)
        position = re.match(r"\s*OpDecorate (%\d+) BuiltIn Position$", line)
        if position:
            lines.append(f"OpDecorate {position.group(1)} Invariant")
    assembly = spirv + ".spvasm"
    with open(assembly, "w", encoding="utf-8", newline="\n") as file:
        file.write("\n".join(lines))
    run("spirv-as", "--preserve-numeric-ids", "--target-env", "vulkan1.3", assembly, "-o", spirv)
    with open(wgsl, encoding="utf-8") as file:
        source = file.read()
    source, marked = re.subn(r"^(\s*)@builtin\(position\)", r"\1@invariant @builtin(position)", source, flags=re.M)
    if marked == 0:
        sys.exit(f"{wgsl}: no vertex position to mark invariant")
    with open(wgsl, "w", encoding="utf-8", newline="\n") as file:
        file.write(source)


def withoutSource(spirv):
    # Slang names its own source language (11) in OpSource, which SPIR-V
    # parsers older than Slang's language refuse: the Android emulator's
    # host side refused it and fell over. Which language a module
    # came from is debug information no driver needs, so OpSource,
    # OpSourceContinued, and OpSourceExtension are dropped, word for word
    # and nothing else moved.
    with open(spirv, "rb") as file:
        data = file.read()
    words = [int.from_bytes(data[at : at + 4], "little") for at in range(0, len(data), 4)]
    kept = words[:5]
    at = 5
    while at < len(words):
        count = words[at] >> 16
        if count == 0:
            sys.exit(f"{spirv}: an instruction of no words at {at}")
        if words[at] & 0xFFFF not in (2, 3, 4):
            kept.extend(words[at : at + count])
        at += count
    with open(spirv, "wb") as file:
        file.write(b"".join(word.to_bytes(4, "little") for word in kept))


def blockSizes(words):
    """By table and slot, the bytes the shaders read at least of each buffer:
    a block's own size, or a list's up to and with its first element."""
    types, numbers, offsets, strides, columns, tables, slots, blocks = {}, {}, {}, {}, {}, {}, {}, []
    at = 5
    while at < len(words):
        code, count = words[at] & 0xFFFF, words[at] >> 16
        if count == 0:
            sys.exit(f"gen_shaders: an instruction of no words at {at}")
        given = words[at + 1:at + count]
        if code == 71:  # OpDecorate: DescriptorSet, Binding, ArrayStride
            for kind, told in ((34, tables), (33, slots), (6, strides)):
                if given[1] == kind:
                    told[given[0]] = given[2]
        elif code == 72:  # OpMemberDecorate: Offset, MatrixStride
            for kind, told in ((35, offsets), (7, columns)):
                if given[2] == kind:
                    told[(given[0], given[1])] = given[3]
        elif code in (21, 22, 23, 24, 28, 29, 30, 32):  # The types of numbers, vectors, lists, blocks, pointers.
            types[given[0]] = (code, given[1:])
        elif code == 43:  # OpConstant, an array's length
            numbers[given[1]] = given[2]
        elif code == 59 and given[2] in (2, 12):  # OpVariable: Uniform, StorageBuffer
            blocks.append((given[0], given[1], given[2]))
        at += count

    def sized(kind, column=0):
        code, given = types[kind]
        if code in (21, 22):
            return given[0] // 8
        if code == 23:
            return sized(given[0]) * given[1]
        if code == 24:
            return column * given[1]
        if code == 28:
            return strides[kind] * numbers[given[1]]
        if code == 29:
            return strides[kind]
        return max(offsets[(kind, member)] + sized(each, columns.get((kind, member), 0))
                   for member, each in enumerate(given))

    made = {}
    for pointer, variable, storage in blocks:
        block = types[pointer][1][1]
        if types[block][0] == 30 and variable in tables:
            size = sized(block)
            # A uniform block is as long as its next would begin.
            size = (size + 15) // 16 * 16 if storage == 2 else size
            where = (tables[variable], slots[variable])
            made[where] = max(made.get(where, 0), size)
    return made


def handedOn(words):
    """By vertex entry, the bytes it hands on to a pixel: all its outputs that
    lie at a location, so its place on the target is none of them."""
    entries, types, places, given_on = [], {}, set(), {}
    at = 5
    while at < len(words):
        code, count = words[at] & 0xFFFF, words[at] >> 16
        if count == 0:
            sys.exit(f"gen_shaders: an instruction of no words at {at}")
        given = words[at + 1:at + count]
        if code == 15 and given[0] == 0:  # OpEntryPoint, a vertex's: its name, then what it reads and writes
            text = b"".join(struct.pack("<I", word) for word in given[2:])
            name = text.split(b"\0", 1)[0]
            entries.append((name.decode(), given[2 + len(name) // 4 + 1:]))
        elif code == 71 and given[1] == 30:  # OpDecorate: Location
            places.add(given[0])
        elif code in (21, 22, 23, 32):  # The types of numbers, vectors, pointers.
            types[given[0]] = (code, given[1:])
        elif code == 59 and given[2] == 3:  # OpVariable: Output
            given_on[given[1]] = types[given[0]][1][1]
        at += count

    def sized(kind):
        code, given = types[kind]
        return sized(given[0]) * given[1] if code == 23 else given[0] // 8

    return {name: sum(sized(given_on[each]) for each in used if each in given_on and each in places)
            for name, used in entries}


def handedProblems(handed, most):
    return [f"{entry} hands {size} bytes a vertex on to its pixels, and {most} are allowed (HANDED_MOST)"
            for entry, size in handed.items() if size > most]


def blockProblems(sizes, bindings):
    """What the told smallest sizes have wrong: WebGPU refuses a pipeline
    whose layout promises less than its shaders read, and a bound block
    shorter than its layout promises; no other API looks."""
    found = []
    for each in bindings:
        reads = sizes.get((each["table"], each["slot"]))
        if reads is None or "min_size" not in each:
            continue
        tells = each["min_size"]
        if tells < reads or (each["kind"] == "uniform_buffer" and tells != reads):
            found.append(f"table {each['table']}, slot {each['slot']}: min_size is {tells}, "
                         f"and the shaders read {reads} bytes")
    return found


def stagesReading(words):
    """By table and slot, the stages whose entries reach each resource: an
    entry of SPIR-V 1.4 and later names every one it does."""
    if words[1] < 0x10400:
        sys.exit("gen_shaders: SPIR-V before 1.4 does not say what an entry reaches")
    tables, slots, entries = {}, {}, []
    at = 5
    while at < len(words):
        code, count = words[at] & 0xFFFF, words[at] >> 16
        if count == 0:
            sys.exit(f"gen_shaders: an instruction of no words at {at}")
        given = words[at + 1:at + count]
        if code == 15:  # OpEntryPoint: its model, its function, its name to a zero byte, what it reaches.
            name = 2
            while given[name] >> 24:
                name += 1
            entries.append(({0: "vertex", 4: "fragment", 5: "compute"}[given[0]], given[name + 1:]))
        elif code == 71 and given[1] in (33, 34):  # OpDecorate: Binding, DescriptorSet
            (slots if given[1] == 33 else tables)[given[0]] = given[2]
        at += count
    made = {}
    for stage, reached in entries:
        for each in reached:
            if each in tables:
                made.setdefault((tables[each], slots[each]), set()).add(stage)
    return made


def stageProblems(reading, bindings):
    """What the told stages leave out: Metal binds a resource to the stages
    told alone, so another reads whatever lies there, without an error."""
    return [f"table {each['table']}, slot {each['slot']}: the {stage} stage reads it, and stages does not say so"
            for each in bindings
            for stage in sorted(reading.get((each["table"], each["slot"]), set()) - set(each["stages"]))]


def slangVersion():
    """The version SLANGC names, or nothing when it is missing or fails."""
    try:
        result = subprocess.run([SLANGC, "-version"], capture_output=True, text=True)
    except OSError:
        return ""
    return (result.stdout + result.stderr).strip() if result.returncode == 0 else ""


def checkSlang():
    version = slangVersion()
    if version != SLANG_VERSION:
        sys.exit(f"{SLANGC} is {version or 'missing'}; the containers are built with Slang {SLANG_VERSION}")


def tools():
    """What says of each tool a cook runs which is installed and which is
    pinned, and whether all are their pins."""
    sys.path.insert(0, os.path.dirname(WRITER))
    import shader_tools

    found = shader_tools.identities(shader_tools.CROSSING)
    lines = [(name, found[name], shader_tools.PINNED[name]) for name in shader_tools.CROSSING]
    # Maul RHI decides whether its own tools match their pins, as its
    # cooks will.
    pinned = not shader_tools.unpinned(found, shader_tools.CROSSING)
    own = [(tool, " ".join(shader_tools.output(tool, "--version").split()[:2]) or "not found",
            shader_tools.PINNED["SPIRV-Tools"]) for tool in SPIRV_TOOLS]
    own.append(("slangc", slangVersion() or "not found", SLANG_VERSION))
    told = "\n".join(f"{name}: installed {identity}, pinned {pin}" for name, identity, pin in lines + own)
    return told, pinned and all(identity == pin for _, identity, pin in own)


def fetchSdk(folder):
    """Installs the pinned Vulkan SDK's tools in the folder by Maul RHI's
    fetcher, with the SPIR-V tools this runs beside its own: on Linux it
    unpacks no more than it is told."""
    sys.path.insert(0, os.path.dirname(WRITER))
    import fetch_shader_tools

    fetch_shader_tools.LINUX_TOOLS = tuple(dict.fromkeys(fetch_shader_tools.LINUX_TOOLS + SPIRV_TOOLS))
    return fetch_shader_tools.main([folder])


def fetchSlang(folder):
    """Installs the pinned Slang compiler for this host in the folder and
    nothing outside it, its archive checked before anything in it is
    unpacked; prints the RAWFRAME_SLANGC that names it."""
    global SLANGC
    host = (platform.system(), platform.machine())
    if host not in SLANG_FILES:
        sys.exit(f"Slang {SLANG_VERSION} has no release for {host[0]} {host[1]}")
    suffix, digest = SLANG_FILES[host]
    name = f"slang-{SLANG_VERSION}-{suffix}"
    url = f"https://github.com/shader-slang/slang/releases/download/v{SLANG_VERSION}/{name}"
    os.makedirs(folder, exist_ok=True)
    archive = os.path.join(folder, name)
    print(f"fetching {url}")
    with urllib.request.urlopen(url) as response, open(archive, "wb") as out:
        shutil.copyfileobj(response, out, 1 << 20)
    hasher = hashlib.sha256()
    with open(archive, "rb") as file:
        for block in iter(lambda: file.read(1 << 20), b""):
            hasher.update(block)
    if hasher.hexdigest() != digest:
        os.remove(archive)
        sys.exit(f"{name} has SHA-256 {hasher.hexdigest()}, not {digest}; removed")
    if name.endswith(".zip"):
        with zipfile.ZipFile(archive) as bundle:
            bundle.extractall(folder)
    else:
        with tarfile.open(archive, "r:gz") as bundle:
            if hasattr(tarfile, "data_filter"):
                bundle.extractall(folder, filter="data")
            else:
                bundle.extractall(folder)
    os.remove(archive)
    SLANGC = os.path.join(folder, "bin", "slangc.exe" if host[0] == "Windows" else "slangc")
    checkSlang()
    print(f"RAWFRAME_SLANGC={SLANGC}")


def ownOf(material):
    """What a material says of itself, in a JSON array beside its source: the
    slots it declares; as {"values": 0} and {"values": 1}, which of a mesh's
    two sets of values it reads where it is evaluated; as {"rows": true},
    that it reads its model's rows there; as {"handed": 0, "numbers": 3},
    how many numbers it works out in the vertex stage for its pixels, evenly
    between the vertices, and with 1 for 0 flat; and, as {"behind": true}, that
    its thickness reaches what lies behind it."""
    own = os.path.splitext(material)[0] + ".json" if material is not None else ""
    given = []
    if os.path.exists(own):
        with open(own, encoding="utf-8") as file:
            given = json.load(file)
    slots = [each for each in given if "slot" in each]
    values = [each["values"] for each in given if "values" in each]
    rows = any(each.get("rows", False) for each in given)
    worked = {each["handed"]: each["numbers"] for each in given if "handed" in each}
    return slots, values, rows, worked, any(each.get("behind", False) for each in given)


def reflectionOf(work, shaders, name, material):
    """The file that tells a container's interface: `name`'s own, or, where
    the material says something of itself, a copy with it: each of its slots
    in place of the engine's of that table and slot, or added to them, and
    each set of values, the model's rows and what it works out at the vertices,
    where it reads them, among what the vertex entries hand on."""
    told = os.path.join(shaders, f"{name}.json")
    given, values, rows, worked, _ = ownOf(material)
    handed = [(VALUES_AT[each], 4) for each in values] + [(HANDED_AT[way], size) for way, size in worked.items()]
    if rows and name == "scene":
        handed = [*((each, 4) for each in ROWS_AT), *handed]
    if not given and not handed:
        return told
    with open(told, encoding="utf-8") as file:
        interface = json.load(file)
    taken = {(each["table"], each["slot"]) for each in given}
    interface["bindings"] = [each for each in interface["bindings"]
                             if (each["table"], each["slot"]) not in taken] + given
    for entry in interface["entries"]:
        # The solid casters' entry hands nothing on.
        if entry["variables"]:
            entry["variables"] += [{"location": at, "type": "float32", "components": size} for at, size in handed]
    made = os.path.join(work, f"{name}.own.json")
    with open(made, "w", encoding="utf-8", newline="\n") as file:
        json.dump(interface, file)
    return made


def moduleOf(shaders, name, shared=SHARED):
    """A Slang module's source: beside the container's, or the render module's, which every rendering module shares."""
    beside, other = (os.path.join(directory, f"{name}.slang") for directory in (shaders, shared))
    if shaders != shared and os.path.exists(beside) and os.path.exists(other):
        sys.exit(f"gen_shaders: {name}.slang is in {shaders} and in {shared}: which one an import means is not said")
    return beside if os.path.exists(beside) else other


def readAlone(listed, known):
    """Ends the cook where Slang read a file that is not among those known,
    by the list of what it read (`-depfile`): the walk that the digests stand
    on missed it."""
    with open(listed, encoding="utf-8") as file:
        told = file.read().split(": ", 1)[1]
    def same(path):
        return os.path.normcase(os.path.realpath(path))
    known = {same(path) for path in known}
    # As a make rule spells them: a backslash before a space, a colon, and a
    # backslash.
    for path in (re.sub(r"\\(.)", r"\1", each) for each in re.findall(r"(?:\\.|[^\\\s])+", told)):
        if same(path) not in known:
            sys.exit(f"gen_shaders: Slang read {path}, which no digest of the sources holds")


def beside(*steps):
    """What each step gives, in their order: steps that do not hang on one
    another, begun together. The first that fails ends the cook once all have
    ended."""
    with concurrent.futures.ThreadPoolExecutor(len(steps)) as pool:
        return [each.result() for each in [pool.submit(step) for step in steps]]


def build(work, shaders, name, material=None):
    linked = os.path.join(work, f"{name}.spv")
    source = os.path.join(shaders, f"{name}.slang")
    # Entries of one container may read one slot as different records (a
    # particle's emitter, a ribbon's range): a pipeline holds only its own
    # entries, so Slang's overlap warning (39001) is no fault. A source
    # imports the modules beside it (screen.slang), and those every
    # rendering module shares, the render module's (air.slang, light.slang).
    # The sets of values handed to the fragment entries, one bit each, the
    # model's rows, and the way through a volume to what lies behind it: only what
    # the material asks for, so no other pays for it.
    _, values, rows, worked, behind = ownOf(material)
    carried = sum(1 << each for each in values)
    quiet = ("-warnings-disable", "39001", "-I", shaders, "-I", SHARED, f"-DRAWFRAME_VALUES={carried}",
             f"-DRAWFRAME_ROWS={int(rows)}", f"-DRAWFRAME_BEHIND={int(behind)}")
    # What it works out at the vertices: how many numbers, their type, and their
    # part of a vector of four.
    for way, size in (("EVEN", worked.get(0, 0)), ("FLAT", worked.get(1, 0))):
        quiet += (f"-DRAWFRAME_{way}={size}", f"-DRAWFRAME_{way}_AS=float{size if size > 1 else ''}",
                  f"-DRAWFRAME_{way}_OF={'xyzw'[:size]}")
    inputs = (source,)
    listed = os.path.join(work, f"{name}.dep")
    if name in LINKED:
        # Each module compiled alone, then linked: two sources on one
        # command line would be one module, where the extern and the
        # export collide. The entries follow the module that holds them,
        # and the link runs beside the modules, where alone Slang finds
        # the ones they import.
        # A material given in place of the first linked module, the
        # engine's own: a game's, generated or written by hand.
        sources = [moduleOf(shaders, module) for module in (name, *LINKED[name])]
        if material is not None:
            sources[1] = material
        known = withImports(ROOT, SHARED, shaders, sources, [])

        def module(each):
            compiled = os.path.splitext(os.path.join(work, os.path.basename(each)))[0] + ".slang-module"
            run(SLANGC, each, *quiet, "-o", compiled, "-depfile", compiled + ".dep")
            readAlone(compiled + ".dep", known)
            return os.path.basename(compiled)

        modules = beside(*(functools.partial(module, each) for each in sources))
        with open(os.path.join(shaders, f"{name}.json"), encoding="utf-8") as told:
            entries = json.load(told)["entries"]
        named = [part for entry in entries for part in ("-entry", entry["name"], "-stage", entry["stage"])]
        inputs = (modules[0], *named, *modules[1:])
    wgsl = os.path.join(work, f"{name}.wgsl")
    beside(lambda: run(SLANGC, *inputs, *quiet, "-target", "spirv", "-profile", "spirv_1_6", "-fvk-use-entrypoint-name",
                       "-o", linked, *(() if name in LINKED else ("-depfile", listed)), cwd=work),
           lambda: run(SLANGC, *inputs, *quiet, "-target", "wgsl", "-o", wgsl, cwd=work))
    if name not in LINKED:
        readAlone(listed, withImports(ROOT, SHARED, shaders, [source], []))
    # Slang ends the WGSL's lines as its host does: written again with
    # LF alone, a cook on Windows makes the bytes a cook elsewhere makes.
    with open(wgsl, encoding="utf-8") as file:
        source = file.read()
    with open(wgsl, "w", encoding="utf-8", newline="\n") as file:
        file.write(source)
    if name in INVARIANT:
        invariantPosition(linked, wgsl)
    withoutSource(linked)
    run("spirv-val", "--target-env", "vulkan1.3", linked)
    reflection = reflectionOf(work, shaders, name, material)
    with open(linked, "rb") as file:
        data = file.read()
    with open(reflection, encoding="utf-8") as file:
        told = json.load(file)
    bindings = told.get("bindings", [])
    words = [word for word, in struct.iter_unpack("<I", data)]
    wrong = blockProblems(blockSizes(words), bindings) + stageProblems(stagesReading(words), bindings)
    if wrong:
        sys.exit("\n".join(f"gen_shaders: {name}.json: {each}" for each in wrong))
    if name in HANDED_MOST:
        handed = handedOn(words)
        asked = 16 * (len(values) + (len(ROWS_AT) if rows and name == "scene" else 0)) + 4 * sum(worked.values())
        too_much = handedProblems(handed, HANDED_MOST[name] + asked)
        if too_much:
            sys.exit("\n".join(f"gen_shaders: {name}.slang: {each}" for each in too_much))
        if material is None:
            print(f"{name}: a vertex hands on {max(handed.values())} bytes")
    metal = os.path.join(work, f"{name}_metal")
    dxil = os.path.join(work, f"{name}_dxil")

    # -B, here and below: Maul RHI's tools import its container writer, and
    # no bytecode cache is written into the vendored tree. Every container
    # carries WGSL, which Maul RHI's writer asks of one using no heap, beside
    # what its own driver reads.
    def written(suffix, *options):
        container = os.path.join(work, f"{name}{suffix}.mrsc")
        run(sys.executable, "-B", WRITER, *options, linked, wgsl, reflection, container)
        with open(container, "rb") as file:
            return suffix, file.read()

    def forMetal():
        run(sys.executable, "-B", METAL, linked, reflection, metal)
        return written(".metal", "--msl", metal)

    def forDirect3D():
        run(sys.executable, "-B", DXIL, linked, reflection, dxil)
        if name in DRAWN_WITH:
            checkDrawnWith(dxil, name, told.get("d3d12_math") == "free")
        return written(".d3d12", "--dxil", dxil)

    return dict(beside(lambda: written(""), forMetal, forDirect3D))


def sideBySide(asked):
    """The name and what `build` makes of each (shaders, name, material) asked
    for, in their order, as many at once as tools may run. Each has a
    folder of its own, since two may compile modules of the same names. The
    first that fails ends the cook, and none begins after it."""
    def built(each):
        with tempfile.TemporaryDirectory() as work:
            return each[1], build(work, *each)

    with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
        yield from pool.map(built, asked)


def driveOf(path):
    """The Windows drive or network share a path lies on; the same for all elsewhere."""
    return os.path.splitdrive(os.path.realpath(path))[0].lower()


def folderBeside(slangc):
    """A new folder on the compiler's drive, and none where nothing there may be
    written. Never in the compiler's own folder, which it searches first. Made
    by itself: `tempfile` tries a folder it may not write to again and again on
    Windows."""
    for place in (tempfile.gettempdir(), os.path.expanduser("~"), os.path.dirname(os.path.dirname(slangc))):
        folder = os.path.join(place, f"rawframe-shaders-{uuid.uuid4().hex}")
        if driveOf(place) == driveOf(slangc):
            try:
                os.mkdir(folder)
                return folder
            except OSError:
                pass
    return None


def besideSlang(slangc, material, into):
    """`--material` where this tree lies on another drive than the Slang
    compiler: done by a copy of it on the compiler's. Of a source on another
    drive it writes the whole path into the compiled module, and the link then
    looks for what that imports beside the source and not beside the module,
    where it is compiled. The material alone may lie anywhere: nothing imports
    it."""
    work = folderBeside(slangc)
    if work is None:
        sys.exit(f"gen_shaders: {slangc} lies on another drive than {ROOT}, and there is no folder to work in there: "
                 "set TMP to one")
    try:
        # What Studio's package lays out for the same (tools/package_studio.sh).
        for part in ("tools", "third_party/maul-rhi/tools", "third_party/maul-rhi/contract", "modules/render/shaders",
                     "modules/render_scene_gpu/shaders"):
            shutil.copytree(os.path.join(ROOT, part), os.path.join(work, part))
        ended = subprocess.run([sys.executable, "-B", os.path.join(work, "tools", "gen_shaders.py"), "--material",
                                material, os.path.abspath(into)], capture_output=True, text=True,
                               env=os.environ | {"RAWFRAME_SLANGC": slangc, "RAWFRAME_PARENT": ""})
        # What it says of a file is said of the one that was copied.
        for told, to in ((ended.stdout, sys.stdout), (ended.stderr, sys.stderr)):
            to.write(told.replace(work, ROOT).replace(work.replace(os.sep, "/"), ROOT))
        return ended.returncode
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main():
    if len(sys.argv) in (2, 3) and sys.argv[1] == "--check":
        sys.exit(check(os.path.abspath(sys.argv[2]) if len(sys.argv) == 3 else ROOT))
    if sys.argv[1:] == ["--tools"]:
        told, pinned = tools()
        print(told)
        sys.exit(0 if pinned else 1)
    if len(sys.argv) == 3 and sys.argv[1] == "--fetch-slang":
        fetchSlang(os.path.abspath(sys.argv[2]))
        return
    if len(sys.argv) == 3 and sys.argv[1] == "--fetch-sdk":
        sys.exit(fetchSdk(os.path.abspath(sys.argv[2])))
    if len(sys.argv) == 3 and sys.argv[1] == "--program-scene":
        writeProgramScene(sys.argv[2])
        return
    endWithParent()
    flags = strictFlags()
    checkSlang()
    # `--material <source> <directory>`: each linked container built with
    # that material, written to the directory, as the cook asks for a
    # material the blob cannot fold. A JSON array beside the source, of its
    # name, tells the slots of the material's own table, and those of the
    # engine's it reads another way.
    if len(sys.argv) == 4 and sys.argv[1] == "--material":
        # A cook clears the directory it gave, so whatever is left at work in
        # there goes with it, however this and its tools ended.
        if os.environ.get("RAWFRAME_PARENT"):
            tempfile.tempdir = workingIn(os.path.abspath(sys.argv[3]))
            os.environ.update(dict.fromkeys(("TMPDIR", "TEMP", "TMP"), tempfile.tempdir))
        slangc = os.path.abspath(shutil.which(SLANGC) or SLANGC)
        if driveOf(ROOT) != driveOf(slangc):
            sys.exit(besideSlang(slangc, os.path.abspath(sys.argv[2]), sys.argv[3]))
        shaders = os.path.join(ROOT, "modules", "render_scene_gpu", "shaders")
        for name, made in sideBySide([(shaders, name, os.path.abspath(sys.argv[2])) for name in LINKED]):
            for suffix, data in made.items():
                with open(os.path.join(sys.argv[3], f"{name}{suffix}.mrsc"), "wb") as file:
                    file.write(data)
        writeProgramScene(sys.argv[3])
        return
    # DXC's build for the Mac declares a program's local arrays in another
    # order than the one for Linux and Windows, of the same version: the same
    # program in other bytes. So the Mac cooks the engine's containers for
    # trying alone: `--try` leaves the stamps, and the check refuses them.
    trying = sys.argv[1:] == ["--try"]
    if sys.platform == "darwin" and not trying:
        sys.exit("the engine's containers are cooked on Linux or Windows, since the Mac's DXC writes other bytes; "
                 "`--try` cooks them here without their stamps")
    # The engine's own containers, committed with a stamp that says the
    # pinned tools made them: spirv-dis and spirv-as write a part of the
    # scene's too. A game's material takes a distribution's.
    told, pinned = tools()
    if not pinned:
        sys.exit(f"the engine's containers are cooked by the pinned tools alone:\n{told}")
    asked, places = [], []
    for module, name in TEST_MATERIALS:
        tests = os.path.join(ROOT, "modules", module, "tests")
        shaders = os.path.join(ROOT, "modules", "render_scene_gpu", "shaders")
        for linked in LINKED:
            asked.append((shaders, linked, os.path.join(tests, "materials", f"{name}.slang")))
            places.append(os.path.join(tests, "generated", f"{name}.{linked}"))
    for module, name in CONTAINERS:
        asked.append((os.path.join(ROOT, "modules", module, "shaders"), name, None))
        places.append(os.path.join(ROOT, "modules", module, "src", "generated", name))
    for place, (_, made) in zip(places, sideBySide(asked)):
        os.makedirs(os.path.dirname(place), exist_ok=True)
        for suffix, data in made.items():
            with open(f"{place}{suffix}.mrsc", "wb") as file:
                file.write(data)
            print(f"{place}{suffix}.mrsc: {len(data)} bytes", flush=True)
    if not trying:
        for directory, names in containers(ROOT).items():
            stamp(directory, names, flags)
    writeProgramScene(os.path.join(ROOT, "modules", "render_scene_gpu", "src", "generated"))


if __name__ == "__main__":
    main()
