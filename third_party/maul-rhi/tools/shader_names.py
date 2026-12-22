#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# Renames what a shader names like something its text needs, for
# tools/mrhi_msl.py and tools/mrhi_dxil.py. SPIRV-Cross writes the names the
# SPIR-V carries, and renames only variables, functions, types and members
# that its own lists hold. So a value named `mix` hides Metal's mix from the
# rest of its block, and Metal refuses the text. A function named `saturate`
# is worse in HLSL: DXC calls its own in its place and says nothing.
#
# What a name hides is read from the text itself. The module is crossed twice,
# once as it is and once with every name replaced by a mark that says whose it
# is. The two texts are the same but for the names, so each word of the first
# is known to be the shader's or the language's, and a walk through its scopes
# finds:
# - a name of a block, a parameter or a member that hides a word the text
#   uses after it;
# - a name of the whole text that the text also uses as the language's;
# - a name the language takes nowhere, or not for the whole text, by the
#   lists measured from the compilers (tools/shader_words.py).
# Each gets another name in the SPIR-V that is crossed, and the text is made
# and read again until nothing is found. A module with no such name is
# crossed as it is, so its text keeps its bytes. The container's SPIR-V is
# never changed, and bindings are found by number, not by name. An entry
# point's name is what a program asks for, so one that clashes is refused.
#
# usage: shader_names.py --self-test

import os
import re
import struct
import subprocess
import sys

import shader_words

OP_NAME = 5
OP_MEMBER_NAME = 6
OP_ENTRY_POINT = 15
# The most times a text is made again: each pass renames all it finds, and
# a new name is one the text does not have.
PASSES = 8

# The mark of an id's name and of a member's.
MARK = re.compile(r"mrhiN(\d+)(?:m(\d+))?x")
TOKEN = re.compile(r"[A-Za-z_]\w*|\.?\d(?:[eEpP][+-]|[\w.])*|->|::|\[\[|\S")
WORD = re.compile(r"[A-Za-z_]\w*")


class NameClash(ValueError):
    pass


class Language:
    """A target's names (tools/shader_words.py)."""

    def __init__(self, title, words, names, functions):
        self.title = title
        self.words = words
        self.names = names
        self.functions = functions
        self.all = words | names | functions


METAL = Language("Metal", shader_words.METAL_WORDS, shader_words.METAL_NAMES,
                 shader_words.METAL_FUNCTIONS)
HLSL = Language("HLSL", shader_words.HLSL_WORDS, shader_words.HLSL_NAMES,
                shader_words.HLSL_FUNCTIONS)


def words_of(text):
    raw = text.encode("utf-8") + b"\0"
    raw += b"\0" * (-len(raw) % 4)
    return list(struct.unpack(f"<{len(raw) // 4}I", raw))


def text_of(words):
    return struct.pack(f"<{len(words)}I", *words).split(b"\0", 1)[0].decode("utf-8", "replace")


def named(code, change):
    """The module with each name replaced by what change gives for its id,
    its member (None for the id's own) and its text; None keeps it."""
    words = struct.unpack(f"<{len(code) // 4}I", code)
    out = list(words[:5])
    at = 5
    while at < len(words):
        count = words[at] >> 16
        if count == 0 or at + count > len(words):
            raise NameClash("SPIR-V: a damaged instruction")
        opcode = words[at] & 0xFFFF
        head = {OP_NAME: 2, OP_MEMBER_NAME: 3}.get(opcode)
        new = None
        if head is not None and count > head:
            member = words[at + 2] if opcode == OP_MEMBER_NAME else None
            old = text_of(words[at + head:at + count])
            new = change(words[at + 1], member, old) if old else None
        if new is None:
            out += words[at:at + count]
        else:
            body = list(words[at + 1:at + head]) + words_of(new)
            out += [(len(body) + 1) << 16 | opcode] + body
        at += count
    return struct.pack(f"<{len(out)}I", *out)


