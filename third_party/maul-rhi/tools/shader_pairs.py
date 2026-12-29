#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# Finds the textures an entry point reads through a sampler, and which, for
# tools/mrhi_container.py: WebGPU refuses a pipeline that reads a texture of
# a sample type other than float through a filtering sampler, and a
# reflection does not say which of an entry's slots are used together.
#
# Both modules are read, and the pairs of both count. SPIR-V names an image
# and a sampler at each OpSampledImage; one that only OpImage or a query
# uses reads nothing through the sampler. WGSL is what a browser judges, and
# may hold calls that an optimizer took out of the SPIR-V: its
# textureSample* and textureGather* calls name both.
#
# Each is traced to a variable through the parameters of functions, and in
# SPIR-V through loads, access chains, copies, and variables of a function.
# WGSL lets a texture or a sampler be named only by its variable or by a
# parameter, so no other name can stand for one. A slot that holds a texture
# and its sampler in one is refused, as neither is named then. A pair that names the heap
# has no slot to compare. What cannot be traced is reported, not passed over.
#
# usage: shader_pairs.py --self-test

import os
import re
import struct
import sys

# The set the heaps are read at, which no table is.
HEAP_SET = 4
OP_ENTRY_POINT = 15
OP_TYPE_SAMPLED_IMAGE = 27
# OpTypeArray, OpTypeRuntimeArray and OpTypePointer, by the place of the
# type they hold.
HOLDS = {28: 1, 29: 1, 32: 2}
OP_FUNCTION = 54
OP_FUNCTION_PARAMETER = 55
OP_FUNCTION_CALL = 57
OP_VARIABLE = 59
OP_LOAD = 61
OP_STORE = 62
OP_DECORATE = 71
OP_SAMPLED_IMAGE = 86
OP_PHI = 245
OP_SELECT = 169
DECORATION_BINDING = 33
DECORATION_SET = 34
# OpLoad, OpAccessChain, OpInBoundsAccessChain and OpCopyObject: what they
# give names what their first operand names.
SAME = (OP_LOAD, 65, 66, 83)
# The instructions that read a sampled image through its sampler, sparse
# ones too, and those that pass one on.
SAMPLES = (*range(87, 98), *range(305, 316))
PASSES_ON = (83, OP_PHI, OP_SELECT, OP_FUNCTION_CALL)


class PairError(ValueError):
    pass


class Function:
    """What a function reads and calls. A source is a slot (table, slot),
    the index of a parameter, or None for one that cannot be traced; each
    texture, sampler and argument is a set of them."""

    def __init__(self):
        self.samples = []
        self.calls = []


def pairs_of(functions, name, done):
    """The (texture, sampler) sources a function reads together, itself or
    by a call, in terms of its own parameters."""
    if name in done:
        if done[name] is None:
            raise PairError("a function calls itself")
        return done[name]
    done[name] = None
    function = functions.get(name, Function())
    found = {(t, s) for textures, samplers in function.samples
             for t in textures for s in samplers}
    for callee, arguments in function.calls:
        def given(source, values=arguments):
            if not isinstance(source, int):
                return {source}
            return values[source] if source < len(values) else {None}
        for texture, sampler in pairs_of(functions, callee, done):
            found |= {(t, s) for t in given(texture) for s in given(sampler)}
    done[name] = found
    return found


# SPIR-V.

def instructions(code):
    """The instructions of a module, each its opcode and operands."""
    if len(code) < 20 or len(code) % 4 != 0:
        raise PairError("SPIR-V: not a whole module")
    words = struct.unpack(f"<{len(code) // 4}I", code)
    at = 5
    while at < len(words):
        count = words[at] >> 16
        if count == 0 or at + count > len(words):
            raise PairError("SPIR-V: a damaged instruction")
        yield words[at] & 0xFFFF, words[at + 1:at + count]
        at += count


