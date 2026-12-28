#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# The shader tools this release of Maul RHI pins, and how to tell which
# are installed. tools/mrhi_dxil.py and tools/mrhi_msl.py, which a cook
# outside the tree runs too, refuse a spirv-cross or a DXC other than
# the pin, so that a container cooked with a release's tools was made by
# that release's spirv-cross and DXC; tools/gen_test_shaders.py and
# tools/gen_kernels.py refuse every tool they run that is not its pin.
# `tools/mrhi_container.py --tools` prints the lines below, which a cook
# copies into the stamp it keeps beside its containers, and
# tools/fetch_shader_tools.py fetches the pinned tools.
#
# usage: shader_tools.py, which prints each installed tool's identity
# beside its pin and exits 1 when any differs. Standard library only.

import re
import subprocess
import sys

# Each tool's identity as identities() reads it from the installed tool:
# every tool is the one of the Vulkan SDK release SDK names, whose builds for
# Windows, macOS and Linux make the same bytes. An identity names the
# tool's source, never its build: a spirv-cross its Git revision without
# the time it was built, a DXC its version and commit.
SDK = "1.4.341.1"
# Each host's download of the SDK from LunarG, and the SHA-256 LunarG
# publishes for it (https://sdk.lunarg.com/sdk/sha/SDK/HOST/FILE.txt).
SDK_FILES = {
    "linux": ("vulkansdk-linux-x86_64-1.4.341.1.tar.xz",
              "3bf0f762afb6c79bc6a9d9fb5998745ccff928800a29619b501ed9de7fd9789b"),
    "mac": ("vulkansdk-macos-1.4.341.1.zip",
            "632cbe96c8ed6ed00c6ce25e3a7738c466134f76586e1c51f1419410d7f9042e"),
    "windows": ("vulkansdk-windows-X64-1.4.341.1.exe",
                "bcf2d75aa9556889ab974858666e20b3655b6055a0db704ccb47279ff33b5bfe"),
}
PINNED = {
    "glslang": "glslang 16.2.0",
    "SPIRV-Tools": "SPIRV-Tools v2026.1",
    "spirv-cross": "spirv-cross vulkan-sdk-1.4.341.0",
    "dxc": "libdxcompiler 1.9.0.5180, e3554182",
}
# The commit of the pinned spirv-cross's tag. The SDK's builds for
# Windows and Linux name the tag; its build for macOS names the same
# commit as Git describes it from an earlier tag
# (vulkan-sdk-1.4.335.0-28-ga0fba56c), which reads as the pin.
SPIRV_CROSS_COMMIT = "a0fba56c34a6700f1724bf9b751da5b488a3775c"
# The tools a cook runs through tools/mrhi_dxil.py and tools/mrhi_msl.py.
CROSSING = ("spirv-cross", "dxc")
# DXC's stamp line.
DXC_RELEASE = (f"dxc Vulkan SDK {SDK} ({PINNED['dxc']})",)


def output(*command):
    """What a command prints, or nothing when it is missing or fails."""
    try:
        result = subprocess.run(command, capture_output=True, text=True)
    except OSError:
        return ""
    return result.stdout + result.stderr if result.returncode == 0 else ""


def dxc_identity(dxc="dxc"):
    """The installed DXC as DXC names it, or that it was not found."""
    found = re.search(r"\((\d+)-(\w+)\)\(([\d.]+)\)", output(dxc, "--version"))
    if found is None:
        return "dxc: not found"
    return f"libdxcompiler {found.group(3)}, {found.group(2)}"


def spirv_cross_identity():
    """The installed spirv-cross: the Git revision its build names, without
    the time it was built, the pin when that revision describes the pin's
    commit, or all it answers when it names none."""
    cross = output("spirv-cross", "--revision").strip()
    found = re.fullmatch(r"Git commit: (\S+) Timestamp: \S+", cross)
    if found is not None:
        cross = found.group(1)
    described = re.fullmatch(r"\S+-\d+-g([0-9a-f]{7,40})", cross)
    if described is not None and SPIRV_CROSS_COMMIT.startswith(described.group(1)):
        return PINNED["spirv-cross"]
    return f"spirv-cross {cross}" if cross else "spirv-cross: not found"


def identities(names):
    """The installed tools of the names, as PINNED names them."""
    probes = {
        "glslang": lambda: "glslang " + output("glslangValidator", "--version")
        .split("\n")[0].rsplit(":", 1)[-1].strip(),
        "SPIRV-Tools": lambda: " ".join(output("spirv-link", "--version").split()[:2]),
        "spirv-cross": spirv_cross_identity,
        "dxc": dxc_identity,
    }
    return {name: probes[name]() for name in names}


def unpinned(found, names=None):
    """Each tool of the names (every pinned one by default) whose identity
    in found is not exactly its pin, as a line naming both."""
    return [f"{name}: installed {found.get(name)}, pinned {PINNED[name]}"
            for name in (names or PINNED) if found.get(name) != PINNED[name]]


def refuse_unpinned(program, names):
    """Exits, naming each, when an installed tool of the names is not its
    pin."""
    wrong = unpinned(identities(names), names)
    if wrong:
        sys.exit(f"{program}: the installed tools are not the ones this release of Maul RHI "
                 "pins:\n  " + "\n  ".join(wrong))


def flag_line(flags, free=False):
    """The stamp's line of the flags a DXC compile passes, for a container of
    exact float math or of free."""
    return f"dxc flags {'of free math ' if free else ''}{' '.join(flags)}"


def pin_lines(dxc_flags, free_flags):
    """The lines naming the tools a cook runs through this release's
    scripts, and the flags its DXC compiles pass for exact float math and
    for free, as this repository's stamps write them."""
    return [f"tool {PINNED['spirv-cross']}", *(f"tool {line}" for line in DXC_RELEASE),
            f"tool {flag_line(dxc_flags)}", f"tool {flag_line(free_flags, True)}"]


def main():
    """Prints each installed tool's identity beside its pin; exits 1 when
    any is not its pin."""
    found = identities(PINNED)
    for name, pin in PINNED.items():
        print(f"{name}: installed {found[name]}, pinned {pin}")
    return 1 if unpinned(found) else 0


if __name__ == "__main__":
    sys.exit(main())
