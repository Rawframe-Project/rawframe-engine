#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# Writes a shader container (docs/user/shader-container-format.md) from a SPIR-V
# module, a WGSL module and a JSON reflection. It checks the reflection
# by the rules the library's reader applies, and refuses code that
# disagrees with it:
# - both modules hold exactly the reflection's entry points, with their
#   stages (and a WGSL compute entry's literal workgroup size);
# - every binding either module declares is in the reflection, and a
#   WGSL binding's kind, and a texture's dimension, match it.
# A module may leave out a binding it does not use. It also refuses an
# entry that reads a texture of a sample type other than float through a
# filtering sampler, as WebGPU refuses its pipeline, or a slot that holds a
# texture and its sampler in one (tools/shader_pairs.py),
# and one that uses a binding whose stages leave out its own, which a driver
# may crash on (tools/shader_stages.py). And it refuses SPIR-V that declares
# a capability no device of the library has on, or one whose feature the
# reflection does not ask for (tools/shader_capabilities.py). A cook for a
# program that turns on more names it with --device-has, once for each.
#
# An entry may read the pass's heap, listing its "heap_uses"
# ("sampled_textures", "storage_textures", "storage_buffers", "samplers",
# and "writes" with a storage kind, never in a vertex entry). SPIR-V
# reads the resource heap at set 4 binding 0 and the sampler heap at set
# 4 binding 1 (DXC: -fvk-bind-resource-heap 0 4 -fvk-bind-sampler-heap 1
# 4). An entry reading the view index of a multiview pass lists the
# builtin "view_index", in a vertex entry too, and a compute entry reading
# WGSL's flattened "workgroup_index" or "global_invocation_index" lists it,
# so that a dispatch too large for it is refused. WGSL reads no heaps yet
# and has no view index or 64-bit integers, so a container whose entries
# use any (its SPIR-V declaring Int64) has no WGSL: pass - for it.
#
# The enum names are the contract's (contract/mrhi.json) without
# their prefixes. The reflection:
#   {
#     "root_block_bytes": 16,
#     "entries": [
#       {"name": "vs", "stage": "vertex",
#        "inputs": [{"location": 0, "type": "float32", "components": 3}],
#        "variables": [{"location": 0, "type": "float32", "components": 2}]},
#       {"name": "fs", "stage": "fragment", "builtins": ["front_facing"],
#        "variables": [{"location": 0, "type": "float32", "components": 2,
#                       "interpolation": "perspective", "sampling": "center"}],
#        "outputs": [{"location": 0, "type": "float32", "components": 4}]},
#       {"name": "cs", "stage": "compute", "workgroup": [8, 8, 1],
#        "workgroup_storage_bytes": 1024, "heap_uses": []}
#     ],
#     "bindings": [
#       {"table": 0, "slot": 0, "kind": "uniform_buffer",
#        "stages": ["vertex"], "min_size": 64},
#       {"table": 0, "slot": 1, "kind": "sampler",
#        "stages": ["fragment"], "sampler": "filtering"},
#       {"table": 0, "slot": 2, "kind": "sampled_texture",
#        "stages": ["fragment"], "sample_type": "float",
#        "view_dimension": "2d", "multisampled": false},
#       {"table": 1, "slot": 0, "kind": "storage_texture",
#        "stages": ["compute"], "access": "write_only",
#        "format": "rgba8_unorm", "view_dimension": "2d"}
#     ],
#     "constants": [{"id": 0, "type": "float32", "default": 1.0},
#                   {"id": 1, "type": "uint32"}]
#   }
# Two keys more may stand beside those, "math" and "d3d12_math", each
# "exact", which is the default, or "free". The code of a container whose
# "math" is free may be compiled on Metal to regroup and fuse its float math,
# which makes it faster and changes its results a little; the container says
# so. "d3d12_math" is the same for Direct3D 12, whose DXIL is compiled at the
# cook, so tools/mrhi_dxil.py acts by it and the container does not say it.
# Neither speaks for the other (docs/user/shaders.md).
# A vertex entry's variables are its outputs and a fragment entry's its
# inputs; interpolation defaults to perspective at the center, and flat
# from the first vertex for integers. A constant without a default must
# be set by every pipeline.
#
# Metal code is optional: with --msl, each entry's MSL from
# DIR/NAME.metal (tools/mrhi_msl.py makes them); with --metallib, a Metal
# library holding every entry. The Metal map then places the root block
# at buffer 0, the bindings, in (table, slot) order, at buffers from 1
# and textures and samplers from 0, and the heaps the entries read, each
# an argument buffer, at the buffers after the bindings: the resource
# heap first, then the sampler heap. Each entry's MSL must declare its
# function with its stage's keyword and use no index outside the map,
# but for SPIRV-Cross's buffer sizes (spvBufferSizeConstants), whose
# index the map records. Of a metallib, only the magic is checked.
#
# D3D12 code is optional too: with --dxil, each entry's DXIL from
# DIR/NAME.dxil, or DIR/NAME.free.dxil where "d3d12_math" is free
# (tools/mrhi_dxil.py makes them). No header of DXIL says for which math it was
# compiled, so the name does, and the writer refuses an entry that has only
# the other math's file. The D3D12 map places
# each binding at its slot as its register, in its table's space, the
# root block, the constants and the vertex information at constant
# buffers 0, 1 and 2 of space 5, and each heap variable at register 0 of
# a space of its own from 16. A
# constant the SPIR-V sizes something with is fixed. Each entry's DXIL
# must be of its stage and declare no resource outside the map, which
# the writer reads from its PSV0 part.
#
# With --tools alone, it prints the tools this release pins for
# tools/mrhi_dxil.py and tools/mrhi_msl.py, which refuse others
# (tools/shader_tools.py), one "tool" line each as this repository's
# stamps write them, for a cook to keep in its own stamp.
#
# usage: mrhi_container.py --tools
#        mrhi_container.py [--msl DIR] [--metallib FILE] [--dxil DIR]
#                          [--device-has CAPABILITY]...
#                          SPIRV WGSL|- REFLECTION OUTPUT
# Standard library only; exits 1 naming the first problem.

