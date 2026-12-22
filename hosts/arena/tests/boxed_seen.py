#!/usr/bin/env python3
"""Runs the arena on runners_boxed.conf (drawn.py) and looks at the picture
it captured, 640 by 480: the 16:9 view is the middle 360 rows, the 60 above
and below it bars of runners' slate (24 28 40, within a step of rounding),
and the view is not: it is cleared black and drawn over.

usage: boxed_seen.py <rawframe-arena> <configuration> <capture>
"""
import os
import sys

from drawn import FRAMES_MADE, drawn

SLATE = (24, 28, 40)


def main():
    arena, configuration, capture = sys.argv[1:4]
    if os.path.exists(capture):
        os.remove(capture)
    status, log = drawn(arena, configuration, FRAMES_MADE, 3)
    if log is None:
        print("skip: no device")
        return 0
    print(log)
    if status != 0 or not os.path.exists(capture):
        print("the arena captured no picture")
        return 1
    with open(capture, "rb") as file:
        image = file.read()
    width = image[12] | (image[13] << 8)
    height = image[14] | (image[15] << 8)
    assert (width, height) == (640, 480), (width, height)
    pixels = image[18:]

    def pixel(row, column):
        at = (row * width + column) * 4
        return pixels[at + 2], pixels[at + 1], pixels[at]

    def slate(row):
        return all(all(abs(a - b) <= 1 for a, b in zip(pixel(row, column), SLATE)) for column in range(width))

    bars = sum(1 for row in list(range(0, 60)) + list(range(420, 480)) if slate(row))
    view = sum(1 for row in range(60, 420) if slate(row))
    print(f"boxed: {bars} of 120 bar rows slate, {view} view rows slate")
    return 0 if bars == 120 and view == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
