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
# late are copied before crossing (tools/spirv_loads.py), and a name of the
# shader's that hides one of Metal's its MSL needs is replaced
# (tools/shader_names.py). spirv-cross must be on the path, the one this
# release pins (tools/shader_tools.py), or the script refuses to run.
#
# An entry's MSL opens with FP_CONTRACT, unless the reflection says that the
# container's math is free ("math": "free"). Metal's compiler otherwise fuses
# a * b + c into one rounding, under MTLMathModeSafe too, so Metal would
# compute something other than the other APIs; the pragma keeps each
# operation's rounding, as -Gis does for DXC (tools/mrhi_dxil.py), and the
# stamp check (tools/shader_stamp.py) refuses a container of exact math whose
# MSL lacks it. MSL of free math opens with a comment that says so, and the
# writer refuses either MSL in a container of the other math. METAL_FLAGS are the flags of Metal's compiler that go with
# either, for a cook that makes a metallib of the MSL.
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
# What opens an entry's MSL of exact math: no contraction of multiplies and adds.
FP_CONTRACT = "#pragma clang fp contract(off)\n"
# What the driver compiles the MSL with, as flags of Metal's compiler, by
# whether the math is free. Without the last the compiler ignores that a
# position is marked invariant.
METAL_FLAGS = {
    False: ("-fmetal-math-mode=safe", "-fmetal-math-fp32-functions=precise",
            "-fpreserve-invariance"),
    True: ("-fmetal-math-mode=relaxed", "-fmetal-math-fp32-functions=fast",
           "-fpreserve-invariance"),
}
HEAP_MSL_VERSION = "30000"
# The sets the heaps are crossed from, and SPIRV-Cross's names for their
# argument buffers and the buffer sizes.
RESOURCE_SET = 6
SAMPLER_SET = 7
SET_NAME = "spvDescriptorSet{}"
SIZES_NAME = "spvBufferSizeConstants"
# SPIR-V: OpVariable and the push constant storage class.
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
    block's id."""
    indices = writer.metal_indices(bindings)
    places = {(b["table"], b["slot"]): (0, i) for b, i in zip(bindings, indices)}
    places[(writer.HEAP_SET, writer.RESOURCE_HEAP)] = (RESOURCE_SET, 0)
    places[(writer.HEAP_SET, writer.SAMPLER_HEAP)] = (SAMPLER_SET, 0)
    writer.need(len(code) >= 20 and len(code) % 4 == 0, "SPIR-V: not a whole module")
    words = list(struct.unpack(f"<{len(code) // 4}I", code))
    writer.need(words[0] == writer.SPIRV_MAGIC, "SPIR-V: not little-endian SPIR-V")
    decorations = {}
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
    return struct.pack(f"<{len(words)}I", *words), root


def renumber(writer, text, entry, numbers):
    """The MSL with each named parameter's buffer index replaced."""
    for name, index in numbers.items():
        pattern = re.compile(r"(\b" + re.escape(name) +
                             r"\s*\[\[\s*buffer\s*\(\s*)\d+(\s*\)\s*\]\])")
        text, count = pattern.subn(lambda m: f"{m.group(1)}{index}{m.group(2)}", text)
        writer.need(count <= 1, f"{entry['name']}: {name} bound twice in SPIRV-Cross's MSL")
    return text


def heap_numbers(writer, bindings, entries):
    """Each parameter SPIRV-Cross numbers in a container reading the heaps,
    by its name, and the index the map gives it, but for the root block,
    whose name is each text's."""
    resources, samplers = writer.metal_heaps(bindings, entries)
    numbers = {}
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
    import shader_names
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
        head = writer.FREE_MARK.decode() if writer.free_math(reflection) else FP_CONTRACT
        remapped, root = remap(writer, code, bindings)
        remapped, _ = spirv_loads.copy_late_loads(remapped, metal=True)
        heaps = any(e.get("heap_uses") for e in entries)
        numbers = heap_numbers(writer, bindings, entries) if heaps else {}
    except (OSError, ValueError, KeyError, TypeError, writer.ContainerError) as error:
        print(f"mrhi_msl: {error}", file=sys.stderr)
        return 1
    os.makedirs(folder, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        for entry in entries:
            options = ["--msl-version", MSL_VERSION]
            if entry.get("heap_uses"):
                options = ["--msl-version", HEAP_MSL_VERSION, "--msl-argument-buffers",
                           "--msl-argument-buffer-tier", "1", "--msl-discrete-descriptor-set",
                           "0", "--msl-device-argument-buffer", str(RESOURCE_SET),
                           "--msl-device-argument-buffer", str(SAMPLER_SET)]
            cross = shader_names.crossing(work, ["--msl", *options, "--msl-decoration-binding",
                                                 "--entry", entry["name"], "--stage",
                                                 STAGES[entry["stage"]]])
            try:
                made, marks = shader_names.clear(remapped, cross, shader_names.METAL,
                                                 entry["name"])
                text = made
                if "view_index" in entry.get("builtins", []):
                    text = read_view_index(writer, text, entry)
                if numbers:
                    own = {}
                    if root is not None:
                        name = shader_names.written(made, marks, root) or f"_{root}"
                        own = {name: writer.METAL_ROOT}
                    text = renumber(writer, text, entry, {**own, **numbers})
            except (RuntimeError, ValueError, writer.ContainerError) as error:
                print(f"mrhi_msl: {entry['name']}: {error}", file=sys.stderr)
                return 1
            path = os.path.join(folder, entry["name"] + ".metal")
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(head + text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