import argparse
import hashlib
import json
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTRACT = os.path.join(ROOT, "contract", "mrhi.json")
VERSION = 6
# The sections of a container of free math, and of the textures its entries
# read through samplers.
MATH_SECTION = 16
PAIRS_SECTION = 17
SPIRV_MAGIC = 0x07230203
COLOR_TARGETS = 8
MAX_ROOT_BLOCK = 256
MAX_NAME = 256
MAX_RECORDS = 4096
TABLES = 4
# SPIR-V: OpEntryPoint, OpDecorate, and the decorations Binding and
# DescriptorSet; execution models by stage.
OP_ENTRY_POINT = 15
OP_DECORATE = 71
OP_CAPABILITY = 17
CAPABILITY_INT64 = 11
CAPABILITY_FLOAT16 = 9
DECORATION_BINDING = 33
DECORATION_SET = 34
EXECUTION_MODELS = {0: "vertex", 4: "fragment", 5: "compute"}
# The heap's set and bindings in SPIR-V.
HEAP_SET = 4
RESOURCE_HEAP = 0
SAMPLER_HEAP = 1
RESOURCE_USES = ("sampled_textures", "storage_textures", "storage_buffers")
# Metal: the indices of each class of argument, the root block's buffer,
# an unused index, and each stage's function keyword.
METAL_LIMITS = {"buffer": 31, "texture": 128, "sampler": 16}
METAL_ROOT = 0
METAL_NONE = 255
MSL_KEYWORDS = {"vertex": "vertex", "fragment": "fragment", "compute": "kernel"}
# The reflection's key of Direct3D 12's float math.
D3D12_MATH = "d3d12_math"
# What tools/mrhi_msl.py opens the MSL of free math with. The writer refuses it
# in a container of exact math, where Metal would fuse what the MSL lets it.
FREE_MARK = b"// Maul RHI: free float math\n"
# The pragma that keeps a multiply and an add apart in MSL.
CONTRACT_OFF = re.compile(rb"#\s*pragma\s+(clang|METAL)\s+fp\s+contract\s*\(\s*off\s*\)")
# SPIR-V instructions and decorations that make a specialization
# constant size something, and those that build constants from others.
OP_TYPE_ARRAY = 28
OP_SPEC_CONSTANT_COMPOSITE = 51
OP_SPEC_CONSTANT_OP = 52
OP_EXECUTION_MODE_ID = 331
MODE_LOCAL_SIZE_ID = 38
DECORATION_SPEC_ID = 1
DECORATION_BUILTIN = 11
BUILTIN_WORKGROUP_SIZE = 25
# D3D12: the space and registers of the map's own constant buffers (the
# root block, the constants and the vertex information), each binding
# kind's register class, the classes of DXIL's resource types (the PSV0
# part's), DXIL's shader kinds by stage, the heap ranges' first space
# and classes, and the first space the format reserves.
D3D12_SPACE = 5
D3D12_HEAP_SPACE = 16
RESERVED_SPACE = 0xFFFFFFF0
HEAP_CLASSES = {"t": 0, "u": 1, "s": 2}
D3D12_ROOT = 0
D3D12_CONSTANTS = 1
D3D12_VERTEX_INFO = 2
D3D12_CLASSES = {"uniform_buffer": "b", "read_only_storage_buffer": "t",
                 "sampled_texture": "t", "sampler": "s"}
PSV_CLASSES = {1: "s", 2: "b", 3: "t", 4: "t", 5: "t", 6: "u", 7: "u", 8: "u", 9: "u"}
DXIL_KINDS = {"fragment": 0, "vertex": 1, "compute": 5}


class ContainerError(Exception):
    pass


def enum(contract, name, prefix):
    """The contract enum's values by their names without the prefix."""
    for header in contract["headers"]:
        for item in header["items"]:
            if item.get("name") == name:
                return {v["name"][len(prefix):]: v["value"] for v in item["values"]}
    raise ContainerError(f"the contract has no enum {name}")


class Enums:
    def __init__(self, contract):
        self.stages = enum(contract, "shader_stages", "stage_")
        self.kinds = enum(contract, "binding_kind", "binding_")
        self.samplers = enum(contract, "sampler_binding", "sampler_")
        self.sample_types = enum(contract, "sample_type", "sample_")
        self.dimensions = enum(contract, "texture_kind", "texture_")
        self.accesses = enum(contract, "storage_access", "storage_")
        self.formats = enum(contract, "format", "format_")
        self.scalars = enum(contract, "scalar_type", "scalar_")
        self.interpolations = enum(contract, "interpolation", "interpolation_")
        self.samplings = enum(contract, "sampling", "sampling_")
        self.builtins = enum(contract, "shader_builtins", "builtin_")
        self.heap_uses = enum(contract, "shader_heap_uses", "heap_use_")
        self.constants = enum(contract, "constant_type", "constant_")

    def canonical(self):
        """Every value the writer reads from the contract, sorted, as bytes:
        what a container's bytes depend on, apart from the contract's prose."""
        return json.dumps({field: sorted(values.items()) for field, values in vars(self).items()},
                          sort_keys=True).encode()


def need(condition, message):
    if not condition:
        raise ContainerError(message)


def pick(table, value, what, allow_none=False):
    need(isinstance(value, str) and value in table and (allow_none or value != "none"),
         f"unknown {what}: {value!r}")
    return table[value]


def number(value, what, low=0, high=0xFFFFFFFF):
    need(isinstance(value, int) and not isinstance(value, bool) and low <= value <= high,
         f"{what} must be an integer from {low} to {high}: {value!r}")
    return value


def keys(item, allowed, where):
    need(isinstance(item, dict), f"{where} is a JSON object")
    unknown = sorted(set(item) - set(allowed))
    need(not unknown, f"{where}: unknown keys {unknown}")


def unique(values, what):
    need(len(set(values)) == len(values), f"repeated {what}")


# Reflection records, packed as the container lays them out.

