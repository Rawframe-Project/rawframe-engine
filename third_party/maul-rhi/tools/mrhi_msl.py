#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# Makes each entry's Metal Shading Language for tools/mrhi_container.py --msl,
# offline, with SPIRV-Cross: it rewrites a copy of the SPIR-V so that every
# binding's descriptor set is 0 and its binding number is the index the
# container's Metal map gives it (docs/user/shader-container-format.md), then
# crosses each entry alone to DIR/NAME.metal with SPIRV-Cross's
# --msl-decoration-binding, which takes those numbers as the MSL indices. The root
# block, which has no binding, takes buffer 0. The MSL is made for macOS at
# MSL_VERSION. An entry reading the view index runs under vertex amplification:
# SPIRV-Cross writes its view index as the constant line VIEW_INDEX, which becomes
# a parameter, the amplification id in a vertex entry and the render target array
# index, its view's layer, in a fragment one.
#
# An entry reading the heaps is crossed to MSL HEAP_MSL_VERSION with argument
# buffers at tier 2, whose entries are 8 bytes each, a texture's resource id
# or a buffer's address, so that one index reaches any kind. Each heap is a
# device argument buffer of a set of its own: SPIRV-Cross reads every binding
# of a set from that set's base, so the sampler heap, binding 1 of the heap
# set, would read the resource heap's entries. SPIRV-Cross binds an argument
# buffer at its set's index and numbers the root block and the buffer sizes
# itself after its eight sets, so the script then gives each of those
# parameters its index in the map: the heaps theirs, the root block 0 and the
# buffer sizes the first index after the heaps. Loads a loop would read too
# late are copied before crossing (tools/spirv_loads.py). spirv-cross must be
# on the path, the one this release pins (tools/shader_tools.py), or the
# script refuses to run.
#
# Every entry's MSL opens with FP_CONTRACT. Metal's compiler otherwise fuses
# a * b + c into one rounding, under MTLMathModeSafe too, so Metal would
# compute something other than the other APIs; the pragma keeps each
# operation's rounding, as -Gis does for DXC (tools/mrhi_dxil.py), and the
# stamp check (tools/shader_stamp.py) refuses a container whose MSL lacks it.
#
# usage: mrhi_msl.py SPIRV REFLECTION DIR

import importlib.util
import json
import os
import re
import struct
import subprocess
import sys
import tempfile

MSL_VERSION = "20300"
# What opens every entry's MSL: no contraction of multiplies and adds.
FP_CONTRACT = "#pragma clang fp contract(off)\n"
HEAP_MSL_VERSION = "30000"
# The sets the heaps are crossed from, and SPIRV-Cross's names for their
# argument buffers and the buffer sizes.
RESOURCE_SET = 6
SAMPLER_SET = 7
SET_NAME = "spvDescriptorSet{}"
SIZES_NAME = "spvBufferSizeConstants"
# SPIR-V: OpName, OpVariable and the push constant storage class.
OP_NAME = 5
OP_VARIABLE = 59
STORAGE_PUSH_CONSTANT = 9
STAGES = {"vertex": "vert", "fragment": "frag", "compute": "comp"}
# SPIRV-Cross's view index without its multiview option, and what each
# stage reads it from under vertex amplification.
VIEW_INDEX = "    const uint gl_ViewIndex = 0;\n"
VIEW_SOURCES = {"vertex": "uint gl_ViewIndex [[amplification_id]]",
                "fragment": "uint gl_ViewIndex [[render_target_array_index]]"}


def read_view_index(writer, text, entry):
    """The MSL of an entry reading the view index, its constant replaced
    by its stage's parameter."""
    writer.need(text.count(VIEW_INDEX) == 1,
                f"{entry['name']}: no single view index line in SPIRV-Cross's MSL")
    text = text.replace(VIEW_INDEX, "")
    keyword = "vertex " if entry["stage"] == "vertex" else "fragment "
    lines = text.split("\n")
    heads = [i for i, line in enumerate(lines) if line.startswith(keyword) and "(" in line]
    writer.need(len(heads) == 1, f"{entry['name']}: no single {keyword.strip()} function")
    head = lines[heads[0]]
    at = head.index("(") + 1
    source = VIEW_SOURCES[entry["stage"]]
    lines[heads[0]] = head[:at] + source + ("" if head[at] == ")" else ", ") + head[at:]
    return "\n".join(lines)