class Module:
    """What of a SPIR-V module says where a texture or a sampler comes
    from."""

    def __init__(self, code):
        self.sets, self.slots = {}, {}
        self.entries = {}
        self.parameters = {}  # by id, its place in its function
        self.made = {}  # by id, the ids it stands for
        self.stored = {}  # by a function's variable, the ids stored to it
        self.bodies = {}
        self.types = {}  # by id, the type it is, or that it holds
        self.variables = {}  # by id, its type
        self.read = set()  # the sampled images read through their sampler
        body, place = [], 0
        for opcode, operands in instructions(code):
            if opcode == OP_ENTRY_POINT:
                raw = struct.pack(f"<{len(operands) - 2}I", *operands[2:])
                self.entries[raw.split(b"\0", 1)[0].decode("utf-8", "replace")] = operands[1]
            elif opcode == OP_DECORATE and operands[1] == DECORATION_SET:
                self.sets[operands[0]] = operands[2]
            elif opcode == OP_DECORATE and operands[1] == DECORATION_BINDING:
                self.slots[operands[0]] = operands[2]
            elif opcode == OP_FUNCTION:
                body, place = [], 0
                self.bodies[operands[1]] = body
            elif opcode == OP_FUNCTION_PARAMETER:
                self.parameters[operands[1]] = place
                place += 1
            else:
                self.note(opcode, operands, body)

    def note(self, opcode, operands, body):
        if opcode in HOLDS:
            self.types[operands[0]] = operands[HOLDS[opcode]]
        elif opcode == OP_TYPE_SAMPLED_IMAGE:
            self.types[operands[0]] = None
        elif opcode == OP_VARIABLE:
            self.variables[operands[1]] = operands[0]
        elif opcode in SAME:
            self.made[operands[1]] = operands[2:3]
        elif opcode == OP_PHI:
            self.made[operands[1]] = operands[2::2]
        elif opcode == OP_SELECT:
            self.made[operands[1]] = operands[3:]
        elif opcode == OP_STORE:
            self.stored.setdefault(operands[0], []).append(operands[1])
        elif opcode in (OP_SAMPLED_IMAGE, OP_FUNCTION_CALL):
            body.append((opcode, operands))
        if opcode in SAMPLES or opcode in PASSES_ON:
            self.read.update(operands[2:])

    def refuse_combined(self):
        """Refuses a slot that holds a texture and its sampler in one: no
        kind of slot is both, and no instruction names the two."""
        for ident in sorted(self.slots):
            of = self.variables.get(ident)
            while self.types.get(of) is not None:
                of = self.types[of]
            if of in self.types:
                raise PairError(
                    f"SPIR-V: {self.sets.get(ident, 0)}.{self.slots[ident]} is a texture and a "
                    "sampler in one, as GLSL's sampler2D is. Give the two a slot each, such as a "
                    "texture2D and a sampler")

    def sources(self, ident):
        """Where an id's texture or sampler comes from."""
        found, seen, pending = set(), set(), [ident]
        while pending:
            at = pending.pop()
            if at in seen:
                continue
            seen.add(at)
            if at in self.slots:
                found.add((self.sets.get(at, 0), self.slots[at]))
            elif at in self.parameters:
                found.add(self.parameters[at])
            elif self.made.get(at) or self.stored.get(at):
                pending += [*self.made.get(at, ()), *self.stored.get(at, ())]
            else:
                found.add(None)
        return found


def spirv_pairs(code):
    """Each entry point's pairs of a texture and a sampler."""
    module = Module(code)
    module.refuse_combined()
    functions = {}
    for ident, body in module.bodies.items():
        function = functions[ident] = Function()
        for opcode, operands in body:
            if opcode == OP_FUNCTION_CALL:
                function.calls.append((operands[2], [module.sources(i) for i in operands[3:]]))
            elif operands[1] in module.read:
                function.samples.append((module.sources(operands[2]),
                                         module.sources(operands[3])))
    done = {}
    return {name: pairs_of(functions, ident, done) for name, ident in module.entries.items()}