def pack_variable(item, role, enums, where):
    """An interface record: a vertex input, a color output or an
    inter-stage variable, whose interpolation defaults as WGSL's does."""
    keys(item, ("location", "type", "components", "interpolation", "sampling", "blend_src"), where)
    high = COLOR_TARGETS - 1 if role == "output" else 0xFFFFFFFF
    location = number(item.get("location"), f"{where}: a location", 0, high)
    kind = item.get("type")
    code = pick(enums.scalars, kind, "scalar type")
    need(role != "input" or kind != "float16", f"{where}: a vertex input is not a 16-bit float")
    components = number(item.get("components"), f"{where}: the components", 1, 4)
    interpolation = sampling = 0
    if role == "variable":
        integer = kind in ("sint32", "uint32")
        mode = item.get("interpolation", "flat" if integer else "perspective")
        sample = item.get("sampling", "first" if mode == "flat" else "center")
        need(not integer or mode == "flat", f"{where}: integers interpolate flat")
        allowed = ("first", "either") if mode == "flat" else ("center", "centroid", "sample")
        need(sample in allowed, f"{where}: {mode} interpolation samples at {allowed}")
        interpolation = pick(enums.interpolations, mode, "interpolation")
        sampling = pick(enums.samplings, sample, "sampling")
    else:
        need("interpolation" not in item and "sampling" not in item,
             f"{where}: only inter-stage variables interpolate")
    # A color output's byte 6 is its blend source (dual-source blending),
    # the second at location 0 only.
    source = item.get("blend_src", 0)
    need("blend_src" not in item or role == "output", f"{where}: only color outputs blend")
    need(source in (0, 1) and (source == 0 or location == 0),
         f"{where}: a blend source is 0, or 1 at location 0")
    interpolation = source if role == "output" else interpolation
    return location, struct.pack("<IBBBB", location, code, components, interpolation, sampling)


def pack_range(entry, key, role, enums, records, where, allowed):
    """Packs an entry's interface records into records; their range."""
    items = entry.get(key, [])
    need(isinstance(items, list), f"{where}: {key} is a list")
    need(not items or allowed, f"{where}: this stage has no {key}")
    first = len(records)
    for item in items:
        records.append(pack_variable(item, role, enums, where))
    packed = records[first:]
    # Two color outputs share location 0 as the two blend sources, of one
    # type and component count.
    unique([(loc, record[6] if role == "output" else 0) for loc, record in packed],
           f"{key} location in {where}")
    sources = {record[6]: record[4:6] for loc, record in packed if role == "output" and loc == 0}
    need(1 not in sources or sources.get(0) == sources[1],
         f"{where}: a second blend source beside a first of its type and components")
    need(len(records) <= MAX_RECORDS, "too many records")
    return first, len(items)


def pack_entries(reflection, enums, strings, inputs, outputs, variables):
    entries = reflection.get("entries")
    need(isinstance(entries, list) and entries, "the reflection needs entries")
    unique([e.get("name") for e in entries], "entry name")
    records = []
    for entry in entries:
        keys(entry, ("name", "stage", "workgroup", "workgroup_storage_bytes", "builtins",
                     "inputs", "outputs", "variables", "heap_uses"), "an entry")
        name = entry.get("name")
        need(isinstance(name, str), "an entry needs a name")
        encoded = name.encode("utf-8")
        need(0 < len(encoded) <= MAX_NAME and b"\0" not in encoded,
             f"entry name {name!r} must be 1 to {MAX_NAME} bytes without NUL")
        where = f"entry {name}"
        stage = entry.get("stage")
        need(stage in ("vertex", "fragment", "compute"), f"{where}: unknown stage {stage!r}")
        compute = stage == "compute"
        workgroup = entry.get("workgroup", [0, 0, 0])
        need(isinstance(workgroup, list) and len(workgroup) == 3,
             f"{where}: the workgroup is three sizes")
        low, high = (1, 0xFFFFFFFF) if compute else (0, 0)
        workgroup = [number(w, f"{where}: a workgroup size", low, high) for w in workgroup]
        storage = number(entry.get("workgroup_storage_bytes", 0), f"{where}: workgroup storage",
                         0, 0xFFFFFFFF if compute else 0)
        builtins = entry.get("builtins", [])
        # The flattened indices are a compute entry's builtins, the
        # view index a vertex or fragment entry's, and the others a
        # fragment entry's.
        indices = ("workgroup_index", "global_invocation_index")
        need(isinstance(builtins, list) and
             all((b in indices) == compute and
                 (stage != "vertex" or b == "view_index") for b in builtins),
             f"{where}: compute entries list only the flattened indices, vertex ones only the "
             "view index, and fragment ones any other builtin")
        unique(builtins, f"builtin in {where}")
        mask = 0
        for builtin in builtins:
            mask |= pick(enums.builtins, builtin, "builtin")
        uses = entry.get("heap_uses", [])
        need(isinstance(uses, list), f"{where}: the heap uses are a list")
        unique(uses, f"heap use in {where}")
        heap = 0
        for use in uses:
            heap |= pick(enums.heap_uses, use, "heap use")
        stored = {"storage_textures", "storage_buffers"} & set(uses)
        need("writes" not in uses or (stored and stage != "vertex"),
             f"{where}: heap writes need a storage kind, outside a vertex entry")
        ranges = [
            pack_range(entry, "inputs", "input", enums, inputs, where, stage == "vertex"),
            pack_range(entry, "outputs", "output", enums, outputs, where, stage == "fragment"),
            pack_range(entry, "variables", "variable", enums, variables, where, not compute),
        ]
        records.append(struct.pack("<III3I6HIII", enums.stages[stage], len(strings),
                                   len(encoded), *workgroup,
                                   *[n for pair in ranges for n in pair], mask, storage, heap))
        strings += encoded
    return records


