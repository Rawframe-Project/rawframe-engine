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
# copy_late_loads routes each such load through a Function variable of its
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
# slot. So is the value of each call of a function that reads one, itself or by
# a further call: SPIRV-Cross writes a call where its value is used when the
# function stores nothing, and forgets the textures it reads in both languages.
#
# A load is copied as well when a barrier or a function call lies between it
# and a use of its value, where SPIRV-Cross does not drop its expression there.
# It means to at both. But for Metal it makes private and workgroup variables
# locals of the entry point, and then forgets them: at a call always, and at a
# barrier in every other function. So a call that stores such a variable, or
# another invocation's store behind the barrier, shows in a value read before.
# Restrict decorates a storage buffer as nothing else's, which SPIRV-Cross
# takes for changed by neither, in HLSL too. The value of a call of a function
# that loads one of these moves like a load, and is copied like one. A call is
# taken to change every
# variable, whatever it does: a copy too many costs nothing.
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
OP_FUNCTION_CALL = 57
OP_VARIABLE = 59
OP_LOAD = 61
OP_STORE = 62
OP_IMAGE_READ = 98
OP_DECORATE = 71
OP_MEMBER_DECORATE = 72
OP_IMAGE_WRITE = 99
OP_CONTROL_BARRIER = 224
OP_MEMORY_BARRIER = 225
OP_PHI = 245
OP_LOOP_MERGE = 246
OP_LABEL = 248
OP_BRANCH = 249
OP_BRANCH_CONDITIONAL = 250
OP_SWITCH = 251
STORAGE_UNIFORM = 2
STORAGE_WORKGROUP = 4
STORAGE_PRIVATE = 6
STORAGE_FUNCTION = 7
STORAGE_BUFFER = 12
STORAGE_PHYSICAL = 5349
DECORATION_RESTRICT = 19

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


def copy_late_loads(code, metal):
    """The module with each load or storage texture read that SPIRV-Cross would
    read too late in its MSL (metal) or its HLSL copied, and the number
    copied."""
    header, instructions = split(code)
    values, pointers = set(), {}
    storages, restricted = {}, False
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
            storages[instruction[1]] = instruction[2]
        elif op in (OP_DECORATE, OP_MEMBER_DECORATE):
            at_word = 2 if op == OP_DECORATE else 3
            restricted = restricted or instruction[at_word] == DECORATION_RESTRICT
        elif op == OP_FUNCTION and first_function is None:
            first_function = at
    # The storage classes whose loads SPIRV-Cross keeps past a barrier or a
    # call, and the class of each id that is a pointer.
    kept = {STORAGE_PRIVATE, STORAGE_WORKGROUP} if metal else set()
    kept |= {STORAGE_UNIFORM, STORAGE_BUFFER, STORAGE_PHYSICAL} if restricted else set()
    classes = {instruction[2]: storages[instruction[1]] for instruction in instructions
               if len(instruction) > 2 and result_of(instruction) is not None and
               instruction[1] in storages}
    kept_pointers = {pointer for pointer, c in classes.items() if c in kept}
    writes = any(opcode(instruction) == OP_IMAGE_WRITE for instruction in instructions)
    readers = functions_that(instructions, lambda x: opcode(x) == OP_LOAD and
                             x[3] in kept_pointers)
    texel_readers = functions_that(instructions, lambda x: writes and
                                   opcode(x) == OP_IMAGE_READ)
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
        copied += loads_to_copy(instructions, at, end, values, kept_pointers, readers)
        copied += [(at, read) for read in range(at, end)
                   if instructions[read][1:2] and instructions[read][1] in values and
                   (at, read) not in copied and
                   (writes and opcode(instructions[read]) == OP_IMAGE_READ or
                    opcode(instructions[read]) == OP_FUNCTION_CALL and
                    instructions[read][3] in texel_readers)]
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


def functions_that(instructions, test):
    """The functions with an instruction that passes the test, and those that
    call one, however deep."""
    found, callers, pending = set(), {}, []
    function = None
    for instruction in instructions:
        op = opcode(instruction)
        if op == OP_FUNCTION:
            function = instruction[2]
        elif function is None:
            continue
        elif op == OP_FUNCTION_CALL:
            callers.setdefault(instruction[3], set()).add(function)
        elif test(instruction):
            pending.append(function)
    while pending:
        function = pending.pop()
        if function not in found:
            found.add(function)
            pending += callers.get(function, ())
    return found


def reach(edges, starts, wall):
    """The blocks that control reaches from any of starts, starts among them,
    without entering the block wall."""
    found, pending = set(), [block for block in starts if block != wall]
    while pending:
        block = pending.pop()
        if block not in found:
            found.add(block)
            pending += [s for s in edges.get(block, ()) if s != wall]
    return found


