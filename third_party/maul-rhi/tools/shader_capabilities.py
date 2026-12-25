#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sirac Ozmen
#
# Sorts the capabilities a SPIR-V module declares, for
# tools/mrhi_container.py: Vulkan allows most of them only on a device with
# a certain feature on, and its drivers need not say when one is missing.
# What each needs is from the spirvcapabilities of Vulkan's registry
# (vk.xml), and what the library turns on is in src/vulkan_recipe.c.
#
# A capability is on for every device, or with a feature of the contract, or
# the library neither turns on nor asks for what it needs. The last is refused, unless the
# cook says that its program turns it on (mrhiDeviceVulkanExtensions). One of
# the second kind is refused where the library cannot see that the shader
# needs the feature: it reads the need for 16-bit floats, 64-bit integers and
# subgroups from the capabilities, and for the others from the reflection.
#
# usage: shader_capabilities.py --self-test

import sys

# On for every device: Vulkan 1.3 has them without a feature, or the driver
# turns their feature on for each device it makes.
ALWAYS = {
    0: "Matrix", 1: "Shader", 34: "ImageCubeArray", 35: "SampleRateShading",
    40: "InputAttachment", 43: "Sampled1D", 44: "Image1D", 45: "SampledCubeArray",
    46: "SampledBuffer", 47: "ImageBuffer", 49: "StorageImageExtendedFormats", 50: "ImageQuery",
    51: "DerivativeControl", 52: "InterpolationFunction", 4437: "DeviceGroup",
    5301: "ShaderNonUniform", 5347: "PhysicalStorageBufferAddresses",
    5379: "DemoteToHelperInvocation", 6016: "DotProductInputAll", 6017: "DotProductInput4x8Bit",
    6018: "DotProductInput4x8BitPacked", 6019: "DotProduct",
}
# On with a feature the library reads from the capability itself.
FROM_CODE = {
    9: "Float16", 11: "Int64", 61: "GroupNonUniform", 62: "GroupNonUniformVote",
    63: "GroupNonUniformArithmetic", 64: "GroupNonUniformBallot", 65: "GroupNonUniformShuffle",
    66: "GroupNonUniformShuffleRelative", 68: "GroupNonUniformQuad",
    4433: "StorageBuffer16BitAccess", 4434: "UniformAndStorageBuffer16BitAccess",
}
# On with a feature the library reads from the reflection: the name, and what
# of the reflection asks for it.
VIEWS, HEAP, STORAGE_HEAP = "views", "heap", "storage heap"
FROM_REFLECTION = {
    29: ("SampledImageArrayDynamicIndexing", HEAP),
    30: ("StorageBufferArrayDynamicIndexing", STORAGE_HEAP),
    31: ("StorageImageArrayDynamicIndexing", STORAGE_HEAP),
    55: ("StorageImageReadWithoutFormat", STORAGE_HEAP),
    56: ("StorageImageWriteWithoutFormat", STORAGE_HEAP),
    4439: ("MultiView", VIEWS),
    5302: ("RuntimeDescriptorArray", HEAP),
    5307: ("SampledImageArrayNonUniformIndexing", HEAP),
    5308: ("StorageBufferArrayNonUniformIndexing", STORAGE_HEAP),
    5309: ("StorageImageArrayNonUniformIndexing", STORAGE_HEAP),
}
ASKS = {
    VIEWS: "the builtin view_index of an entry",
    HEAP: "the heap_uses of an entry",
    STORAGE_HEAP: "storage_textures or storage_buffers among the heap_uses of an entry",
}
# Neither turned on nor asked for: the name, for the ones a compiler is
# likely to write. Clustered subgroup operations are among them, since a
# device grants subgroups without them.
NEVER = {
    2: "Geometry", 3: "Tessellation", 10: "Float64", 12: "Int64Atomics", 22: "Int16",
    25: "ImageGatherExtended", 27: "StorageImageMultisample",
    28: "UniformBufferArrayDynamicIndexing", 32: "ClipDistance", 33: "CullDistance", 39: "Int8",
    41: "SparseResidency", 42: "MinLod", 48: "ImageMSArray", 57: "MultiViewport",
    67: "GroupNonUniformClustered", 69: "ShaderLayer", 70: "ShaderViewportIndex",
    4427: "DrawParameters", 4435: "StoragePushConstant16", 4436: "StorageInputOutput16",
    4441: "VariablePointersStorageBuffer", 4442: "VariablePointers",
    4448: "StorageBuffer8BitAccess", 4449: "UniformAndStorageBuffer8BitAccess",
    4450: "StoragePushConstant8", 4464: "DenormPreserve", 4465: "DenormFlushToZero",
    4466: "SignedZeroInfNanPreserve", 4467: "RoundingModeRTE", 4468: "RoundingModeRTZ",
    5055: "ShaderClockKHR", 5284: "FragmentBarycentricKHR",
    5306: "UniformBufferArrayNonUniformIndexing", 5345: "VulkanMemoryModel",
    5346: "VulkanMemoryModelDeviceScope", 6033: "AtomicFloat32AddEXT",
}
# Refused by the library on every device: no program can turn it on.
REFUSED = {67}
NARROW = "Compute with 32-bit values, and pack them where they are stored. "
WAYS_OUT = {
    10: "Compute with 32-bit floats. ",
    22: NARROW, 39: NARROW, 4448: NARROW, 4449: NARROW, 4450: NARROW,
    25: "Give the gather a constant offset. ",
    32: "Discard the fragments past the plane. ", 33: "Discard the fragments past the plane. ",
    55: "Name the texture's format in the shader, as the reflection does. ",
    56: "Name the texture's format in the shader, as the reflection does. ",
    67: "Use operations over the whole subgroup or over a quad. ",
    4427: "Read Vulkan's own vertex and instance index, which count from the draw's first ones "
          "(in Slang SV_VulkanVertexID and SV_VulkanInstanceID). ",
    4435: "Hold 32-bit values in the root block. ",
    4436: "Pass 32-bit values between the stages. ",
}
NAMES = {**ALWAYS, **FROM_CODE, **{c: name for c, (name, _) in FROM_REFLECTION.items()}, **NEVER}
NUMBERS = {name: capability for capability, name in NAMES.items()}