def pack_binding(binding, enums):
    where = f"binding {binding.get('table')}.{binding.get('slot')}"
    keys(binding, ("table", "slot", "kind", "stages", "sampler", "sample_type", "access",
                   "format", "view_dimension", "multisampled", "min_size"), where)
    table = number(binding.get("table"), f"{where}: the table", 0, TABLES - 1)
    slot = number(binding.get("slot"), f"{where}: the slot", 0, 0xFFFF)
    kind = binding.get("kind")
    pick(enums.kinds, kind, "binding kind")
    stages = binding.get("stages")
    need(isinstance(stages, list) and stages, f"{where}: it needs stages")
    unique(stages, f"stage in {where}")
    mask = 0
    for stage in stages:
        mask |= pick(enums.stages, stage, "stage")
    buffer = kind.endswith("_buffer")
    sampler = pick(enums.samplers, binding.get("sampler", "none"), "sampler binding", True)
    sample = pick(enums.sample_types, binding.get("sample_type", "none"), "sample type", True)
    access = pick(enums.accesses, binding.get("access", "none"), "storage access", True)
    fmt = pick(enums.formats, binding.get("format", "none"), "format", True)
    texture = kind in ("sampled_texture", "storage_texture")
    dimension = binding.get("view_dimension")
    need((dimension is None) != texture, f"{where}: only textures have a view dimension")
    dimension = pick(enums.dimensions, dimension, "view dimension") if texture else 0
    multisampled = binding.get("multisampled", False)
    need(isinstance(multisampled, bool), f"{where}: multisampled is true or false")
    min_size = number(binding.get("min_size", 0), f"{where}: the minimum size", 0, 2**64 - 1)
    need((sampler != 0) == (kind == "sampler"), f"{where}: a sampler, and only one, has a type")
    need((sample != 0) == (kind == "sampled_texture"),
         f"{where}: a sampled texture, and only one, has a sample type")
    need((access != 0) == (kind == "storage_texture") and (fmt != 0) == (access != 0),
         f"{where}: a storage texture, and only one, has an access and a format")
    need(kind != "storage_texture" or binding.get("view_dimension") in ("2d", "2d_array", "3d"),
         f"{where}: a storage texture is 2D, a 2D array or 3D")
    need(binding.get("access") != "read_write" or
         binding.get("format") in ("r32_float", "r32_uint", "r32_sint"),
         f"{where}: a read_write storage texture is r32_float, r32_uint or r32_sint")
    need(binding.get("access") != "read_only" or binding.get("format") != "bgra8_unorm",
         f"{where}: a bgra8_unorm storage texture is never read")
    need(not multisampled or (kind == "sampled_texture" and binding.get("view_dimension") == "2d"
                              and binding.get("sample_type") != "float"),
         f"{where}: a multisampled texture is 2D and not filterable")
    need(buffer or min_size == 0, f"{where}: only buffers have a minimum size")
    writable = kind == "storage_buffer" or (kind == "storage_texture"
                                            and binding.get("access") != "read_only")
    need(not (writable and "vertex" in stages), f"{where}: the vertex stage cannot write it")
    record = struct.pack("<BBHIBBBBHBxQ", table, enums.kinds[kind], slot, mask, sampler, sample,
                         dimension, access, fmt, int(multisampled), min_size)
    return (table, slot), record


def pack_constant(constant, enums):
    keys(constant, ("id", "type", "default"), "a constant")
    ident = number(constant.get("id"), "a constant's id")
    kind = constant.get("type")
    code = pick(enums.constants, kind, "constant type")
    required = "default" not in constant
    default = constant.get("default", False if kind == "bool" else 0)
    if kind == "bool":
        need(isinstance(default, bool), f"constant {ident}: the default is true or false")
        bits = int(default)
    elif kind == "float32":
        need(isinstance(default, (int, float)) and not isinstance(default, bool),
             f"constant {ident}: the default is a number")
        bits = struct.unpack("<I", struct.pack("<f", float(default)))[0]
    else:
        low, high = (-2**31, 2**31 - 1) if kind == "int32" else (0, 2**32 - 1)
        bits = number(default, f"constant {ident}: the default", low, high) & 0xFFFFFFFF
    return ident, struct.pack("<IB3xIB3x", ident, code, bits, int(required))


# The code's entry points and bindings.

def strip_comments(text):
    """WGSL or MSL without its comments."""
    text = re.sub(r"//[^\n]*", "", text)
    out = []
    depth = 0
    i = 0
    while i < len(text):
        if text.startswith("/*", i):
            depth += 1
            i += 2
        elif depth and text.startswith("*/", i):
            depth -= 1
            i += 2
        else:
            if not depth:
                out.append(text[i])
            i += 1
    return "".join(out)


ATTRIBUTES = r"((?:@\w+\s*(?:\([^)]*\))?\s*)+)"
WGSL_ENTRY = re.compile(ATTRIBUTES + r"fn\s+(\w+)")
WGSL_VAR = re.compile(ATTRIBUTES + r"var\s*(<[^>]*>)?\s*\w+\s*:\s*(\w+)")


def attribute(attributes, name):
    match = re.search(r"@" + name + r"\s*\(([^)]*)\)", attributes)
    return match.group(1).strip() if match else None


def wgsl_facts(space, type_name):
    """What a WGSL declaration says of its binding, in the reflection's
    terms: its kind, and the details the declaration fixes."""
    space = (space or "").strip("<> ").replace(" ", "")
    if space == "uniform":
        return {"kind": "uniform_buffer"}
    if space.startswith("storage"):
        writable = space.endswith("read_write")
        return {"kind": "storage_buffer" if writable else "read_only_storage_buffer"}
    if type_name in ("sampler", "sampler_comparison"):
        return {"kind": "sampler", "comparison": type_name == "sampler_comparison"}
    match = re.fullmatch(r"texture_(storage_|depth_|multisampled_|depth_multisampled_)?"
                         r"(2d_array|2d|cube_array|cube|3d)", type_name)
    need(match is not None, f"WGSL: unsupported binding type {type_name}")
    variant = match.group(1) or ""
    if variant == "storage_":
        return {"kind": "storage_texture", "view_dimension": match.group(2)}
    return {"kind": "sampled_texture", "view_dimension": match.group(2),
            "depth": variant.startswith("depth_"),
            "multisampled": variant.endswith("multisampled_")}


def check_wgsl(text, reflection, bindings):
    text = strip_comments(text)
    entries = {}
    for match in WGSL_ENTRY.finditer(text):
        attributes, name = match.groups()
        stages = [s for s in ("vertex", "fragment", "compute") if re.search(r"@" + s + r"\b",
                                                                            attributes)]
        if stages:
            entries[name] = (stages[0], attribute(attributes, "workgroup_size"))
    wanted = {e["name"]: e for e in reflection["entries"]}
    need(set(entries) == set(wanted),
         f"WGSL entry points {sorted(entries)} differ from the reflection's {sorted(wanted)}")
    for name, (stage, size) in entries.items():
        need(stage == wanted[name]["stage"], f"WGSL: entry {name} is a {stage} entry")
        literal = size is not None and re.fullmatch(r"\d+[iu]?(\s*,\s*\d+[iu]?){0,2}\s*,?", size)
        # The reflection's size is fixed, so no override may change it.
        need(stage != "compute" or literal, f"WGSL: entry {name}'s workgroup size is not literal")
        if stage == "compute":
            sizes = [int(s) for s in re.findall(r"\d+", size)] + [1, 1]
            need(sizes[:3] == wanted[name]["workgroup"], f"WGSL: entry {name}'s workgroup size")
    for match in WGSL_VAR.finditer(text):
        attributes, space, type_name = match.groups()
        group = attribute(attributes, "group")
        slot = attribute(attributes, "binding")
        if group is None and slot is None:
            continue
        need(group is not None and slot is not None and group.isdigit() and slot.isdigit(),
             "WGSL: a binding needs literal @group and @binding")
        key = (int(group), int(slot))
        need(key in bindings, f"WGSL binds {key[0]}.{key[1]}, which the reflection does not")
        facts = wgsl_facts(space, type_name)
        declared = bindings[key]
        where = f"WGSL: binding {key[0]}.{key[1]}"
        need(facts["kind"] == declared["kind"], f"{where} is a {facts['kind']}")
        need(facts.get("view_dimension") in (None, declared.get("view_dimension")),
             f"{where} is a {facts.get('view_dimension')} texture")
        need(facts.get("comparison") in (None, declared.get("sampler") == "comparison"),
             f"{where}: sampler or sampler_comparison differs from the reflection")
        need(facts.get("depth") in (None, declared.get("sample_type") == "depth"),
             f"{where}: a depth texture has the depth sample type, and only one")
        need(facts.get("multisampled") in (None, declared.get("multisampled", False)),
             f"{where}: multisampling differs")


