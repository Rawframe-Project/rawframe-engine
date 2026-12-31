#!/usr/bin/env python3
# A shader container without what a page never reads: its SPIR-V, two thirds of
# it. A browser takes the container's WGSL, but Maul RHI asks of every container
# a SPIR-V module, for the capabilities it declares. So the module is cut behind
# those, and the digest in the container's header is made anew.
#
#   tools/web_container.py <container> <output>
import hashlib
import os
import struct
import sys

VERSION = 6
HEADER, SECTION, SPIRV = 64, 24, 8
OP_CAPABILITY = 17


def capabilitiesAlone(spirv):
    """The module's five words of header and the capabilities it begins with."""
    end = 20
    while end < len(spirv):
        word, = struct.unpack_from("<I", spirv, end)
        if word & 0xFFFF != OP_CAPABILITY:
            break
        end += 4 * (word >> 16)
    return spirv[:end]


def shortened(container):
    if container[:4] != b"MRSC" or struct.unpack_from("<I", container, 4)[0] != VERSION:
        sys.exit("web_container: not a container of the version this knows")
    count, = struct.unpack_from("<I", container, 48)
    table = [struct.unpack_from("<IIQQ", container, HEADER + SECTION * each) for each in range(count)]
    records, body, begin = b"", b"", HEADER + SECTION * count
    for kind, flags, offset, size in table:
        section = container[offset:offset + size]
        if kind == SPIRV:
            section = capabilitiesAlone(section)
        records += struct.pack("<IIQQ", kind, flags, begin + len(body), len(section))
        body += section + bytes(-len(section) % 8)
    digested = container[48:HEADER] + records + body
    return container[:8] + struct.pack("<Q", 48 + len(digested)) + hashlib.sha256(digested).digest() + digested


def main():
    source, output = sys.argv[1:]
    with open(source, "rb") as file:
        made = shortened(file.read())
    with open(output + ".part", "wb") as file:
        file.write(made)
    os.replace(output + ".part", output)


if __name__ == "__main__":
    main()