def load_writer():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mrhi_container.py")
    spec = importlib.util.spec_from_file_location("mrhi_container", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def remap(writer, code, bindings):
    """The SPIR-V with each binding's set 0 and its Metal index as its
    binding number, each heap at binding 0 of its own set, and the root
    block's name."""
    indices = writer.metal_indices(bindings)
    places = {(b["table"], b["slot"]): (0, i) for b, i in zip(bindings, indices)}
    places[(writer.HEAP_SET, writer.RESOURCE_HEAP)] = (RESOURCE_SET, 0)
    places[(writer.HEAP_SET, writer.SAMPLER_HEAP)] = (SAMPLER_SET, 0)
    writer.need(len(code) >= 20 and len(code) % 4 == 0, "SPIR-V: not a whole module")
    words = list(struct.unpack(f"<{len(code) // 4}I", code))
    writer.need(words[0] == writer.SPIRV_MAGIC, "SPIR-V: not little-endian SPIR-V")
    decorations = {}
    names = {}
    root = None
    at = 5
    while at < len(words):
        count = words[at] >> 16
        writer.need(count > 0 and at + count <= len(words), "SPIR-V: a damaged instruction")
        opcode = words[at] & 0xFFFF
        if opcode == writer.OP_DECORATE and count >= 4:
            target, decoration = words[at + 1], words[at + 2]
            if decoration in (writer.DECORATION_SET, writer.DECORATION_BINDING):
                decorations.setdefault(target, {})[decoration] = at + 3
        elif opcode == OP_NAME and count >= 3:
            text = struct.pack(f"<{count - 2}I", *words[at + 2:at + count])
            names[words[at + 1]] = text.split(b"\0", 1)[0].decode("utf-8", "replace")
        elif opcode == OP_VARIABLE and count >= 4 and words[at + 3] == STORAGE_PUSH_CONSTANT:
            root = words[at + 2]
        at += count
    for target, found in decorations.items():
        set_at = found.get(writer.DECORATION_SET)
        slot_at = found.get(writer.DECORATION_BINDING)
        key = (words[set_at] if set_at is not None else 0,
               words[slot_at] if slot_at is not None else 0)
        writer.need(slot_at is not None and key in places,
                    f"SPIR-V binds {key[0]}.{key[1]}, which the reflection does not")
        if set_at is not None:
            words[set_at] = places[key][0]
        else:
            writer.need(places[key][0] == 0, "SPIR-V: a heap without its set")
        words[slot_at] = places[key][1]
    root_name = None if root is None else names.get(root) or f"_{root}"
    return struct.pack(f"<{len(words)}I", *words), root_name


def renumber(writer, text, entry, numbers):
    """The MSL with each named parameter's buffer index replaced."""
    for name, index in numbers.items():
        pattern = re.compile(r"(\b" + re.escape(name) +
                             r"\s*\[\[\s*buffer\s*\(\s*)\d+(\s*\)\s*\]\])")
        text, count = pattern.subn(lambda m: f"{m.group(1)}{index}{m.group(2)}", text)
        writer.need(count <= 1, f"{entry['name']}: {name} bound twice in SPIRV-Cross's MSL")
    return text


def heap_numbers(writer, bindings, entries, root_name):
    """Each parameter SPIRV-Cross numbers in a container reading the heaps,
    by its name, and the index the map gives it."""
    resources, samplers = writer.metal_heaps(bindings, entries)
    numbers = {}
    if root_name is not None:
        numbers[root_name] = writer.METAL_ROOT
    taken = {writer.METAL_ROOT}
    taken |= {i for b, i in zip(bindings, writer.metal_indices(bindings))
              if writer.metal_class(b["kind"]) == "buffer"}
    for heap_set, index in ((RESOURCE_SET, resources), (SAMPLER_SET, samplers)):
        if index != writer.METAL_NONE:
            numbers[SET_NAME.format(heap_set)] = index
            taken.add(index)
    numbers[SIZES_NAME] = max(taken) + 1
    return numbers


def main():
    if len(sys.argv) != 4:
        print("usage: mrhi_msl.py SPIRV REFLECTION DIR", file=sys.stderr)
        return 2
    spirv_path, reflection_path, folder = sys.argv[1:]
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import shader_tools
    import spirv_loads
    shader_tools.refuse_unpinned("mrhi_msl", ("spirv-cross",))
    writer = load_writer()
    try:
        with open(spirv_path, "rb") as f:
            code = f.read()
        with open(reflection_path, encoding="utf-8") as f:
            reflection = json.load(f)
        entries = reflection["entries"]
        bindings = reflection.get("bindings", [])
        remapped, root_name = remap(writer, code, bindings)
        remapped, _ = spirv_loads.copy_loop_loads(remapped)
        heaps = any(e.get("heap_uses") for e in entries)
        numbers = heap_numbers(writer, bindings, entries, root_name) if heaps else {}
    except (OSError, ValueError, KeyError, TypeError, writer.ContainerError) as error:
        print(f"mrhi_msl: {error}", file=sys.stderr)
        return 1
    os.makedirs(folder, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        module = os.path.join(work, "remapped.spv")
        with open(module, "wb") as f:
            f.write(remapped)
        for entry in entries:
            options = ["--msl-version", MSL_VERSION]
            if entry.get("heap_uses"):
                options = ["--msl-version", HEAP_MSL_VERSION, "--msl-argument-buffers",
                           "--msl-argument-buffer-tier", "1", "--msl-discrete-descriptor-set",
                           "0", "--msl-device-argument-buffer", str(RESOURCE_SET),
                           "--msl-device-argument-buffer", str(SAMPLER_SET)]
            result = subprocess.run(["spirv-cross", module, "--msl", *options,
                                     "--msl-decoration-binding", "--entry", entry["name"],
                                     "--stage", STAGES[entry["stage"]], "--output",
                                     os.path.join(folder, entry["name"] + ".metal")],
                                    capture_output=True, text=True)
            if result.returncode != 0:
                print(f"mrhi_msl: spirv-cross failed on {entry['name']}:\n{result.stdout}"
                      f"{result.stderr}", file=sys.stderr)
                return 1
            # spirv-cross on Windows ends its lines with CRLF; every host's
            # MSL ends them with LF, so that a container's bytes are the
            # same wherever it is cooked.
            path = os.path.join(folder, entry["name"] + ".metal")
            try:
                with open(path, encoding="utf-8") as f:
                    text = f.read()
                if "view_index" in entry.get("builtins", []):
                    text = read_view_index(writer, text, entry)
                if numbers:
                    text = renumber(writer, text, entry, numbers)
            except writer.ContainerError as error:
                print(f"mrhi_msl: {error}", file=sys.stderr)
                return 1
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(FP_CONTRACT + text)
    return 0

if __name__ == "__main__":
    sys.exit(main())