def check_spirv(code, reflection, bindings):
    need(len(code) >= 20 and len(code) % 4 == 0, "SPIR-V: not a whole module")
    words = struct.unpack(f"<{len(code) // 4}I", code)
    need(words[0] == SPIRV_MAGIC, "SPIR-V: not little-endian SPIR-V")
    entries = {}
    sets = {}
    slots = {}
    at = 5
    while at < len(words):
        count = words[at] >> 16
        opcode = words[at] & 0xFFFF
        need(count > 0 and at + count <= len(words), "SPIR-V: a damaged instruction")
        operands = words[at + 1:at + count]
        if opcode == OP_ENTRY_POINT and len(operands) >= 3:
            raw = struct.pack(f"<{len(operands) - 2}I", *operands[2:])
            name = raw.split(b"\0", 1)[0].decode("utf-8", "replace")
            need(operands[0] in EXECUTION_MODELS, f"SPIR-V: entry {name} has an unknown model")
            entries[name] = EXECUTION_MODELS[operands[0]]
        elif opcode == OP_DECORATE and len(operands) >= 3:
            if operands[1] == DECORATION_SET:
                sets[operands[0]] = operands[2]
            elif operands[1] == DECORATION_BINDING:
                slots[operands[0]] = operands[2]
        at += count
    wanted = {e["name"]: e["stage"] for e in reflection["entries"]}
    need(entries == wanted, f"SPIR-V entry points {entries} differ from the reflection's {wanted}")
    uses = {use for e in reflection["entries"] for use in e.get("heap_uses", [])}
    heaps = set()
    if uses & set(RESOURCE_USES):
        heaps.add((HEAP_SET, RESOURCE_HEAP))
    if "samplers" in uses:
        heaps.add((HEAP_SET, SAMPLER_HEAP))
    for target, slot in slots.items():
        key = (sets.get(target, 0), slot)
        need(key in bindings or key in heaps,
             f"SPIR-V binds {key[0]}.{key[1]}, which the reflection does not")


def check_stages(language, code, reflection, bindings):
    """Refuses an entry of a module, SPIR-V or WGSL without its comments,
    that uses a binding its stage is not named for."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import shader_stages
    uses = (shader_stages.spirv_uses if language == "SPIR-V" else shader_stages.wgsl_uses)(code)
    wrong = shader_stages.problem(uses, reflection["entries"], bindings,
                                  shader_stages.HARMS[language])
    need(wrong is None, f"{language}: {wrong}")


def check_capabilities(code, reflection, device_has):
    """Refuses SPIR-V that asks more of the device than it has on."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import shader_capabilities
    turned_on = set()
    for text in device_has:
        number = shader_capabilities.number_of(text)
        need(number is not None, f"--device-has {text}: no capability known here by that name; "
             "give its number")
        turned_on.add(number)
    wrong = shader_capabilities.problem(capabilities(code), reflection, turned_on)
    need(wrong is None, f"SPIR-V: {wrong}")


def check_pairs(language, code, bindings):
    """Each entry's pairs of a texture and the sampler it reads it through, in a
    module of SPIR-V or of WGSL without its comments. Refuses one that WebGPU
    does not allow."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import shader_pairs
    try:
        pairs = (shader_pairs.spirv_pairs if language == "SPIR-V" else
                 shader_pairs.wgsl_pairs)(code)
    except shader_pairs.PairError as error:
        raise ContainerError(str(error)) from error
    wrong = shader_pairs.problem(pairs, bindings)
    need(wrong is None, f"{language}: {wrong}")
    return pairs


def pack_pairs(modules, reflection):
    """The section of sampled pairs, from the pairs of each module: each entry's,
    of both modules together, by the places of the entry and the bindings. What
    is read through a heap has no place."""
    entries = [entry["name"] for entry in reflection["entries"]]
    places = {(b["table"], b["slot"]): i for i, b in enumerate(reflection.get("bindings", []))}
    found = {(entries.index(name), places[texture], places[sampler])
             for pairs in modules for name, held in pairs.items() for texture, sampler in held
             if texture in places and sampler in places}
    return b"".join(struct.pack("<HHH2x", *pair) for pair in sorted(found))


# Metal.

def metal_class(kind):
    if kind == "sampler":
        return "sampler"
    return "texture" if kind.endswith("texture") else "buffer"


def metal_indices(bindings):
    """The writer's Metal rule: each binding's index in its class, in the
    order given, the classes filled in (table, slot) order, buffers from
    1 after the root block, textures and samplers from 0."""
    order = sorted(range(len(bindings)), key=lambda i: (bindings[i]["table"],
                                                        bindings[i]["slot"]))
    following = {"buffer": METAL_ROOT + 1, "texture": 0, "sampler": 0}
    indices = [0] * len(bindings)
    for i in order:
        kind = metal_class(bindings[i]["kind"])
        indices[i] = following[kind]
        following[kind] += 1
    for kind, limit in METAL_LIMITS.items():
        need(following[kind] <= limit, f"Metal: more {kind}s than its {limit} indices")
    return indices


def metal_heaps(bindings, entries):
    """The writer's Metal rule for the heaps: the resource heap's buffer at
    the first index after the root block and the buffer bindings, and the
    sampler heap's at the next, each METAL_NONE when no entry reads it."""
    uses = {use for entry in entries for use in entry.get("heap_uses", [])}
    following = METAL_ROOT + 1 + sum(metal_class(b["kind"]) == "buffer" for b in bindings)
    resources = samplers = METAL_NONE
    if uses & set(RESOURCE_USES):
        resources, following = following, following + 1
    if "samplers" in uses:
        samplers, following = following, following + 1
    limit = METAL_LIMITS["buffer"]
    need(following <= limit, f"Metal: more buffers than its {limit} indices")
    return resources, samplers