# WGSL, without its comments.

# What stands for the brackets of a template list once they are found.
LIST, LIST_END = "\x01", "\x02"
OPENING = {"(": ")", "[": "]", "{": "}", LIST: LIST_END}
CLOSING = set(OPENING.values())
BLANK = re.compile(r"\s*")
# What the discovery of template lists reads at once: a literal, whose
# suffix is no name, a name, the operators that hold a = or are two of a
# kind, and any other character.
TOKEN = re.compile(r"(?P<literal>0[xX][\w.]+|\.?\d[\w.]*|(?:true|false)\b)|(?P<name>[^\W\d]\w*)|"
                   r"(?P<other>!=|==|&&|\|\||.)", re.DOTALL)
ATTRIBUTES = r"((?:@\w+\s*(?:\([^)]*\))?\s*)*)"
VARIABLE = re.compile(ATTRIBUTES + rf"\bvar\s*(?:{LIST}[^{LIST_END}]*{LIST_END})?\s*(\w+)\s*:")
FUNCTION = re.compile(ATTRIBUTES + r"\bfn\s+(\w+)\s*\(")
CALL = re.compile(r"\b(\w+)\s*\(")
READS = re.compile(r"textureSample\w*|textureGather\w*")


def closing(text, at):
    """Where the bracket opened at a place closes."""
    depth = 0
    for i in range(at, len(text)):
        depth += (text[i] in OPENING) - (text[i] in CLOSING)
        if depth == 0:
            return i
    raise PairError("WGSL: a bracket is not closed")


def mark_templates(text):
    """The text with the < and > of each template list made LIST and
    LIST_END, by the specification's template list discovery, so that no
    comparison or shift is taken for one."""
    marked = list(text)
    pending = []  # the place and the nesting depth of each < not yet closed
    depth = at = 0
    while at < len(text):
        token = TOKEN.match(text, at)
        at = token.end()
        kind, word = token.lastgroup, token.group()
        if kind == "name":
            at = BLANK.match(text, at).end()
            if text.startswith(("<<", "<="), at):
                at += 2
            elif text.startswith("<", at):
                pending.append((at, depth))
                at += 1
        elif word == ">":
            if pending and pending[-1][1] == depth:
                marked[pending.pop()[0]] = LIST
                marked[token.start()] = LIST_END
            elif text.startswith("=", at):
                at += 1
        elif word in ("(", "["):
            depth += 1
        elif word in (")", "]", "&&", "||"):
            while pending and pending[-1][1] >= depth:
                pending.pop()
            depth = max(depth - 1, 0) if word in (")", "]") else depth
        elif word in ("=", ";", "{", ":"):
            pending.clear()
            depth = 0
    return "".join(marked)


def arguments_of(text):
    """The arguments or parameters between a pair of brackets."""
    found, start, i = [], 0, 0
    while i < len(text):
        if text[i] in OPENING:
            i = closing(text, i)
        elif text[i] == ",":
            found.append(text[start:i])
            start = i + 1
        i += 1
    return [part.strip() for part in [*found, text[start:]] if part.strip()]


def number_of(attributes, name):
    match = re.search(r"@" + name + r"\s*\(\s*(\d+)", attributes)
    return int(match.group(1)) if match else None


def wgsl_function(text, slots, names, parameters):
    """A function by its body: what it samples and calls."""
    def sources(argument):
        while argument.startswith("(") and closing(argument, 0) == len(argument) - 1:
            argument = argument[1:-1].strip()
        if argument in parameters:
            return {parameters.index(argument)}
        return {slots.get(argument)}
    function = Function()
    for match in CALL.finditer(text):
        name = match.group(1)
        if name not in names and not READS.fullmatch(name):
            continue
        arguments = arguments_of(text[match.end():closing(text, match.end() - 1)])
        if name in names:
            function.calls.append((name, [sources(a) for a in arguments]))
            continue
        # textureGather of a color texture names a component first.
        first = 1 if name == "textureGather" and sources(arguments[0]) == {None} else 0
        if len(arguments) < first + 2:
            raise PairError(f"WGSL: {name} without a texture and a sampler")
        function.samples.append((sources(arguments[first]), sources(arguments[first + 1])))
    return function