def number_of(text):
    """The capability a cook names, by its name or its number; None for a
    name that is not known here."""
    return int(text) if text.isdecimal() else NUMBERS.get(text)


def asked(reflection):
    """What of the features that FROM_REFLECTION names the entries ask for."""
    found = set()
    for entry in reflection["entries"]:
        uses = entry.get("heap_uses", [])
        found |= {VIEWS} if "view_index" in entry.get("builtins", []) else set()
        found |= {HEAP} if uses else set()
        found |= {STORAGE_HEAP} if {"storage_textures", "storage_buffers"} & set(uses) else set()
    return found


def problem(capabilities, reflection, turned_on=frozenset()):
    """What is wrong with the capabilities of a container's SPIR-V, or None:
    the first that a device may not have on."""
    wanted = asked(reflection)
    # SPIR-V has no name for bgra8_unorm, so a shader writes it without one.
    nameless = any(b.get("format") == "bgra8_unorm" for b in reflection.get("bindings", []))
    for capability in sorted(capabilities):
        if capability in ALWAYS or capability in FROM_CODE or capability in turned_on - REFUSED:
            continue
        if capability == NUMBERS["StorageImageWriteWithoutFormat"] and nameless:
            continue
        name = NAMES.get(capability, "a capability this tool has no name for")
        said = f"the module declares {name} ({capability}), "
        way = WAYS_OUT.get(capability, "")
        if capability in REFUSED:
            return said + f"which the library refuses on every device. {way}".rstrip()
        if capability in FROM_REFLECTION:
            ask = FROM_REFLECTION[capability][1]
            if ask in wanted:
                continue
            return said + f"which a device has on only for {ASKS[ask]}, and the reflection has " \
                          f"none. {way}".rstrip()
        return said + f"which the library asks of no device. {way}A program that sees to it " \
                      "itself (mrhiDeviceVulkanExtensions) is cooked for with " \
                      f"--device-has {capability}"
    return None


def self_test():
    def entry(**more):
        return {"entries": [{"name": "a", "stage": "compute", **more}], "bindings": []}
    plain, views = entry(), entry(builtins=["view_index"])
    sampled = entry(heap_uses=["sampled_textures"])
    stored = entry(heap_uses=["storage_textures", "writes"])
    bgra = {**plain, "bindings": [{"format": "bgra8_unorm"}]}
    rgba = {**plain, "bindings": [{"format": "rgba8_unorm"}]}
    cases = (
        ("every device's", ALWAYS, plain, (), None),
        ("those the library reads itself", FROM_CODE, plain, (), None),
        ("a view index", {4439}, views, (), None),
        ("a view index the reflection leaves out", {4439}, plain, (), "MultiView (4439)"),
        ("a heap of textures", {29, 5302, 5307}, sampled, (), None),
        ("a heap of storage", {30, 31, 55, 56, 5308, 5309}, stored, (), None),
        ("storage in a heap of textures", {5308}, sampled, (),
         "StorageBufferArrayNonUniformIndexing (5308)"),
        ("a heap the reflection leaves out", {5307}, plain, (),
         "SampledImageArrayNonUniformIndexing (5307)"),
        ("bgra8 written without a format", {56}, bgra, (), None),
        ("another written without a format", {56}, rgba, (), "Name the texture's format"),
        ("bgra8 read without a format", {55}, bgra, (), "StorageImageReadWithoutFormat (55)"),
        ("a base vertex", {1, 4427}, plain, (), "DrawParameters (4427)"),
        ("a base vertex the program turns on", {1, 4427}, plain, (4427,), None),
        ("another than the one turned on", {22, 4427}, plain, (4427,), "Int16 (22)"),
        ("operations over clusters", {61, 67}, plain, (), "GroupNonUniformClustered (67)"),
        ("those said to be turned on", {61, 67}, plain, (67,), "refuses on every device"),
        ("one without a name", {9999}, plain, (), "--device-has 9999"),
    )
    failed = 0
    for what, capabilities, reflection, turned_on, wanted in cases:
        told = problem(capabilities, reflection, set(turned_on))
        if (told is None) != (wanted is None) or (wanted and wanted not in told):
            print(f"shader capabilities: {what}: {told}", file=sys.stderr)
            failed += 1
    kinds = (ALWAYS, FROM_CODE, FROM_REFLECTION, NEVER)
    if len(NAMES) != sum(map(len, kinds)) or len(NUMBERS) != len(NAMES):
        print("shader capabilities: a number or a name stands twice", file=sys.stderr)
        failed += 1
    if (number_of("Int16"), number_of("4427"), number_of("Nothing")) != (22, 4427, None):
        print("shader capabilities: a cook's name or number is misread", file=sys.stderr)
        failed += 1
    print(f"shader capabilities: {failed} of the self-test's cases failed" if failed else
          "shader capabilities: self-test passed")
    return 1 if failed else 0


if __name__ == "__main__":
    if sys.argv[1:] != ["--self-test"]:
        sys.exit("usage: shader_capabilities.py --self-test")
    sys.exit(self_test())
