#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# Copies the loads SPIRV-Cross would read too late, before tools/mrhi_msl.py
# and tools/mrhi_dxil.py cross a module. SPIRV-Cross writes a load as the
# expression it reads, where the value is used. It gives other expressions a
# temporary once a deeper loop reads them, but never a load, and it drops a
# load's expression only for uses it writes after a store. So a value loaded
# before a loop, and used in it above a store to its source, becomes a read of
# that variable or buffer inside the loop, and from the second iteration on it
# sees what the loop stored. The SPIR-V reads the value from before the loop.
# copy_loop_loads routes each such load through a Function variable of its
# own, stored once where the load is:
# `%x = OpLoad %p; OpStore %copy %x; %r = OpLoad %copy`. Nothing else stores
# the copy, so reading it later is right.
#
# A load is copied when it, or a value made from it, is used in a loop that
# does not hold the load, whether the loop stores its source or not. A block
# is in a loop when the loop's header dominates it and its merge block does
# not; a phi uses a value at the end of the block the value comes from, where
# SPIRV-Cross writes the phi's copy. Values of numeric scalars, vectors and
# matrices, and arrays and structs of them, are copied. Others (images,
# samplers, pointers) are left alone.
#
# Every read of a storage texture is copied too, in a module that writes one:
# SPIRV-Cross's MSL writes the read where its value is used, even after a write
# to the same texel, loop or not. Its HLSL does not. Which texture is written
# does not matter, since two variables can name one: a heap's arrays share a
# binding, and a pass may bind one texture to a read-only and a write-only
# slot.
#
# The container keeps the module as given: only the HLSL and MSL change.
#
# usage: spirv_loads.py --self-test

import struct
import sys

MAGIC = 0x07230203
OP_TYPE_BOOL = 20
OP_TYPE_INT = 21
OP_TYPE_FLOAT = 22
OP_TYPE_VECTOR = 23
OP_TYPE_MATRIX = 24
OP_TYPE_ARRAY = 28
OP_TYPE_STRUCT = 30
OP_TYPE_POINTER = 32
OP_FUNCTION = 54
OP_FUNCTION_END = 56
OP_VARIABLE = 59
OP_LOAD = 61
OP_STORE = 62
OP_IMAGE_READ = 98
OP_IMAGE_WRITE = 99
OP_PHI = 245
OP_LOOP_MERGE = 246
OP_LABEL = 248
OP_BRANCH = 249
OP_BRANCH_CONDITIONAL = 250
OP_SWITCH = 251
STORAGE_FUNCTION = 7

# Instructions of a function's body that make no result: their third word
# is an operand, not a result id.
NO_RESULT = {
    62,    # OpStore
    63,    # OpCopyMemory
    224,   # OpControlBarrier
    225,   # OpMemoryBarrier
    228,   # OpAtomicStore
    246,   # OpLoopMerge
    247,   # OpSelectionMerge
    249,   # OpBranch
    250,   # OpBranchConditional
    251,   # OpSwitch
    252,   # OpKill
    253,   # OpReturn
    254,   # OpReturnValue
    255,   # OpUnreachable
    8,     # OpLine
    317,   # OpNoLine
    99,    # OpImageWrite
    218,   # OpEmitVertex
    219,   # OpEndPrimitive
    4416,  # OpTerminateInvocation
    5380,  # OpDemoteToHelperInvocation
    5294,  # OpEmitMeshTasksEXT
    5295,  # OpSetMeshOutputsEXT
}


class SpirvError(ValueError):
    pass


def split(code):
    """The module's header words and its instructions, each a list of words."""
    if len(code) < 20 or len(code) % 4 != 0:
        raise SpirvError("SPIR-V: not a whole module")
    words = list(struct.unpack(f"<{len(code) // 4}I", code))
    if words[0] != MAGIC:
        raise SpirvError("SPIR-V: not little-endian SPIR-V")
    instructions = []
    at = 5
    while at < len(words):
        count = words[at] >> 16
        if count == 0 or at + count > len(words):
            raise SpirvError("SPIR-V: a damaged instruction")
        instructions.append(words[at:at + count])
        at += count
    return words[:5], instructions


def opcode(instruction):
    return instruction[0] & 0xFFFF


def result_of(instruction):
    """The result id an instruction of a body makes, or None."""
    op = opcode(instruction)
    if op == OP_LABEL:
        return instruction[1]
    if op in NO_RESULT or len(instruction) < 3:
        return None
    return instruction[2]