def wgsl_pairs(text):
    """Each entry point's pairs of a texture and a sampler."""
    text = mark_templates(text)
    slots = {}
    for match in VARIABLE.finditer(text):
        slot = number_of(match.group(1), "group"), number_of(match.group(1), "binding")
        if None not in slot:
            slots[match.group(2)] = slot
    found = list(FUNCTION.finditer(text))
    names = {match.group(2) for match in found}
    functions, entries = {}, []
    for match in found:
        attributes, name = match.groups()
        end = closing(text, match.end() - 1)
        parameters = [re.sub(r"@\w+\s*(?:\([^)]*\))?\s*", "", p).split(":")[0].strip()
                      for p in arguments_of(text[match.end():end])]
        start = text.index("{", end)
        functions[name] = wgsl_function(text[start:closing(text, start) + 1], slots, names,
                                        parameters)
        if re.search(r"@(vertex|fragment|compute)\b", attributes):
            entries.append(name)
    done = {}
    return {name: pairs_of(functions, name, done) for name in entries}


# What else helps with a texture of a sample type.
WAYS_OUT = {
    "unfilterable_float": "If the program binds only formats that can be filtered, make the "
                          "sample type float. Otherwise: ",
    "depth": "For a comparison, make the sampler comparison. Otherwise: ",
}


def problem(pairs, bindings):
    """What is wrong with the pairs of a module's entries, or None: the
    first texture of a sample type other than float that a filtering sampler
    reads, or other than depth that a comparison sampler does, or a pair that
    cannot be traced."""
    for entry in sorted(pairs):
        for texture, sampler in sorted(pairs[entry], key=repr):
            if texture is None or sampler is None:
                return (f"entry {entry} samples a texture or uses a sampler that cannot be "
                        "traced to its variable")
            if HEAP_SET in (texture[0], sampler[0]):
                continue
            kind = bindings.get(sampler, {}).get("sampler")
            sample = bindings.get(texture, {}).get("sample_type")
            if kind == "filtering" and sample != "float":
                return (f"entry {entry} reads texture {texture[0]}.{texture[1]}, of sample type "
                        f"{sample}, through the filtering sampler {sampler[0]}.{sampler[1]}: "
                        "WebGPU refuses that, and a device may not filter it. " +
                        WAYS_OUT.get(sample, "") +
                        "Make the sampler non_filtering and bind one that filters nothing, or "
                        "load the texture without one")
            if kind == "comparison" and sample != "depth":
                return (f"entry {entry} reads texture {texture[0]}.{texture[1]}, of sample type "
                        f"{sample}, through the comparison sampler {sampler[0]}.{sampler[1]}, "
                        "which compares depths alone: make the texture's sample type depth, or "
                        "the sampler another kind")
    return None


# The self-test: modules in the words spirv_loads.assemble reads, an opcode
# and its operands a line. Textures 40 and 41 are at slots 0.0 and 0.1,
# samplers 42 and 43 at 0.2 and 0.3, and texture 44 is the heap's; 10 is the
# entry's function, 20 and 30 others.
HEAD = "\n".join(f"71 {40 + i} 34 {0 if i < 4 else 4}\n71 {40 + i} 33 {i % 4}" for i in range(5))
READ = "61 1 60 {0}\n61 2 61 {1}\n86 3 62 60 61\n88 4 63 62 50 2 51\n"
END = "56\n"


