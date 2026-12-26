#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# Fetches the shader tools this release pins (tools/shader_tools.py): the
# Vulkan SDK release's download for this host from LunarG, checked
# against the SHA-256 LunarG publishes for it, which shader_tools.py
# keeps, before anything in it runs.
#
# On Linux it unpacks glslang, SPIRV-Tools' spirv-link, spirv-opt and spirv-val,
# spirv-cross and DXC with libdxcompiler into DIR/bin and DIR/lib. On
# macOS it runs the SDK's installer with its root in DIR/sdk and
# copy_only=1, which installs nothing outside DIR and needs no admin
# rights; the tools land in DIR/sdk/macOS/bin. Either way it then reads
# each tool's identity and refuses any that is not its pin, and prints
# the environment to run them with. On Windows the SDK is an installer
# that sets up the system, so it only downloads and checks it, and says
# how to run it.
#
# usage: fetch_shader_tools.py DIR

import copy
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shader_tools  # noqa: E402

# The tools of the Linux SDK's x86_64/bin and x86_64/lib a generator runs.
LINUX_TOOLS = ("glslang", "glslangValidator", "spirv-link", "spirv-opt", "spirv-val",
               "spirv-cross", "dxc-3.7", "dxc")
LINUX_LIBRARY = "libdxcompiler.so"


def host():
    """This host's name in shader_tools.SDK_FILES, or exits."""
    system = platform.system()
    if system == "Linux" and platform.machine() in ("x86_64", "AMD64"):
        return "linux"
    if system == "Darwin":
        return "mac"
    if system == "Windows":
        return "windows"
    sys.exit(f"fetch_shader_tools: the Vulkan SDK has no tools for {system} {platform.machine()}")


def fetch(name, folder):
    """Downloads the SDK's file for the host into the folder and checks its
    SHA-256; returns its path, or exits and removes it on a mismatch."""
    file, digest = shader_tools.SDK_FILES[name]
    url = f"https://sdk.lunarg.com/sdk/download/{shader_tools.SDK}/{name}/{file}"
    path = os.path.join(folder, file)
    print(f"fetching {url}")
    # LunarG refuses Python's own User-Agent.
    request = urllib.request.Request(url, headers={"User-Agent": "fetch_shader_tools"})
    with urllib.request.urlopen(request) as response, open(path, "wb") as out:
        shutil.copyfileobj(response, out, 1 << 20)
    hasher = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            hasher.update(block)
    if hasher.hexdigest() != digest:
        os.remove(path)
        sys.exit(f"fetch_shader_tools: {file} has SHA-256 {hasher.hexdigest()}, not {digest}; "
                 "removed")
    print(f"{file}: SHA-256 {digest}, as LunarG publishes")
    return path


def unpack_linux(archive, folder):
    """Unpacks the tools and DXC's library, refusing any link that leaves
    the folder."""
    prefix = f"{shader_tools.SDK}/x86_64/"
    wanted = {prefix + "bin/" + tool: os.path.join("bin", tool) for tool in LINUX_TOOLS}
    with tarfile.open(archive, "r:xz") as tar:
        for member in tar:
            name = member.name
            library = (name.startswith(prefix + "lib/" + LINUX_LIBRARY) and
                       "/" not in name[len(prefix + "lib/"):])
            if name not in wanted and not library:
                continue
            target = wanted.get(name) or os.path.join("lib", os.path.basename(name))
            if member.issym():
                if "/" in member.linkname or member.linkname in ("", ".", ".."):
                    sys.exit(f"fetch_shader_tools: {name} links outside its directory")
            elif not member.isfile():
                sys.exit(f"fetch_shader_tools: {name} is neither a file nor a link")
            # A renamed copy: TarInfo.replace is missing before Python
            # 3.12 and its backports (3.9.17, 3.10.12, 3.11.4).
            member = copy.copy(member)
            member.name = target
            if hasattr(tarfile, "data_filter"):
                tar.extract(member, folder, filter="data")
            else:
                tar.extract(member, folder)


def install_mac(archive, folder):
    """Runs the SDK's installer with its root in the folder, copying only."""
    unpacked = os.path.join(folder, "installer")
    with zipfile.ZipFile(archive) as bundle:
        bundle.extractall(unpacked)
    apps = [name for name in os.listdir(unpacked) if name.endswith(".app")]
    if len(apps) != 1:
        sys.exit(f"fetch_shader_tools: the SDK holds {apps}, not one installer")
    program = os.path.join(unpacked, apps[0], "Contents", "MacOS")
    program = os.path.join(program, os.listdir(program)[0])
    os.chmod(program, 0o755)
    subprocess.run([program, "--root", os.path.join(folder, "sdk"), "--accept-licenses",
                    "--default-answer", "--confirm-command", "install", "copy_only=1"],
                   check=True)
    shutil.rmtree(unpacked)


def main(argv):
    if len(argv) != 1:
        print("usage: fetch_shader_tools.py DIR", file=sys.stderr)
        return 2
    folder = os.path.abspath(argv[0])
    os.makedirs(folder, exist_ok=True)
    name = host()
    archive = fetch(name, folder)
    if name == "windows":
        print(f"run {archive} to install the SDK, put its Bin on PATH, and "
              "tools/shader_tools.py tells whether its tools are the pins")
        return 0
    if name == "linux":
        unpack_linux(archive, folder)
        binaries, libraries, variable = (os.path.join(folder, "bin"), os.path.join(folder, "lib"),
                                         "LD_LIBRARY_PATH")
    else:
        install_mac(archive, folder)
        binaries = os.path.join(folder, "sdk", "macOS", "bin")
        libraries, variable = os.path.join(folder, "sdk", "macOS", "lib"), "DYLD_LIBRARY_PATH"
    os.remove(archive)
    os.environ["PATH"] = binaries + os.pathsep + os.environ.get("PATH", "")
    os.environ[variable] = libraries
    shader_tools.refuse_unpinned("fetch_shader_tools", tuple(shader_tools.PINNED))
    print(f"the pinned tools are in {binaries}; run them with\n"
          f"  export PATH={binaries}:$PATH {variable}={libraries}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