def operands(instruction):
    """Every word of an instruction that may name a value, its result aside.
    A type or a literal that happens to equal an id only copies a load
    needlessly."""
    if opcode(instruction) == OP_LABEL:
        return []
    if result_of(instruction) is None:
        return instruction[1:]
    return instruction[1:2] + instruction[3:]


def uses(instruction, block):
    """(value, block) of each value an instruction in a block uses: a phi
    uses each of its values in the block the value comes from."""
    if opcode(instruction) == OP_PHI:
        return list(zip(instruction[3::2], instruction[4::2]))
    return [(word, block) for word in operands(instruction)]


def successors(instruction):
    op = opcode(instruction)
    if op == OP_BRANCH:
        return [instruction[1]]
    if op == OP_BRANCH_CONDITIONAL:
        return [instruction[2], instruction[3]]
    if op == OP_SWITCH:
        return [instruction[2]] + instruction[4::2]
    return []


def dominators(entry, edges):
    """Each reachable block's immediate dominator (Cooper, Harvey, Kennedy)."""
    order, seen = [], set()
    stack = [(entry, iter(edges.get(entry, ())))]
    seen.add(entry)
    while stack:
        block, following = stack[-1]
        nxt = next(following, None)
        if nxt is None:
            order.append(block)
            stack.pop()
        elif nxt not in seen:
            seen.add(nxt)
            stack.append((nxt, iter(edges.get(nxt, ()))))
    order.reverse()
    index = {b: i for i, b in enumerate(order)}
    preds = {b: [] for b in order}
    for b in order:
        for s in edges.get(b, ()):
            if s in preds:
                preds[s].append(b)
    idom = {entry: entry}
    changed = True
    while changed:
        changed = False
        for b in order[1:]:
            done = [p for p in preds[b] if p in idom]
            new = done[0]
            for p in done[1:]:
                a, c = p, new
                while a != c:
                    while index[a] > index[c]:
                        a = idom[a]
                    while index[c] > index[a]:
                        c = idom[c]
                new = a
            if idom.get(b) != new:
                idom[b] = new
                changed = True
    return idom


def dominates(idom, a, b):
    while True:
        if a == b:
            return True
        if b not in idom or idom[b] == b:
            return False
        b = idom[b]


def copy_loop_loads(code):
    """The module with each load or storage texture read that SPIRV-Cross would
    read too late copied, and the number copied."""
    header, instructions = split(code)
    values, pointers = set(), {}
    first_function = None
    for at, instruction in enumerate(instructions):
        op = opcode(instruction)
        if op in (OP_TYPE_BOOL, OP_TYPE_INT, OP_TYPE_FLOAT):
            values.add(instruction[1])
        elif op in (OP_TYPE_VECTOR, OP_TYPE_MATRIX, OP_TYPE_ARRAY):
            if instruction[2] in values:
                values.add(instruction[1])
        elif op == OP_TYPE_STRUCT and all(member in values for member in instruction[2:]):
            values.add(instruction[1])
        elif op == OP_TYPE_POINTER:
            pointers.setdefault((instruction[2], instruction[3]), instruction[1])
        elif op == OP_FUNCTION and first_function is None:
            first_function = at
    writes = any(opcode(instruction) == OP_IMAGE_WRITE for instruction in instructions)
    bound = header[3]
    copied = []  # (instruction index, load)
    at = first_function if first_function is not None else len(instructions)
    while at < len(instructions):
        if opcode(instructions[at]) != OP_FUNCTION:
            at += 1
            continue
        end = at
        while opcode(instructions[end]) != OP_FUNCTION_END:
            end += 1
        copied += loads_to_copy(instructions, at, end, values)
        copied += [(at, read) for read in range(at, end)
                   if writes and opcode(instructions[read]) == OP_IMAGE_READ and
                   instructions[read][1] in values]
        at = end + 1
    if not copied:
        return code, 0
    added_types, variables = [], {}
    loads = {}
    for function_at, load_at in copied:
        load = instructions[load_at]
        kind = load[1]
        pointer = pointers.get((STORAGE_FUNCTION, kind))
        if pointer is None:
            pointer = bound
            bound += 1
            pointers[(STORAGE_FUNCTION, kind)] = pointer
            added_types.append([(4 << 16) | OP_TYPE_POINTER, pointer, STORAGE_FUNCTION, kind])
        copy, value = bound, bound + 1
        bound += 2
        variables.setdefault(function_at, []).append(
            [(4 << 16) | OP_VARIABLE, pointer, copy, STORAGE_FUNCTION])
        loads[load_at] = [
            [load[0], kind, value] + load[3:],
            [(3 << 16) | OP_STORE, copy, value],
            [(4 << 16) | OP_LOAD, kind, load[2], copy],
        ]
    out = []
    first_label = {}
    for function_at in variables:
        label = function_at
        while opcode(instructions[label]) != OP_LABEL:
            label += 1
        first_label[label] = function_at
    for at, instruction in enumerate(instructions):
        if at == first_function:
            out += added_types
        if at in loads:
            out += loads[at]
            continue
        out.append(instruction)
        if at in first_label:
            out += variables[first_label[at]]
    header = header[:3] + [bound] + header[4:]
    words = header + [w for instruction in out for w in instruction]
    return struct.pack(f"<{len(words)}I", *words), len(copied)