def spirv_refusals():
    """Modules that hold a texture and a sampler in one, 44 by its type."""
    types = "25 80 6 1 0 0 0 1 0\n27 81 80\n28 82 81 50\n29 83 81\n"
    return [(name, f"{types}32 84 0 {held}\n59 84 44 0\n", refused) for name, held, refused in
            (("a texture and a sampler in one", 81, True), ("an array of them", 82, True),
             ("an array of them without an end", 83, True), ("a texture alone", 80, False))]


def refused(find, code):
    try:
        find(code)
    except PairError:
        return True
    return False


def spirv_cases():
    """What each case is, its module's functions and its pairs."""
    def entry(body, others=""):
        return f"54 5 10 0 6\n{body}{END}{others}"
    a, b = (0, 0), (0, 1)
    s, r = (0, 2), (0, 3)
    parameters = "55 7 21\n55 7 22\n"
    called = "54 5 20 0 6\n" + parameters
    return [
        ("a read", entry(READ.format(40, 42)), {(a, s)}),
        ("two reads", entry(READ.format(40, 42) +
                            "61 1 64 41\n61 2 65 43\n86 3 66 64 65\n87 4 67 66 50\n"),
         {(a, s), (b, r)}),
        ("a gather", entry("61 1 60 41\n61 2 61 43\n86 3 62 60 61\n96 4 63 62 50 51\n"), {(b, r)}),
        ("a load alone", entry("61 1 60 40\n95 4 63 60 50\n"), set()),
        ("a load of a sampled image's image",
         entry("61 1 60 40\n61 2 61 42\n86 3 62 60 61\n100 1 63 62\n95 4 64 63 50\n"), set()),
        ("a size of a sampled image", entry("61 1 60 40\n61 2 61 42\n86 3 62 60 61\n"
                                            "105 4 63 62 50\n"), set()),
        ("a call by pointers", entry("57 4 63 20 41 42\n", called + READ.format(21, 22) + END),
         {(b, s)}),
        ("a call by values", entry("61 1 60 40\n61 2 61 43\n57 4 63 20 60 61\n",
                                   called + "86 3 72 21 22\n88 4 73 72 50 2 51\n" + END),
         {(a, r)}),
        ("two calls with others", entry("57 4 63 20 41 42\n57 4 64 20 40 43\n",
                                        called + READ.format(21, 22) + END), {(b, s), (a, r)}),
        ("a call that calls", entry("57 4 63 20 41 42\n",
                                    called + "57 4 73 30 22 21\n" + END +
                                    "54 5 30 0 6\n55 7 31\n55 7 32\n" +
                                    "61 1 80 32\n61 2 81 31\n86 3 82 80 81\n88 4 83 82 50 2 51\n" +
                                    END), {(b, s)}),
        ("a function no one calls", entry("", called + READ.format(40, 42) + END), set()),
        ("a variable of the function",
         entry("59 7 70 7\n61 1 71 41\n62 70 71\n" + READ.format(70, 42)), {(b, s)}),
        ("a choice of two", entry("61 1 60 40\n61 1 61 41\n169 1 64 52 60 61\n61 2 65 42\n"
                                  "86 3 66 64 65\n88 4 67 66 50 2 51\n"), {(a, s), (b, s)}),
        ("the heap's texture", entry("65 7 70 44 50\n" + READ.format(70, 42)), {((4, 0), s)}),
        ("an unknown texture", entry(READ.format(99, 42)), {(None, s)}),
    ]


WGSL_HEAD = """
@group(0) @binding(0) var a : texture_2d<f32>;
@binding(1) @group(0) var b : texture_2d<f32>;
@group(0) @binding(2) var s : sampler;
@group(0) @binding(3) var r : sampler;
@group(1) @binding(0) var<storage, read_write> o : array<vec4<f32>, 4>;
"""


