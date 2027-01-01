#!/usr/bin/env python3
# The Lighting Test drawn: runs the arena on a configuration that
# draws the fixture offscreen and writes its last frame, prints what it
# logged, and reads the frame for each light the fixture lights with. The
# bots turn the view at random, by how fast the machine runs, within the
# quarter radian either way the fixture allows; each measure was taken at
# both ends and the middle, with the point lamps on and off: the red
# lamp's pixels (red past 1.3 times green and blue: 2,150 to 2,900 without
# it, 10,300 to 19,100 with), the green's (green past 1.1 times red and
# blue: 20, 1,030 to 1,280), the blue's on the ground below the horizon
# (blue past 1.3 times red: 900 to 2,550 from the sky alone, 13,900 to
# 22,800 with it), and what the spot light and the glowing block make
# nearly white (about 2,300 to 2,600). A machine with no adapter the configuration allows
# skips, unless RAWFRAME_REQUIRE_GPU is set (as drawn.py).
#
# usage: lighting_seen.py <rawframe-arena> <configuration> <capture>

import os
import struct
import sys

from drawn import FRAMES_MADE, drawn


def counts(path):
    data = open(path, "rb").read()
    width, height = struct.unpack("<HH", data[12:16])
    step = data[16] // 8
    from_top = data[17] & 0x20
    pixels = data[18 + data[0]:]
    found = {"red": 0, "green": 0, "blue": 0, "white": 0}
    for row in range(height):
        down = row if from_top else height - 1 - row
        for column in range(width):
            at = (row * width + column) * step
            b, g, r = pixels[at], pixels[at + 1], pixels[at + 2]
            if r > 60 and r > 1.3 * g and r > 1.3 * b:
                found["red"] += 1
            if g > 80 and g > 1.1 * r and g > 1.1 * b:
                found["green"] += 1
            if down > 0.6 * height and b > 60 and b > 1.3 * r and b > 1.05 * g:
                found["blue"] += 1
            if min(r, g, b) >= 220:
                found["white"] += 1
    return found


def main():
    arena, configuration, capture = sys.argv[1:4]
    if os.path.exists(capture):
        os.remove(capture)
    status, log = drawn(arena, configuration, FRAMES_MADE, 10)
    if log is None:
        print("skip: no device")
        return 0
    print(log)
    if status != 0 or not os.path.exists(capture):
        print("the arena did not draw the fixture")
        return 1
    found = counts(capture)
    print("seen: red %(red)d, green %(green)d, blue %(blue)d, white %(white)d" % found)
    if found["red"] >= 6000 and found["green"] >= 400 and found["blue"] >= 7000 and found["white"] >= 500:
        print("lit by every lamp")
        return 0
    print("a lamp's light is missing")
    return 1


sys.exit(main())