def loads_to_copy(instructions, start, end, values):
    """(function start, load index) of each load in a function to copy."""
    block_of, edges, merges = {}, {}, {}
    entry = current = None
    for at in range(start, end):
        instruction = instructions[at]
        op = opcode(instruction)
        if op == OP_LABEL:
            current = instruction[1]
            entry = current if entry is None else entry
            edges[current] = []
        if current is None:
            continue
        block_of[at] = current
        if op == OP_LOOP_MERGE:
            merges[current] = instruction[1]
        edges[current] += successors(instruction)
    if not merges:
        return []
    idom = dominators(entry, edges)
    loops = {block: {header for header, merge in merges.items()
                     if dominates(idom, header, block) and not dominates(idom, merge, block)}
             for block in edges}
    used_in, made_from = {}, {}
    for at, current in block_of.items():
        result = result_of(instructions[at])
        for value, block in uses(instructions[at], current):
            used_in.setdefault(value, set()).update(loops.get(block, ()))
            if result is not None:
                made_from.setdefault(value, set()).add(result)
    found = []
    for at, current in block_of.items():
        load = instructions[at]
        if opcode(load) != OP_LOAD or load[1] not in values:
            continue
        reached, pending = {load[2]}, [load[2]]
        while pending:
            value = pending.pop()
            if used_in.get(value, set()) - loops[current]:
                found.append((start, at))
                break
            fresh = made_from.get(value, set()) - reached
            reached |= fresh
            pending += fresh
    return found


def assemble(text):
    """A module from `opcode word...` lines, for the self-test."""
    body = []
    for line in filter(str.strip, text.splitlines()):
        parts = [int(p) for p in line.split()]
        body.append([((len(parts)) << 16) | parts[0]] + parts[1:])
    bound = 1 + max(w for i in body for w in i[1:]) if body else 1
    words = [MAGIC, 0x10000, 0, bound, 0] + [w for i in body for w in i]
    return struct.pack(f"<{len(words)}I", *words)


def undone(copied, count):
    """The module before copy_loop_loads made count copies in it, for the
    self-test: None where a copy is not a value, its one store and its one
    load, with a variable of its type first in the function."""
    header, now = split(copied)
    types = {x[1]: x[2:] for x in now if opcode(x) == OP_TYPE_POINTER}
    out, copies, at = [], {}, 0
    while at < len(now):
        after = now[at + 1:at + 3]
        if (opcode(now[at]) in (OP_LOAD, OP_IMAGE_READ) and len(after) == 2 and
                opcode(after[0]) == OP_STORE and after[0][2] == now[at][2] and
                after[1] == [4 << 16 | OP_LOAD, now[at][1], after[1][2], after[0][1]]):
            copies[after[0][1]] = now[at][1]
            out.append([*now[at][:2], after[1][2], *now[at][3:]])
            at += 3
        else:
            out.append(now[at])
            at += 1
    ids = [word for x in out for word in x[1:]]
    for copy, kind in copies.items():
        variable = next((x for x in out if opcode(x) == OP_VARIABLE and x[2] == copy), None)
        if (variable is None or ids.count(copy) != 1 or
                types.get(variable[1]) != [STORAGE_FUNCTION, kind] or
                opcode(out[out.index(variable) - 1]) not in (OP_LABEL, OP_VARIABLE)):
            return None
        out.remove(variable)
    # A pointer type the copies added stands last before the function, unused now.
    first = next(at for at, x in enumerate(out) if opcode(x) == OP_FUNCTION)
    while opcode(out[first - 1]) == OP_TYPE_POINTER:
        pointer = out.pop(first - 1)[1]
        first -= 1
        if any(opcode(x) == OP_VARIABLE and x[1] == pointer for x in out):
            return None
    if len(copies) != count or header[3] <= max(copies):
        return None
    header[3] = 1 + max(word for x in out for word in x[1:])
    return struct.pack(f"<{5 + sum(map(len, out))}I", *header, *(w for x in out for w in x))