def wgsl_cases():
    a, b = (0, 0), (0, 1)
    s, r = (0, 2), (0, 3)
    read = "fn read(t : texture_2d<f32>, q : sampler, at : vec2f) -> vec4f " \
           "{ return textureSampleLevel(t, q, at, 0); }\n"
    def entry(body, others=""):
        return f"{others}@fragment fn e(@location(0) uv : vec2f) -> @location(0) vec4f {{ {body} }}"
    pick = "const n = 3u;\n" \
           "fn pick(x : u32, t : texture_2d<f32>, q : sampler, y : u32) -> vec4f " \
           "{ return textureSample(t, q, vec2f(f32(x + y))); }\n"
    return [
        ("a read", entry("return textureSample(a, s, uv);"), {(a, s)}),
        ("two reads", entry("return textureSample(a, s, uv) + textureSampleBias(b, r, uv, 1);"),
         {(a, s), (b, r)}),
        ("a load", entry("return textureLoad(a, vec2i(uv), 0);"), set()),
        ("names in brackets", entry("return textureSample((a), ((s)), (uv));"), {(a, s)}),
        ("a gather of a component", entry("return textureGather(1, b, r, uv);"), {(b, r)}),
        ("a gather of a constant's component",
         entry("return textureGather(C + 1, b, r, uv);", "const C = 1;\n"), {(b, r)}),
        ("a gather of depth", entry("return textureGather(b, r, uv);"), {(b, r)}),
        ("a call", entry("return read(b, s, uv);", read), {(b, s)}),
        ("a call before its function", entry("return read(b, s, uv);") + "\n" + read, {(b, s)}),
        ("two calls with others", entry("return read(b, s, uv) + read(a, r, uv);", read),
         {(b, s), (a, r)}),
        ("a call that calls", entry("return twice(s, b, uv);", read +
                                    "fn twice(q : sampler, t : texture_2d<f32>, at : vec2f) "
                                    "-> vec4f { return read(t, q, at); }\n"), {(b, s)}),
        ("a function no one calls", entry("return vec4f(0);", read +
                                          "fn idle() -> vec4f { return read(a, s, vec2f(0)); }\n"),
         set()),
        ("a parameter named like a texture",
         entry("return hide(b, s, uv);", "fn hide(a : texture_2d<f32>, r : sampler, at : vec2f) "
               "-> vec4f { return textureSample(a, r, at); }\n"), {(b, s)}),
        ("a list of types before the names",
         entry("return pick(array<f32, 2>(0, 1), b, s, uv);",
               "fn pick(x : array<f32, 2>, t : texture_2d<f32>, q : sampler, at : vec2f) -> vec4f "
               "{ return textureSample(t, q, at) * x[0]; }\n"), {(b, s)}),
        ("a comparison before the names",
         entry("return pick(uv.x < 1, b, s, uv);",
               "fn pick(x : bool, t : texture_2d<f32>, q : sampler, at : vec2f) -> vec4f "
               "{ return textureSample(t, q, at); }\n"), {(b, s)}),
        ("shifts around the names",
         entry("return pick(1u << 1u, b, s, 8u >> 2u);", pick), {(b, s)}),
        ("shifts of names around the names",
         entry("return pick(n << 1u, b, s, n >> 2u);", pick), {(b, s)}),
        ("comparisons around the names",
         entry("return pick(select(0u, 1u, n < 2u), b, s, select(0u, 1u, n > 2u));", pick),
         {(b, s)}),
        ("a comparison on each side",
         entry("return pair(n <= 1u, b, s, n >= 2u) + pair(n < 1u || n > 3u, a, r, n < 4u);",
               "fn pair(x : bool, t : texture_2d<f32>, q : sampler, y : bool) -> vec4f "
               "{ return textureSample(t, q, vec2f(0)); }\n"), {(b, s), (a, r)}),
        ("a list with a shift in it",
         entry("return pick(array<u32, (1 << 2)>()[n >> 1u], b, s, vec2<u32>(n, 1).x);", pick),
         {(b, s)}),
        ("a list with a comparison in it",
         entry("return pick(array<u32, select(2, 3, 1 > 0)>()[0], b, s, 1u);", pick), {(b, s)}),
        ("lists in lists",
         entry("return pick(array<vec2<u32>, 2>()[0].x, b, s, 1u);", pick), {(b, s)}),
        ("a read among arguments", entry("return max(textureSample(a, s, uv), vec4f(0));"),
         {(a, s)}),
        ("a function named like a read",
         entry("return textureSampleTwice(uv);", "fn textureSampleTwice(at : vec2f) -> vec4f "
               "{ return textureSample(a, s, at); }\n"), {(a, s)}),
        ("an unknown name", entry("return textureSample(z, s, uv);"), {(None, s)}),
    ]