def late_uses(edges, separators, places, block, at):
    """Whether a use, of those at places (block, index), comes after a barrier
    or a call, of separators, that comes after the load at an index of a
    block. Coming back to the load's block, control loads anew."""
    after = reach(edges, edges[block], block)
    passed = [(b, i) for b, i in separators if b in after or (b == block and i > at)]
    if not passed:
        return False
    beyond = reach(edges, [s for b, _ in passed for s in edges[b]], block)
    return any(b in beyond or any(b == other and i > j for other, j in passed)
               for b, i in places)


def loads_to_copy(instructions, start, end, values, kept, readers):
    """(function start, index) of each load or call in a function to copy;
    kept are the pointers whose loads SPIRV-Cross keeps past a barrier or a
    call, and readers the functions that load one."""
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
    separators = [(block, at) for at, block in block_of.items() if opcode(instructions[at]) in
                  (OP_CONTROL_BARRIER, OP_MEMORY_BARRIER, OP_FUNCTION_CALL)]
    if not merges and not separators:
        return []
    idom = dominators(entry, edges)
    loops = {block: {header for header, merge in merges.items()
                     if dominates(idom, header, block) and not dominates(idom, merge, block)}
             for block in edges}
    used_in, made_from, used_at = {}, {}, {}
    for at, current in block_of.items():
        result = result_of(instructions[at])
        for value, block in uses(instructions[at], current):
            used_in.setdefault(value, set()).update(loops.get(block, ()))
            # A phi uses its value at the end of the block it comes from.
            phi = opcode(instructions[at]) == OP_PHI
            used_at.setdefault(value, set()).add((block, end if phi else at))
            if result is not None:
                made_from.setdefault(value, set()).add(result)
    found = []
    for at, current in block_of.items():
        load = instructions[at]
        op = opcode(load)
        moves = op == OP_LOAD and load[3] in kept or op == OP_FUNCTION_CALL and load[3] in readers
        if not (op == OP_LOAD or moves) or load[1] not in values:
            continue
        reached, pending = {load[2]}, [load[2]]
        while pending:
            fresh = made_from.get(pending.pop(), set()) - reached
            reached |= fresh
            pending += fresh
        looped = op == OP_LOAD and any(used_in.get(value, set()) - loops[current]
                                       for value in reached)
        places = {place for value in reached for place in used_at.get(value, ())}
        if looped or moves and late_uses(edges, separators, places, current, at):
            found.append((start, at))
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
    """The module before copy_late_loads made count copies in it, for the
    self-test: None where a copy is not a value, its one store and its one
    load, with a variable of its type first in the function."""
    header, now = split(copied)
    types = {x[1]: x[2:] for x in now if opcode(x) == OP_TYPE_POINTER}
    out, copies, at = [], {}, 0
    while at < len(now):
        after = now[at + 1:at + 3]
        if (opcode(now[at]) in (OP_LOAD, OP_IMAGE_READ, OP_FUNCTION_CALL) and len(after) == 2 and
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

# A function that loads variable 10, of a storage class, into 11 and may take
# a branch before its last block. Ids as above, with 20 the entry, 21 the
# branch and 22 the last block, and 30 a function to call.
# Function 30 is what function 7 calls, and function 50 what that may call.
LATE_TEST = """
    {decoration}
    22 1 32
    20 5
    32 2 {storage} 1
    19 3
    33 4 3
    43 1 6 0
    41 5 8
    59 2 10 {storage}
    54 3 50 0 4
    248 51
    {deeper}
    253
    56
    54 3 30 0 4
    248 31
    {called}
    253
    56
    54 3 7 0 4
    248 20
    {before}
    61 1 11 10
    {after}
    247 22 0
    250 8 21 22
    248 21
    {branch}
    249 22
    248 22
    {last}
    253
    56
"""

# A function whose loop loads variable 10 in its body, 23.
LATE_LOOP = """
    22 1 32
    20 5
    32 2 4 1
    19 3
    33 4 3
    43 1 6 0
    41 5 8
    59 2 10 4
    54 3 7 0 4
    248 20
    249 22
    248 22
    246 26 25 0
    250 8 23 26
    248 23
    61 1 11 10
    {body}
    249 25
    248 25
    249 22
    248 26
    253
    56
"""


def late_cases():
    """What each case is, the loads its MSL and its HLSL copy, and its
    module."""
    use, barrier, call = "129 1 12 11 6", "224 6 6 6", "57 3 13 30"
    # A call with a value, and a use of that.
    asked, used = "57 1 15 30", "129 1 16 15 6"
    load, texel, write = "61 1 17 10", "61 60 17 61\n98 1 18 17 6", "99 17 6 6"
    blank = {"decoration": "", "storage": 4, "deeper": "", "called": "", "before": "",
             "after": "", "branch": "", "last": ""}
    parts = [
        ("a use behind a barrier", 1, 0, {"after": f"{barrier}\n{use}"}),
        ("a use behind a memory barrier", 1, 0, {"after": f"225 6 6\n{use}"}),
        ("a use behind a call", 1, 0, {"after": f"{call}\n{use}"}),
        ("a private variable's behind a call", 1, 0, {"storage": 6, "after": f"{call}\n{use}"}),
        ("a function's variable's behind a call", 0, 0,
         {"storage": 7, "after": f"{call}\n{use}"}),
        ("a buffer's behind a barrier", 0, 0, {"storage": 12, "after": f"{barrier}\n{use}"}),
        ("a restricted buffer's behind a barrier", 1, 1,
         {"decoration": "71 10 19", "storage": 12, "after": f"{barrier}\n{use}"}),
        ("a buffer's of a restricted member behind a call", 1, 1,
         {"decoration": "72 40 0 19", "storage": 12, "after": f"{call}\n{use}"}),
        ("a use before the barrier", 0, 0, {"after": f"{use}\n{barrier}"}),
        ("a load behind the barrier", 0, 0, {"before": barrier, "after": use}),
        ("a use by the call itself", 0, 0, {"after": f"{call} 11"}),
        ("a use behind the second of two", 1, 0, {"after": f"{use}\n{barrier}\n62 10 11"}),
        ("a value made before the barrier, used behind it", 1, 0,
         {"after": f"{use}\n{barrier}\n129 1 14 12 6"}),
        ("a use in a later block", 1, 0, {"after": barrier, "last": use}),
        ("a barrier in a branch, a use past it", 1, 0, {"branch": barrier, "last": use}),
        ("a barrier and a use on two ways", 1, 0, {"branch": f"{barrier}\n{use}"}),
        ("a use in the branch before the barrier", 0, 0, {"branch": f"{use}\n{barrier}"}),
        ("a phi's value from a block with a barrier", 1, 0,
         {"branch": barrier, "last": "245 1 13 11 21 6 20"}),
        ("a phi's value from a block without", 0, 0,
         {"branch": barrier, "last": "245 1 13 11 20 6 21"}),
        ("a call that loads, used behind a barrier", 1, 0,
         {"called": load, "after": f"{asked}\n{barrier}\n{used}"}),
        ("a call that loads, used behind another", 1, 0,
         {"called": load, "after": f"{asked}\n{call}\n{used}"}),
        ("a call that calls one that loads", 1, 0,
         {"deeper": load, "called": "57 1 19 50", "after": f"{asked}\n{call}\n{used}"}),
        ("a call that loads a restricted buffer", 1, 1,
         {"decoration": "71 10 19", "storage": 12, "called": load,
          "after": f"{asked}\n{call}\n{used}"}),
        ("a call that loads, used at once", 0, 0,
         {"called": load, "after": f"{asked}\n{used}\n{barrier}"}),
        ("a call that loads nothing", 0, 0, {"after": f"{asked}\n{barrier}\n{used}"}),
        ("a call that loads, without a value", 0, 0,
         {"called": load, "after": f"{call}\n{barrier}\n62 13 6"}),
        ("a call that reads a texture, and a write", 2, 2,
         {"called": texel, "after": f"{asked}\n{write}\n{used}"}),
        ("a call that calls one that reads a texture, and a write", 3, 3,
         {"deeper": texel, "called": "57 1 19 50", "after": f"{asked}\n{write}\n{used}"}),
        ("a call that reads a texture, and no write", 0, 0,
         {"called": texel, "after": f"{asked}\n{barrier}\n{used}"}),
    ]
    cases = [(name, msl, hlsl, LATE_TEST.format(**{**blank, **part}))
             for name, msl, hlsl, part in parts]
    return cases + [
        ("a barrier at the end of a loop's body", 0, 0,
         LATE_LOOP.format(body=f"{use}\n{barrier}")),
        ("a barrier inside a loop's body", 1, 0, LATE_LOOP.format(body=f"{barrier}\n{use}")),
    ]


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
    wrong, modules = 0, []
    for name, wanted, parts in cases:
        blank = {"types": "", "kind": 1, "before": "", "body": "", "after": ""}
        text = SELF_TEST.format(**{**blank, **parts})
        modules.append((name, wanted, wanted, text))
    modules += late_cases()
    for name, msl, hlsl, text in modules:
        module = assemble(text)
        for language, wanted in (("MSL", msl), ("HLSL", hlsl)):
            copied, count = copy_late_loads(module, metal=language == "MSL")
            ok = count == wanted and (undone(copied, count) if count else copied) == module
            if not ok:
                wrong += 1
                print(f"self-test: {name}, {language}: {count} copied, {wanted} wanted, or a "
                      "wrong rewrite", file=sys.stderr)
    print(f"self-test: {2 * len(modules) - wrong} of {2 * len(modules)} right")
    return 1 if wrong else 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        sys.exit(self_test())
    print("usage: spirv_loads.py --self-test", file=sys.stderr)
    sys.exit(2)