def marked(code):
    return named(code, lambda ident, member, _:
                 f"mrhiN{ident}x" if member is None else f"mrhiN{ident}m{member}x")


def tokens(text):
    """The text's tokens, without comments and preprocessor lines."""
    text = re.sub(r"/\*.*?\*/|//[^\n]*", " ", text, flags=re.S)
    text = re.sub(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", " ", text, flags=re.M)
    return TOKEN.findall(text)


def owner(mark):
    """Whose a word is, from the text with the marks: an id and its member,
    or None for the language's or SPIRV-Cross's own."""
    found = MARK.search(mark)
    if found is None:
        return None
    member = found.group(2)
    return int(found.group(1)), None if member is None else int(member)


class Scope:
    def __init__(self, kind):
        self.kind = kind
        self.names = {}


class Walk:
    """One walk through a text's scopes, which leaves in clashes the owner
    of each name to change, with its word, and in refused the entry point's
    name when it clashes."""

    def __init__(self, text, marks, language, entry):
        self.words = tokens(text)
        self.marks = tokens(marks)
        self.language = language
        self.entry = entry
        self.clashes = {}
        self.refused = entry if entry in language.words else None
        self.entry_met = False
        self.scopes = [Scope("text")]
        # What the next brace opens, and the parentheses open in a
        # declaration of the whole text.
        self.next = "block"
        self.parens = 0

    def aligned(self):
        """Whether the two texts are the same but for the names."""
        return (len(self.words) == len(self.marks) and
                all(a == b or owner(b) is not None for a, b in zip(self.words, self.marks)))

    def clash(self, whose, word):
        self.clashes.setdefault(whose, word)

    def declare(self, at, whose, word):
        scope = self.scopes[-1]
        scope.names.setdefault(word, []).append(whose)
        if word in self.language.words:
            self.clash(whose, word)
        elif scope.kind == "text":
            function = self.words[at + 1:at + 2] == ["("]
            if word in self.language.names or (function and word in self.language.functions):
                self.clash(whose, word)

    def meet_own(self, at, whose, word):
        """A word of the shader's: its declaration, or a use of it that
        another of its names may hide."""
        for depth in range(len(self.scopes) - 1, -1, -1):
            holders = self.scopes[depth].names.get(word)
            if holders is None:
                continue
            if whose in holders:
                return
            if any(whose in scope.names.get(word, ()) for scope in self.scopes[:depth]):
                self.clash(holders[-1], word)
                return
            break
        self.declare(at, whose, word)

    def meet_other(self, word):
        """A word of the language's: hidden by the innermost of the
        shader's names like it, or by the entry point's, unless both are
        functions, between which the parameters choose."""
        for scope in reversed(self.scopes):
            if word in scope.names:
                self.clash(scope.names[word][-1], word)
                return
        if self.entry_met and word == self.entry and word not in self.language.functions:
            self.refused = word

    def skip(self, at, start, end):
        """Where the bracket opened at a token ends."""
        depth = 0
        for i in range(at, len(self.words)):
            depth += (self.words[i] in start) - (self.words[i] in end)
            if depth == 0:
                return i
        return len(self.words)

    def opens(self):
        kind = self.next
        self.next = "block"
        # A cbuffer's members are names of the whole text.
        self.scopes.append(self.scopes[0] if kind == "cbuffer" else Scope(kind))

    def closes(self):
        if len(self.scopes) > 1:
            self.scopes.pop()
        if len(self.scopes) > 1 and self.scopes[-1].kind == "parameters":
            self.scopes.pop()

    def walk(self):
        at = 0
        while at < len(self.words):
            word = self.words[at]
            before = self.words[at - 1] if at > 0 else ""
            outside = len(self.scopes) == 1
            in_body = self.scopes[-1].kind == "block"
            if word == "[[":
                # An attribute, closed by two brackets.
                at = self.attribute_end(at)
            elif word == "[" and not re.match(r"[\w\])]", before):
                at = self.skip(at, "[", "]")
            elif word == "__attribute__":
                at = self.skip(at + 1, "(", ")")
            elif word == ":" and not in_body:
                # A semantic, a register or a packing.
                at += 1
                if self.words[at + 1:at + 2] == ["("]:
                    at = self.skip(at + 1, "(", ")")
            elif word == "(" and outside and WORD.fullmatch(before):
                self.scopes.append(Scope("parameters"))
                self.parens = 1
            elif word in "()" and self.scopes[-1].kind == "parameters":
                self.parens += 1 if word == "(" else -1
                # Only a function's parameters stay, for its body; the rest
                # is a constant's value.
                if self.parens == 0 and self.words[at + 1:at + 2] not in (["{"], [":"]):
                    self.scopes.pop()
            elif word == "{":
                self.opens()
            elif word == "}":
                self.closes()
            elif word == ";":
                self.next = "block"
            elif word in ("struct", "cbuffer", "tbuffer"):
                self.next = "struct" if word == "struct" else "cbuffer"
            elif WORD.fullmatch(word) and before not in (".", "->"):
                whose = owner(self.marks[at])
                if whose is None and word == self.entry and outside:
                    self.entry_met = True
                elif whose is None:
                    self.meet_other(word)
                else:
                    self.meet_own(at, whose, word)
            at += 1
        return self

    def attribute_end(self, at):
        depth = 2
        while depth > 0 and at + 1 < len(self.words):
            at += 1
            depth += {"[": 1, "[[": 2, "]": -1}.get(self.words[at], 0)
        return at


def clashes(text, marks, language, entry=None):
    """What a text's names hide, by owner. A text that changes with its
    names cannot be read this way: then every name the language also has,
    in its lists or in the text, counts."""
    walk = Walk(text, marks, language, entry)
    if walk.aligned():
        walk.walk()
    else:
        walk.clashes = {None: language.all | {w for w in walk.marks if owner(w) is None}}
    if walk.refused is not None:
        raise NameClash(f"the entry point {walk.refused} is named like something of "
                        f"{language.title}'s that its text needs; give it another name")
    return walk.clashes


def free_name(word, taken):
    """A name like the word that nothing has."""
    name = word.rstrip("_") + "_"
    while name in taken:
        name += "x_"
    taken.add(name)
    return name


def plain(name):
    """A name as SPIRV-Cross writes it: without a function's signature."""
    return re.sub(r"\W", "_", name.split("(", 1)[0])


def written(text, marks, ident):
    """The name a text gives an id, or None when it does not name it or the
    id has none."""
    words, marks = tokens(text), tokens(marks)
    if len(words) != len(marks):
        raise NameClash("the text changes with its names, so no name can be found in it")
    return next((word for word, mark in zip(words, marks) if owner(mark) == (ident, None)), None)


def crossing(folder, options):
    """What makes a module's text with spirv-cross and its options, in files
    of its own in the folder."""
    module = os.path.join(folder, "crossed.spv")
    output = os.path.join(folder, "crossed.txt")

    def cross(code):
        with open(module, "wb") as f:
            f.write(code)
        result = subprocess.run(["spirv-cross", module, *options, "--output", output],
                                capture_output=True, text=True)
        if result.returncode != 0:
            raise RuntimeError(f"spirv-cross failed:\n{result.stdout}{result.stderr}")
        # spirv-cross on Windows ends its lines with CRLF; reading makes them
        # LF, so that a container's bytes are the same wherever it is cooked.
        with open(output, encoding="utf-8") as f:
            return f.read()
    return cross


def clear(code, cross, language, entry=None):
    """The module's text, made by cross from a module, with every clashing
    name replaced, and the same text with the marks."""
    for _ in range(PASSES):
        text = cross(code)
        marks = cross(marked(code))
        found = clashes(text, marks, language, entry)
        if not found:
            return text, marks
        taken = set(tokens(text)) | language.all
        if None in found:
            new = {word: free_name(word, taken) for word in sorted(found[None])}
            changed = named(code, lambda ident, member, old: new.get(plain(old)))
            # What is left is a text no name of the shader's clashes in.
            if changed == code:
                return text, marks
        else:
            new = {whose: free_name(word, taken) for whose, word in sorted(
                found.items(), key=lambda one: (one[0][0], one[0][1] or 0))}
            changed = named(code, lambda ident, member, old: new.get((ident, member)))
        code = changed
    raise NameClash(f"a name still clashes with one of {language.title}'s after {PASSES} tries")


# Each case: what it shows, the target, the entry point, the ids' names, a
# text with @N where the shader's name of id N stands, and the names wanted
# after. A name in a text without @ is the target's own.
SELF_TEST = [
    ("no clash", "METAL", "cs", {1: "tint", 2: "blend"},
     "float @2(float @1) { return mix(@1, 2.0, 0.5); }", {}),
    ("a value that hides a function used after it", "METAL", "cs", {1: "f", 2: "level"},
     "float4 @1(float p) { float @2 = p; return t.sample(s, p, level(@2)); }", {2: "level_"}),
    ("a value like a function that nothing uses", "METAL", "cs", {1: "f", 2: "level"},
     "float @1(float p) { float @2 = p; return @2; }", {}),
    ("a value in a block that ended", "METAL", "cs", {1: "f", 2: "mix"},
     "float @1(float p) { { float @2 = p; } return mix(p, p, p); }", {}),
    ("a parameter that hides a function", "METAL", "cs", {1: "f", 2: "as_type"},
     "uint @1(float @2) { return as_type<uint>(@2); }", {2: "as_type_"}),
    ("a parameter of a function that ended", "METAL", "cs", {1: "f", 2: "mix", 3: "g"},
     "float @1(float @2) { return @2; } float @3(float p) { return mix(p, p, p); }", {}),
    ("a member read after a dot", "METAL", "cs", {1: "S", 2: "mix", 3: "f"},
     "struct @1 { float @2; }; float @3(@1 s) { return mix(s.@2, 1.0, 0.5); }", {}),
    ("a member that hides the type of the next", "METAL", "cs", {1: "S", 2: "float2", 3: "b"},
     "struct @1 { float4 @2; float2 @3; };", {2: "float2_"}),
    ("a value that hides the shader's own function", "METAL", "cs", {1: "add", 2: "f", 3: "add"},
     "float @1(float p) { return p; } float @2(float p) { float @3 = p; return @1(@3); }",
     {3: "add_"}),
    ("a keyword", "METAL", "cs", {1: "f", 2: "kernel"},
     "float @1(float @2) { return @2; }", {2: "kernel_"}),
    ("a function with a target function's parameters", "METAL", "cs", {1: "popcount"},
     "int @1(thread const int& v) { return v; }", {1: "popcount_"}),
    ("a function with other parameters", "METAL", "cs", {1: "rotate"},
     "float2 @1(thread const float2& v, thread const float& a) { return v * a; }",
     {1: "rotate_"}),
    ("a function Metal has for float4 only", "METAL", "cs", {1: "pack_float_to_unorm4x8"},
     "uint @1(thread const float4& v) { return 1u; }", {1: "pack_float_to_unorm4x8_"}),
    ("a function neither language has", "HLSL", None, {1: "rotate"},
     "float2 @1(float2 v, float a) { return v * a; }", {}),
    ("an entry point named like a function", "METAL", "clamp", {1: "f"},
     "kernel void clamp(uint i) {} float @1(float p) { return clamp(p, p, p); }", {}),
    ("a type named like a function", "METAL", "cs", {1: "clamp"},
     "struct @1 { float a; };", {1: "clamp_"}),
    ("a new name that is taken", "METAL", "cs", {1: "f", 2: "mix", 3: "mix_"},
     "float @1(float @2, float @3) { return mix(@2, @3, 0.5); }", {2: "mix_x_"}),
    ("a constant's value in parentheses", "METAL", "cs", {1: "c", 2: "f", 3: "mix"},
     "constant float @1 = float(1.0) * 2.0; float @2(float p) { float @3 = p; return @3; }", {}),
    ("an entry point named like a type its text needs", "METAL", "float4", {1: "f"},
     "kernel void float4(uint i) {} float4 @1(float p) { return float4(p); }", None),
    ("an entry point named like a keyword", "METAL", "kernel", {}, "kernel void kernel0() {}",
     None),
    ("a value in HLSL", "HLSL", None, {1: "f", 2: "lerp"},
     "float @1(float p) { float @2 = p; return lerp(@2, p, 0.5f); }", {2: "lerp_"}),
    ("a function HLSL has too", "HLSL", None, {1: "saturate"},
     "float @1(float v) { return v * 3.0f; }", {1: "saturate_"}),
    ("a name in a cbuffer", "HLSL", None, {1: "B", 2: "lerp", 3: "f"},
     "cbuffer @1 : register(b0) { float @2 : packoffset(c0); }; "
     "float @3(float p) { return lerp(p, p, p); }", {2: "lerp_"}),
]


def module_of(names):
    """A module of names alone."""
    words = [0x07230203, 0x00010000, 0, 99, 0]
    for ident, name in names.items():
        body = [ident] + words_of(name)
        words += [(len(body) + 1) << 16 | OP_NAME] + body
    return struct.pack(f"<{len(words)}I", *words)


def names_of(code):
    names = {}

    def note(ident, member, old):
        names[ident] = old
    named(code, note)
    return names


def self_test():
    """Whether each case gives the names it wants, a text that changes
    with its names is still cleared, and the table was measured with what
    the cook uses."""
    import mrhi_msl
    import shader_tools
    wrong = 0
    for what, target, entry, names, text, wanted in SELF_TEST:
        def cross(code, text=text):
            found = names_of(code)
            return re.sub(r"@(\d+)", lambda m: found[int(m.group(1))], text)
        after = None if wanted is None else {**names, **wanted}
        try:
            got, marks = clear(module_of(names), cross, globals()[target], entry)
            right = after is not None and got == cross(module_of(after))
            right = right and all(written(got, marks, i) == name for i, name in after.items())
        except NameClash as error:
            got, right = error, wanted is None
        if not right:
            wrong += 1
            print(f"self-test: {what}: {got}", file=sys.stderr)

    def uneven(code):
        name = names_of(code)[1]
        extra = "float a = 1.0; " if name.startswith("mrhi") else ""
        return f"{extra}float f(float {name}) {{ return mix({name}, 1.0, 0.5); }}"
    if clear(module_of({1: "mix"}), uneven, METAL)[0] != uneven(module_of({1: "mix_"})):
        wrong += 1
        print("self-test: a text that changes with its names is not cleared", file=sys.stderr)
    # A newer compiler may have names the table does not.
    versions = f"MSL {mrhi_msl.MSL_VERSION} and {mrhi_msl.HEAP_MSL_VERSION}"
    for half, used, measured in (
            ("hlsl", shader_tools.PINNED["dxc"], shader_words.HLSL_MEASURED[0]),
            ("metal", versions, shader_words.METAL_MEASURED[0])):
        if used != measured:
            wrong += 1
            print(f"self-test: the cook uses {used}, and tools/shader_words.py was measured with "
                  f"{measured}: run tools/gen_shader_words.py {half}", file=sys.stderr)
    cases = len(SELF_TEST) + 3
    print(f"self-test: {cases - wrong} of {cases} cases right")
    return 1 if wrong else 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        sys.exit(self_test())
    print("usage: shader_names.py --self-test", file=sys.stderr)
    sys.exit(2)