def template_cases():
    """WGSL and where its template lists open and close: the examples of
    the specification, with < and > for a list's and l and g for others."""
    return [(text.replace("l", "<").replace("g", ">"), text) for text in (
        "A<B>", "A ( B < C, D > ( E ) )", "array<vec4<f32>>", "a l b || c g d", "a l b && c g d",
        "a[b l d]g()", "A<BllC>", "A<Bl=C>", "A<(BgC)>", "A<(BgC), D>", "a l= b, c g= d",
        "a = b l c; d g e", "1 l b, c g d", "1f l b, c g d", "true l b, c g d",
        "A<B != C>", "A<B == C>", "v : A<B> = C<D>()", "a ll b, c gg d", "if a l b { c g d }",
        "A\n<B>", "a l b; c g d")]


def problem_cases():
    """What each case is, a pair, its slots' sample type and sampler, and
    whether it is refused."""
    pair = ((0, 1), (0, 2))
    return [(f"{sample} through {kind}", pair, sample, kind,
             (kind == "filtering" and sample != "float") or
             (kind == "comparison" and sample != "depth"))
            for sample in ("float", "unfilterable_float", "depth", "sint", "uint")
            for kind in ("filtering", "non_filtering", "comparison")] + [
        ("a texture of the heap", ((4, 0), (0, 2)), "float", "filtering", False),
        ("a sampler of the heap", ((0, 1), (4, 1)), "uint", "filtering", False),
        ("an untraced texture", (None, (0, 2)), "float", "filtering", True),
        ("an untraced sampler", ((0, 1), None), "float", "filtering", True)]


def self_test():
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from spirv_loads import assemble
    results = []
    for name, text, wanted in spirv_cases():
        module = assemble(f"15 5 10 101\n{HEAD}\n{text}")
        results.append((f"SPIR-V, {name}", spirv_pairs(module), {"e": wanted}))
    for name, text, wanted in wgsl_cases():
        results.append((f"WGSL, {name}", wgsl_pairs(WGSL_HEAD + text), {"e": wanted}))
    for name, text, wanted in spirv_refusals():
        module = assemble(f"15 5 10 101\n{HEAD}\n{text}54 5 10 0 6\n{END}")
        results.append((f"SPIR-V, {name}", refused(spirv_pairs, module), wanted))
    for text, wanted in template_cases():
        got = "".join({LIST: "<", LIST_END: ">", "<": "l", ">": "g"}.get(c, c)
                      for c in mark_templates(text))
        results.append((f"template lists of {text!r}", got, wanted))
    for name, pair, sample, kind, wanted in problem_cases():
        bindings = {(0, 1): {"sample_type": sample}, (0, 2): {"sampler": kind}}
        results.append((name, problem({"e": {pair}}, bindings) is not None, wanted))
    wrong = [(name, got, wanted) for name, got, wanted in results if got != wanted]
    for name, got, wanted in wrong:
        print(f"self-test: {name}: {got}, {wanted} wanted", file=sys.stderr)
    print(f"self-test: {len(results) - len(wrong)} of {len(results)} right")
    return 1 if wrong else 0


if __name__ == "__main__":
    if sys.argv[1:] != ["--self-test"]:
        sys.exit("usage: shader_pairs.py --self-test")
    sys.exit(self_test())