MSL_FUNCTION = re.compile(r"\b(vertex|fragment|kernel)\b[^;{}()]*?\b(\w+)\s*\(")
MSL_INDEX = re.compile(r"\[\[\s*(buffer|texture|sampler)\s*\(\s*(\d+)\s*\)\s*\]\]")
MSL_SIZES = re.compile(r"\bspvBufferSizeConstants\s*\[\[\s*buffer\s*\(\s*(\d+)\s*\)\s*\]\]")


def check_msl(entry, code, root, taken):
    """Checks an entry's MSL and answers its buffer sizes' index."""
    where = f"MSL of {entry['name']}"
    try:
        text = code.decode("utf-8")
    except UnicodeDecodeError as error:
        raise ContainerError(f"{where}: not UTF-8 ({error})") from error
    need(text and "\0" not in text, f"{where}: empty, or holds NUL")
    text = strip_comments(text)
    keyword = MSL_KEYWORDS[entry["stage"]]
    functions = {m.groups() for m in MSL_FUNCTION.finditer(text)}
    need((keyword, entry["name"]) in functions,
         f"{where}: no {keyword} function {entry['name']}")
    sizes = [int(m.group(1)) for m in MSL_SIZES.finditer(text)]
    need(len(sizes) <= 1, f"{where}: buffer sizes twice")
    allowed = set(taken)
    if root:
        allowed.add(("buffer", METAL_ROOT))
    if sizes:
        need(sizes[0] < METAL_LIMITS["buffer"] and ("buffer", sizes[0]) not in allowed,
             f"{where}: buffer sizes at buffer {sizes[0]}, which is taken or past the limit")
        allowed.add(("buffer", sizes[0]))
    for match in MSL_INDEX.finditer(text):
        kind, index = match.group(1), int(match.group(2))
        need((kind, index) in allowed, f"{where}: {kind} {index} is outside the Metal map")
    return sizes[0] if sizes else METAL_NONE


def free_math(reflection, key="math"):
    """Whether a reflection asks for free float math: on Metal, or with
    D3D12_MATH as the key on Direct3D 12."""
    word = reflection.get(key, "exact")
    need(word in ("exact", "free"), f"{key} is exact or free, not {word!r}")
    return word == "free"


def metal_sections(reflection, root, msl, metallib):
    """The Metal map, MSL and metallib sections, or none without Metal
    code."""
    if msl is None and metallib is None:
        return []
    bindings = reflection.get("bindings", [])
    indices = metal_indices(bindings)
    heaps = metal_heaps(bindings, reflection["entries"])
    taken = {(metal_class(b["kind"]), i) for b, i in zip(bindings, indices)}
    taken |= {("buffer", index) for index in heaps if index != METAL_NONE}
    records = b""
    source = b""
    for entry in reflection["entries"]:
        offset = length = 0
        sizes = METAL_NONE
        if msl is not None:
            need(entry["name"] in msl, f"no MSL for entry {entry['name']}")
            code = msl[entry["name"]]
            free = free_math(reflection)
            need(not free or not CONTRACT_OFF.search(code),
                 f"entry {entry['name']}: the math is free, and its MSL keeps it exact; make it "
                 "again from this reflection")
            need(free or FREE_MARK.strip() not in code,
                 f"entry {entry['name']}: the math is exact, and its MSL was made for free math; "
                 "make it again from this reflection")
            sizes = check_msl(entry, code, root, taken)
            offset, length = len(source), len(code)
            source += code
        records += struct.pack("<IIB7x", offset, length, sizes)
    head = struct.pack("<BBB5x", METAL_ROOT if root else METAL_NONE, *heaps)
    sections = [(11, head + records + bytes(indices))]
    if msl is not None:
        sections.append((12, source))
    if metallib is not None:
        need(metallib[:4] == b"MTLB", "metallib: not a Metal library")
        sections.append((13, metallib))
    return sections


# D3D12.

def capabilities(code):
    """The capabilities a SPIR-V module declares, which it lists before
    any other instruction."""
    words = struct.unpack(f"<{len(code) // 4}I", code)
    found = set()
    at = 5
    while at + 1 < len(words) and words[at] == (2 << 16 | OP_CAPABILITY):
        found.add(words[at + 1])
        at += 2
    return found


def fixed_constants(code):
    """The ids of the specialization constants the SPIR-V sizes something
    with: a workgroup size or an array's length, directly or through
    constants made from them. HLSL needs a literal there."""
    words = struct.unpack(f"<{len(code) // 4}I", code)
    spec_ids = {}
    roots = set()
    parts = {}
    at = 5
    while at < len(words):
        count = words[at] >> 16
        opcode = words[at] & 0xFFFF
        need(count > 0 and at + count <= len(words), "SPIR-V: a damaged instruction")
        operands = words[at + 1:at + count]
        if opcode == OP_DECORATE and len(operands) >= 3:
            if operands[1] == DECORATION_SPEC_ID:
                spec_ids[operands[0]] = operands[2]
            elif operands[1] == DECORATION_BUILTIN and operands[2] == BUILTIN_WORKGROUP_SIZE:
                roots.add(operands[0])
        elif opcode == OP_EXECUTION_MODE_ID and len(operands) >= 5 and \
                operands[1] == MODE_LOCAL_SIZE_ID:
            roots.update(operands[2:5])
        elif opcode == OP_TYPE_ARRAY and len(operands) >= 3:
            roots.add(operands[2])
        elif opcode in (OP_SPEC_CONSTANT_COMPOSITE, OP_SPEC_CONSTANT_OP) and len(operands) >= 2:
            parts[operands[1]] = operands[2:]
        at += count
    seen = set()
    pending = list(roots)
    while pending:
        ident = pending.pop()
        if ident not in seen:
            seen.add(ident)
            pending.extend(parts.get(ident, ()))
    return {spec_ids[i] for i in seen if i in spec_ids}