# A function that loads variable 10 into 11, loops, reads 11 (or what `before`
# made of it) in the loop and then stores 10. Ids: 1 float, 2 its Function
# pointer, 3 void, 4 the function's type, 5 bool, 6 a constant, 7 the
# function, 20 to 26 its blocks: the entry, the loop's header, body, way out
# and continue block, and the merge block.
SELF_TEST = """
    22 1 32
    20 5
    {types}
    32 2 7 {kind}
    19 3
    33 4 3
    43 1 6 0
    41 5 8
    54 3 7 0 4
    248 20
    59 2 10 7
    61 {kind} 11 10
    {before}
    249 22
    248 22
    246 26 25 0
    250 8 23 24
    248 23
    {body}
    62 10 12
    249 25
    248 24
    249 26
    248 25
    249 22
    248 26
    {after}
    253
    56
"""


def self_test():
    use = "129 1 12 11 6"
    made = "129 1 12 6 6"
    # What the case is, how many loads it copies, and its module's parts.
    cases = [
        ("a load read in a later loop", 1, {"body": use}),
        ("a load read only before the loop", 0, {"before": "129 1 13 11 6", "body": made}),
        ("a load read only after the loop", 0, {"body": made, "after": "129 1 13 11 6"}),
        ("a load no one reads", 0, {"body": made}),
        ("a value made from the load before the loop", 1,
         {"before": "129 1 14 11 6", "body": "129 1 12 14 6"}),
        ("a value two steps from the load", 1,
         {"before": "129 1 14 11 6\n129 1 15 14 6", "body": "129 1 12 15 6"}),
        ("a phi after the loop, from a block in it", 1,
         {"body": made, "after": "245 1 13 11 24"}),
        ("a phi after the loop, from a block outside it", 0,
         {"body": made, "after": "245 1 13 11 20"}),
        ("a load inside the loop that reads it", 0, {"body": "61 1 13 10\n129 1 12 13 6"}),
        ("a store of the load, which makes no result", 1, {"body": made + "\n62 10 11"}),
        ("a vector", 1, {"types": "23 30 1 4", "kind": 30, "body": "81 1 12 11 0"}),
        ("a matrix", 1, {"types": "23 30 1 4\n24 31 30 4", "kind": 31, "body": "81 1 12 11 0"}),
        ("an array", 1, {"types": "28 30 1 6", "kind": 30, "body": "81 1 12 11 0"}),
        ("a struct of an array", 1,
         {"types": "28 30 1 6\n30 31 1 30", "kind": 31, "body": "81 1 12 11 0"}),
        ("a struct with a pointer", 0,
         {"types": "32 32 12 1\n30 31 1 32", "kind": 31, "body": "81 1 12 11 0"}),
    ]
    # Textures 40 and 41, of the pointer type 32; `61 30 9 40` loads one, 98
    # reads it and 99 writes it.
    image = {"types": "25 30 1 1 0 0 0 2 3\n23 31 1 4\n32 32 0 30\n59 32 40 0\n59 32 41 0",
             "body": made}
    read, write = "61 30 9 40\n98 31 13 9 6\n", "61 30 16 {}\n99 16 6 6"
    cases += [
        ("a read of a texture written later", 1, {**image, "before": read + write.format(40)}),
        ("a read of a texture written through another variable", 1,
         {**image, "before": read + write.format(41)}),
        ("a read before a write in a loop", 1,
         {**image, "body": read + write.format(40) + "\n" + made}),
        ("two reads, one in a loop", 2,
         {**image, "before": read + write.format(40), "body": "98 31 14 9 6\n" + made}),
        ("a read with no write", 0, {**image, "before": read}),
    ]
    wrong = 0
    for name, wanted, parts in cases:
        blank = {"types": "", "kind": 1, "before": "", "body": "", "after": ""}
        module = assemble(SELF_TEST.format(**{**blank, **parts}))
        copied, count = copy_loop_loads(module)
        ok = count == wanted and (undone(copied, count) if count else copied) == module
        if not ok:
            wrong += 1
            print(f"self-test: {name}: {count} copied, {wanted} wanted, or a wrong rewrite",
                  file=sys.stderr)
    print(f"self-test: {len(cases) - wrong} of {len(cases)} cases right")
    return 1 if wrong else 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        sys.exit(self_test())
    print("usage: spirv_loads.py --self-test", file=sys.stderr)
    sys.exit(2)