def dxil_parts(where, code):
    """A DXIL container's parts by their four-character codes."""
    need(len(code) >= 32 and code[:4] == b"DXBC", f"{where}: not a DXIL container")
    size, count = struct.unpack_from("<II", code, 24)
    need(size == len(code) and 32 + 4 * count <= size, f"{where}: its size is not its length")
    parts = {}
    for i in range(count):
        (at,) = struct.unpack_from("<I", code, 32 + 4 * i)
        need(at + 8 <= size, f"{where}: a part past its end")
        fourcc, length = struct.unpack_from("<4sI", code, at)
        need(at + 8 + length <= size, f"{where}: a part past its end")
        parts[fourcc] = code[at + 8:at + 8 + length]
    need(b"DXIL" in parts and b"PSV0" in parts, f"{where}: no DXIL or PSV0 part")
    return parts


def dxil_resources(entry, code):
    """Checks an entry's DXIL is of its stage, and answers the resources
    it declares as (class, register, space)."""
    where = f"DXIL of {entry['name']}"
    try:
        parts = dxil_parts(where, code)
        (program,) = struct.unpack_from("<I", parts[b"DXIL"], 0)
        need(program >> 16 == DXIL_KINDS[entry["stage"]], f"{where}: DXIL of another stage")
        psv = parts[b"PSV0"]
        (info,) = struct.unpack_from("<I", psv, 0)
        (count,) = struct.unpack_from("<I", psv, 4 + info)
        resources = []
        if count > 0:
            (stride,) = struct.unpack_from("<I", psv, 8 + info)
            need(stride >= 16, f"{where}: resource records too short")
            for i in range(count):
                kind, space, low, high = struct.unpack_from("<4I", psv, 12 + info + i * stride)
                need(kind in PSV_CLASSES, f"{where}: an unknown resource type {kind}")
                need(low == high or space >= D3D12_HEAP_SPACE,
                     f"{where}: a range of registers, which only heaps use")
                resources.append((PSV_CLASSES[kind], low, space))
        return resources
    except struct.error as error:
        raise ContainerError(f"{where}: a damaged PSV0 part ({error})") from error


def d3d12_sections(reflection, root, spirv, dxil):
    """The D3D12 map and DXIL sections, or none without DXIL."""
    if dxil is None:
        return []
    bindings = reflection.get("bindings", [])
    constants = reflection.get("constants", [])
    fixed = fixed_constants(spirv)
    for constant in constants:
        need(constant["id"] not in fixed or "default" in constant,
             f"constant {constant['id']} sizes something, so it needs a default")
    allowed = {(D3D12_CLASSES.get(b["kind"], "u"), b["slot"], b["table"]) for b in bindings}
    own = [(D3D12_ROOT, D3D12_SPACE) if root else (0, 0),
           (D3D12_CONSTANTS, D3D12_SPACE) if constants else (0, 0)]
    allowed |= {("b", reg, space) for reg, space in own if space}
    info = ("b", D3D12_VERTEX_INFO, D3D12_SPACE)
    records = b""
    code = b""
    reads_info = False
    heap = set()
    for entry in reflection["entries"]:
        need(entry["name"] in dxil, f"no DXIL for entry {entry['name']}")
        blob = dxil[entry["name"]]
        reads = False
        uses = set(entry.get("heap_uses", []))
        for resource in dxil_resources(entry, blob):
            if resource[2] >= D3D12_HEAP_SPACE:
                need(resource[2] < RESERVED_SPACE,
                     f"DXIL of {entry['name']}: space {resource[2]} is reserved")
                need(uses & ({"samplers"} if resource[0] == "s" else set(RESOURCE_USES)),
                     f"DXIL of {entry['name']}: {resource[0]}{resource[1]} of space "
                     f"{resource[2]} reads a heap the entry does not")
                heap.add(resource)
                continue
            reads = reads or resource == info
            need(resource in allowed or (resource == info and entry["stage"] == "vertex"),
                 f"DXIL of {entry['name']}: {resource[0]}{resource[1]} of space {resource[2]}"
                 " is outside the D3D12 map")
        code += bytes(-len(code) % 4)
        records += struct.pack("<III4x", len(code), len(blob), 1 if reads else 0)
        code += blob
        reads_info = reads_info or reads
    own.append(info[1:] if reads_info else (0, 0))
    heap = sorted(heap, key=lambda r: (HEAP_CLASSES[r[0]], r[2], r[1]))
    uses = set().union(*(set(e.get("heap_uses", [])) for e in reflection["entries"]))
    need(any(r[0] != "s" for r in heap) == bool(uses & set(RESOURCE_USES)) and
         any(r[0] == "s" for r in heap) == ("samplers" in uses),
         "the DXIL reads the heaps other than the entries do")
    head = (b"".join(struct.pack("<II", reg, space) for reg, space in own) +
            struct.pack("<I4x", len(heap)))
    places = b"".join(struct.pack("<II", b["slot"], b["table"]) for b in bindings)
    ranges = b"".join(struct.pack("<III4x", HEAP_CLASSES[c], reg, space) for c, reg, space in heap)
    flags = bytes(1 if c["id"] in fixed else 0 for c in constants)
    return [(14, head + records + places + ranges + flags), (15, code)]


# The container.

def pad8(data):
    return data + bytes(-len(data) % 8)


def build(spirv, wgsl, reflection, enums, msl=None, metallib=None, dxil=None, device_has=()):
    keys(reflection, ("root_block_bytes", "entries", "bindings", "constants", "math",
                      D3D12_MATH),
         "the reflection")
    free_math(reflection, D3D12_MATH)
    free = free_math(reflection)
    root = number(reflection.get("root_block_bytes", 0), "the root block's bytes", 0,
                  MAX_ROOT_BLOCK)
    need(root % 4 == 0, "the root block's bytes are a multiple of 4")
    strings = bytearray()
    inputs = []
    outputs = []
    variables = []
    entries = pack_entries(reflection, enums, strings, inputs, outputs, variables)
    bindings = {}
    binding_records = []
    for binding in reflection.get("bindings", []):
        key, record = pack_binding(binding, enums)
        need(key not in bindings, f"binding {key[0]}.{key[1]} is repeated")
        bindings[key] = binding
        binding_records.append(record)
    constants = [pack_constant(c, enums) for c in reflection.get("constants", [])]
    unique([ident for ident, _ in constants], "constant id")
    need(len(binding_records) <= MAX_RECORDS and len(constants) <= MAX_RECORDS,
         "too many records")
    check_spirv(spirv, reflection, bindings)
    check_stages("SPIR-V", spirv, reflection, bindings)
    check_capabilities(spirv, reflection, device_has)
    pairs = [check_pairs("SPIR-V", spirv, bindings)]
    heaps = any(e.get("heap_uses") for e in reflection["entries"])
    views = any("view_index" in e.get("builtins", []) for e in reflection["entries"])
    int64 = CAPABILITY_INT64 in capabilities(spirv)
    if heaps or views or int64:
        need(wgsl is None, "WGSL reads no heaps, has no view index and no 64-bit integers: a "
             "container using any has no WGSL")
        wgsl = b""
    else:
        need(wgsl is not None, "a container using no heap, view index or 64-bit integers needs "
             "WGSL")
        try:
            text = wgsl.decode("utf-8")
        except UnicodeDecodeError as error:
            raise ContainerError(f"WGSL: not UTF-8 ({error})") from error
        need(wgsl and "\0" not in text, "WGSL: empty, or holds NUL")
        check_wgsl(text, reflection, bindings)
        text = strip_comments(text)
        check_stages("WGSL", text, reflection, bindings)
        pairs.append(check_pairs("WGSL", text, bindings))
    sections = [
        (1, struct.pack("<I12x", root)),
        (2, bytes(strings)),
        (3, b"".join(entries)),
        (4, b"".join(binding_records)),
        (5, b"".join(r for _, r in inputs)),
        (6, b"".join(r for _, r in outputs)),
        (7, b"".join(r for _, r in constants)),
        (8, spirv),
        (9, wgsl),
        (10, b"".join(r for _, r in variables)),
    ]
    # A section that holds its default is left out: the meta of an empty
    # root block, and every empty array or code section.
    sections = [(kind, data) for kind, data in sections if data and (kind != 1 or root)]
    sections += metal_sections(reflection, root, msl, metallib)
    sections += d3d12_sections(reflection, root, spirv, dxil)
    if free:
        sections.append((MATH_SECTION, struct.pack("<II", 1, 0)))
    sampled = pack_pairs(pairs, reflection)
    if sampled:
        sections.append((PAIRS_SECTION, sampled))
    offset = 64 + 24 * len(sections)
    table = b""
    body = b""
    for kind, data in sections:
        table += struct.pack("<IIQQ", kind, 0, offset + len(body), len(data))
        body += pad8(data)
    size = offset + len(body)
    signed = struct.pack("<I12x", len(sections)) + table + body
    digest = hashlib.sha256(signed).digest()
    return b"MRSC" + struct.pack("<IQ", VERSION, size) + digest + signed


def dxil_suffix(free):
    """What follows an entry's name in the name of its DXIL file."""
    return ".free.dxil" if free else ".dxil"


def read_dxil(reflection, folder):
    """Each entry's DXIL of the reflection's math, as read_entries answers it.
    Refuses an entry that has the other math's alone."""
    free = free_math(reflection, D3D12_MATH)
    found = read_entries(reflection, folder, dxil_suffix(free))
    for name in read_entries(reflection, folder, dxil_suffix(not free)) or {}:
        need(name in found, f"entry {name}: {D3D12_MATH} is {'free' if free else 'exact'}, and its "
             f"DXIL was made for {'exact' if free else 'free'} math; make it again from this "
             "reflection")
    return found


def read_entries(reflection, folder, suffix):
    """Each entry's file in folder, by the entry's name, or None without a
    folder; an entry without its file is left out."""
    if folder is None:
        return None
    found = {}
    for entry in reflection.get("entries", []):
        name = entry.get("name") if isinstance(entry, dict) else None
        if isinstance(name, str) and os.path.basename(name) == name:
            path = os.path.join(folder, name + suffix)
            if os.path.exists(path):
                with open(path, "rb") as f:
                    found[name] = f.read()
    return found


def main(argv=None):
    if (sys.argv[1:] if argv is None else argv) == ["--tools"]:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import shader_tools
        from mrhi_dxil import DXC_FLAGS, FREE_DXC_FLAGS
        print("\n".join(shader_tools.pin_lines(DXC_FLAGS, FREE_DXC_FLAGS)))
        return 0
    parser = argparse.ArgumentParser(prog="mrhi_container.py")
    parser.add_argument("--msl", metavar="DIR", help="each entry's MSL, in DIR/NAME.metal")
    parser.add_argument("--metallib", metavar="FILE", help="a Metal library of every entry")
    parser.add_argument("--dxil", metavar="DIR",
                        help="each entry's DXIL, in DIR/NAME.dxil, or DIR/NAME.free.dxil for "
                             "free d3d12_math")
    parser.add_argument("--device-has", metavar="CAPABILITY", action="append", default=[],
                        help="a SPIR-V capability, by name or number, whose feature the program "
                             "turns on itself; may be given more than once")
    parser.add_argument("spirv", metavar="SPIRV")
    parser.add_argument("wgsl", metavar="WGSL|-")
    parser.add_argument("reflection", metavar="REFLECTION")
    parser.add_argument("output", metavar="OUTPUT")
    args = parser.parse_args(argv)
    spirv_path, wgsl_path, reflection_path, output_path = (args.spirv, args.wgsl,
                                                           args.reflection, args.output)
    try:
        with open(CONTRACT, encoding="utf-8") as f:
            enums = Enums(json.load(f))
        with open(spirv_path, "rb") as f:
            spirv = f.read()
        wgsl = None
        if wgsl_path != "-":
            with open(wgsl_path, "rb") as f:
                wgsl = f.read()
        with open(reflection_path, encoding="utf-8") as f:
            reflection = json.load(f)
        msl = read_entries(reflection, args.msl, ".metal")
        dxil = read_dxil(reflection, args.dxil)
        metallib = None
        if args.metallib is not None:
            with open(args.metallib, "rb") as f:
                metallib = f.read()
        container = build(spirv, wgsl, reflection, enums, msl, metallib, dxil,
                          args.device_has)
    except (OSError, ValueError, ContainerError) as error:
        print(f"mrhi_container: {output_path}: {error}", file=sys.stderr)
        return 1
    with open(output_path, "wb") as f:
        f.write(container)
    return 0


if __name__ == "__main__":
    sys.exit(main())
