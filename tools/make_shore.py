#!/usr/bin/env python3
# Writes Shore's meshes and pictures: a bank of sand running under water,
# stones along it, a mooring post and a crate standing half in the water, and
# the water's surface and the foam at its edge, each a binary glTF; and tiling pictures of the sand, the
# stone and the timber, and of the water's ripples as a normal map, green up
# the image, with normal maps of the sand and the stone. All of it from noise
# and sines. Run again only to change them; the output is committed.
#
# usage: tools/make_shore.py <directory>

import json
import math
import random
import struct
import sys
import zlib
from pathlib import Path

from lattice_noise import lattice, noise

SIDE = 256


# ---------------------------------------------------------------- pictures


def png(path, texel):
    written(path, SIDE, ((texel(x / SIDE, y / SIDE) for x in range(SIDE)) for y in range(SIDE)))


def written(path, side, lines):
    """A picture of `side` by `side` colors from nought to one, with an opacity or without,
    line by line."""
    rows, parts = bytearray(), 3
    for line in lines:
        rows.append(0)
        for color in line:
            parts = len(color)
            rows += bytes(max(0, min(255, round(255 * each))) for each in color)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 6 if parts == 4 else 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


TILE = 512


def sheet(period, octaves, seed, lasting=0.5):
    """Octaves of noise over a whole tile, line by line, from minus one to one
    and nought on the mean, each `lasting` times as strong as the one before."""
    whole = [[0.0] * TILE for _ in range(TILE)]
    for octave in range(octaves):
        cells, strong = period * 2 ** octave, 2 * lasting ** octave
        held = [[strong * (lattice(x, y, cells, seed + octave) - 0.5) for x in range(cells)] for y in range(cells)]
        places = []
        for at in range(TILE):
            first = at * cells // TILE
            along = at * cells / TILE - first
            places.append((first, (first + 1) % cells, along * along * (3 - 2 * along)))
        for line, (first, second, down) in zip(whole, places):
            between = [a + (b - a) * down for a, b in zip(held[first], held[second])]
            for x, (left, right, across) in enumerate(places):
                line[x] += between[left] + (between[right] - between[left]) * across
    return whole


def eased(value, low, high):
    share = max(0.0, min(1.0, (value - low) / (high - low)))
    return share * share * (3 - 2 * share)


def leaning_map(path, heights, every, steep):
    """The normal map of a tile of `heights`, a texel for each `every`, green up the image."""
    def leans(x, y):
        aside, over = range(every), (every, -1)
        across = sum(heights[(y + k) % TILE][(x + over[0]) % TILE] - heights[(y + k) % TILE][x + over[1]] for k in aside)
        down = sum(heights[(y + over[0]) % TILE][(x + k) % TILE] - heights[y + over[1]][(x + k) % TILE] for k in aside)
        return tuple(0.5 + 0.5 * each for each in normalized((-across * steep, down * steep, 1.0)))
    written(path, TILE // every, ((leans(x, y) for x in range(0, TILE, every)) for y in range(0, TILE, every)))


def sand(into):
    """Wet sand with pebbles pressed into it, each of its own shape and color, the small
    ones many and in drifts: its picture and its normal map."""
    grain, patches, swells = sheet(128, 2, 1, 0.8), sheet(4, 4, 9), sheet(6, 4, 14)
    colors, heights = [], []
    for y in range(TILE):
        color, height = [], []
        for x in range(TILE):
            shade = 0.69 + 0.05 * grain[y][x] + 0.06 * patches[y][x]
            color.append((shade, shade * 0.875, shade * 0.685))
            height.append(1.2 * swells[y][x] + 0.1 * grain[y][x])
        colors.append(color)
        heights.append(height)
    told = random.Random(5)
    for count, least, most in ((2600, 1.2, 2.6), (520, 2.6, 5.5), (70, 5.5, 10.0)):
        for _ in range(count):
            cx, cy = told.uniform(0, TILE), told.uniform(0, TILE)
            size, flat, turn = told.uniform(least, most), told.uniform(0.6, 0.95), told.uniform(0, math.pi)
            lobes = [(n, told.uniform(0, 0.16 / n), told.uniform(0, 2 * math.pi)) for n in (2, 3, 5)]
            tone, warm, rises = told.uniform(0.2, 0.72) ** 1.15, told.uniform(0, 1), told.uniform(0.35, 0.6)
            dull = (tone * (1 + 0.06 * warm), tone, tone * (1.02 - 0.17 * warm))
            # Few lie where the sand is bare.
            if patches[int(cy)][int(cx)] < told.uniform(-0.5, 0.35):
                continue
            reach = int(size * 1.5) + 2
            for y in range(int(cy) - reach, int(cy) + reach + 1):
                for x in range(int(cx) - reach, int(cx) + reach + 1):
                    ox, oy = x - cx, y - cy
                    ax, ay = ox * math.cos(turn) + oy * math.sin(turn), (oy * math.cos(turn) - ox * math.sin(turn)) / flat
                    angle = math.atan2(ay, ax)
                    far = math.hypot(ax, ay) / (1 + sum(a * math.cos(n * angle + b) for n, a, b in lobes))
                    row, column = y % TILE, x % TILE
                    # The sand is darker and lower where it meets one.
                    beside = max(0.0, 1 - abs(far - size) / (0.25 * size + 0.8))
                    share = max(0.0, min(1.0, size - far + 0.5))
                    fleck = 1 + 0.12 * grain[row][column] + 0.1 * swells[(row * 3) % TILE][(column * 3) % TILE]
                    under = colors[row][column]
                    colors[row][column] = tuple((a * (1 - share) + b * fleck * share) * (1 - 0.28 * beside)
                                                for a, b in zip(under, dull))
                    if far < size:
                        dome = rises * size * math.sqrt(1 - (far / size) ** 2)
                        heights[row][column] = max(heights[row][column], heights[row][column] * 0.3 + dome)
    written(into / "sand.png", TILE, colors)
    leaning_map(into / "sand_normal.png", heights, 1, 0.5)


def crack(seed, wide):
    """How deep the one crack of a tile lies at each texel: a line from side to side of it,
    `wide` texels at its widest, that wanders, narrows and closes by noises."""
    course, opens = sheet(2, 6, seed, 0.45), sheet(4, 4, seed + 10)
    made = []
    for y in range(TILE):
        line = []
        for x in range(TILE):
            deep = eased(opens[y][x], -0.35, 0.5)
            off = (y / TILE - 0.5 - 0.16 * course[y][x]) * TILE / (wide * (0.25 + deep))
            line.append(deep * math.exp(-off * off))
        made.append(line)
    return made


def stone(into):
    """Weathered stone: grains of three minerals, stains, and a crack that lies in it. Its
    picture, and its normal map at half the size, green up the image."""
    split = crack(300, 2.2)
    stains, warmth = sheet(3, 5, 60), sheet(3, 4, 65)
    grain, pale, dark = sheet(64, 4, 70, 0.7), sheet(128, 2, 75, 0.8), sheet(108, 2, 78, 0.8)
    swells = sheet(5, 6, 80)
    colors, heights = [], []
    for y in range(TILE):
        color, height = [], []
        for x in range(TILE):
            open_here = split[y][x]
            shade = 0.42 + 0.09 * stains[y][x] + 0.04 * grain[y][x]
            shade += 0.07 * eased(pale[y][x], 0.35, 0.9) - 0.1 * eased(dark[y][x], 0.35, 0.9)
            shade *= 1 - 0.5 * open_here
            warm = eased(warmth[y][x], -0.1, 0.7)
            color.append((shade * (1 + 0.05 * warm), shade * (0.985 + 0.02 * warm), shade * (0.95 - 0.06 * warm)))
            height.append(0.7 * swells[y][x] + 0.07 * grain[y][x] - 0.9 * open_here)
        colors.append(color)
        heights.append(height)
    written(into / "stone.png", TILE, colors)
    leaning_map(into / "stone_normal.png", heights, 2, 1.3)


def timber(u, v):
    # Four boards across, their grain along v.
    board = math.floor(u * 4)
    within = u * 4 - board
    bent = noise(u * 4, v * 4, 4, 90 + board) * 0.3
    fibre = noise(within * 22 + bent * 6, v * 4, 88, 95 + board) * 0.6 + noise(within * 9 + bent * 9, v * 2, 36, 99) * 0.4
    shade = 0.36 + 0.2 * fibre + 0.08 * lattice(board, 0, 4, 91)
    gap = min(within, 1 - within)
    if gap < 0.035:
        shade *= 0.35
    return shade, shade * 0.76, shade * 0.54


def waves():
    """Waves that fit a tile: how many across and down, how high, and where in
    their course."""
    told = random.Random(5)
    made = []
    for _ in range(56):
        length = told.uniform(2.5, 17)
        toward = told.gauss(0.0, 0.75)
        across, down = round(length * math.cos(toward)), round(length * math.sin(toward))
        if across or down:
            made.append((across, down, 1 / (across * across + down * down) ** 0.62, told.uniform(0, 2 * math.pi)))
    return made


WAVES = waves()


def ripples(u, v):
    along = down = 0.0
    for across, below, height, phase in WAVES:
        swing = height * math.cos(2 * math.pi * (across * u + below * v) + phase)
        along += swing * across
        down += swing * below
    x, y = -along * 0.09, down * 0.09
    long = math.sqrt(x * x + y * y + 1)
    return 0.5 + 0.5 * x / long, 0.5 + 0.5 * y / long, 0.5 + 0.5 / long


# ------------------------------------------------------------------ meshes


def ground(x, z):
    """How high the bank stands, the water's level nought."""
    out = z - 1.0 - 0.8 * math.sin(x * 0.31 + 0.4) - 0.3 * math.sin(x * 0.9)
    high = 0.13 * out if out > 0 else 0.21 * out
    bumps = (noise(x * 0.8 + 90, z * 0.8 + 90, 4096, 3) - 0.5) * 0.16 + (noise(x * 2.7, z * 2.7, 4096, 4) - 0.5) * 0.05
    return high + bumps


def wetted(place):
    """What is left of the light a thing gives back at a place, in linear light: what the
    sea has wetted, up to where its last waves ran, is darker."""
    x, y, z = place
    reach = 0.035 + 0.035 * noise(x * 0.9 + 70, z * 0.9 + 70, 4096, 21) + 0.02 * noise(x * 3 + 70, z * 3 + 70, 4096, 22)
    wet = 1 - eased(y, reach - 0.012, reach + 0.012)
    return 1 - 0.34 * wet, 1 - 0.36 * wet, 1 - 0.4 * wet, 1.0


class Mesh:

    def __init__(self):
        self.places, self.normals, self.uvs, self.corners, self.colors = [], [], [], [], []

    def add(self, places, normals, uvs, corners, colors=None):
        first = len(self.places)
        self.places += places
        self.normals += normals
        self.uvs += uvs
        # What is not told its colors is darker where it is wet.
        self.colors += colors or [wetted(each) for each in places]
        self.corners += [first + each for each in corners]

    def write(self, path, name):
        parts = [b"".join(struct.pack("<3f", *each) for each in self.places),
                 b"".join(struct.pack("<3f", *each) for each in self.normals),
                 b"".join(struct.pack("<2f", *each) for each in self.uvs),
                 b"".join(struct.pack("<4B", *(round(255 * part) for part in each)) for each in self.colors),
                 b"".join(struct.pack("<H", each) for each in self.corners)]
        parts[4] += b"\0" * (-len(parts[4]) % 4)
        views, at = [], 0
        for part, target in zip(parts, (34962, 34962, 34962, 34962, 34963)):
            views.append({"buffer": 0, "byteOffset": at, "byteLength": len(part), "target": target})
            at += len(part)
        count = len(self.places)
        low = [min(each[axis] for each in self.places) for axis in range(3)]
        high = [max(each[axis] for each in self.places) for axis in range(3)]
        low, high = ([struct.unpack("<f", struct.pack("<f", each))[0] for each in side] for side in (low, high))
        told = {
            "asset": {"version": "2.0", "generator": "tools/make_shore.py"},
            "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": name}],
            "meshes": [{"name": name, "primitives": [
                {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2, "COLOR_0": 3}, "indices": 4}]}],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": count, "type": "VEC3", "min": low, "max": high},
                {"bufferView": 1, "componentType": 5126, "count": count, "type": "VEC3"},
                {"bufferView": 2, "componentType": 5126, "count": count, "type": "VEC2"},
                {"bufferView": 3, "componentType": 5121, "normalized": True, "count": count, "type": "VEC4"},
                {"bufferView": 4, "componentType": 5123, "count": len(self.corners), "type": "SCALAR"}],
            "bufferViews": views, "buffers": [{"byteLength": at}]}
        text = json.dumps(told, separators=(",", ":")).encode()
        text += b" " * (-len(text) % 4)
        data = b"".join(parts)
        path.write_bytes(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(data)) +
                         struct.pack("<I4s", len(text), b"JSON") + text +
                         struct.pack("<I4s", len(data), b"BIN\0") + data)


def normalized(v):
    long = math.sqrt(sum(each * each for each in v))
    return tuple(each / long for each in v)


def cross(a, b):
    return a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]


def bank():
    # Finer toward the shore.
    made = Mesh()
    xs = [each * 0.3 for each in range(-60, 61)]
    xs = [x * (1 + max(0.0, abs(x) - 9) ** 2 * 0.12) for x in xs]
    zs = [9 - 0.3 * each for each in range(14)] + [4.8 - 0.1 * each for each in range(64)]
    zs += [-1.6 - 0.3 * each for each in range(14)]
    for _ in range(40):
        zs.append(zs[-1] + 1.12 * (zs[-1] - zs[-2]))
    places, normals, uvs = [], [], []
    for z in zs:
        for x in xs:
            places.append((x, ground(x, z), z))
            step = 0.05
            normals.append(normalized((ground(x - step, z) - ground(x + step, z), 2 * step,
                                       ground(x, z - step) - ground(x, z + step))))
            uvs.append((x / 2.2, z / 2.2))
    corners = []
    wide = len(xs)
    for row in range(len(zs) - 1):
        for column in range(wide - 1):
            a = row * wide + column
            corners += [a, a + 1, a + wide, a + 1, a + wide + 1, a + wide]
    made.add(places, normals, uvs, corners)
    return made


def ball(rounds):
    """A sphere of triangles, each cut into four `rounds` times over."""
    t = (1 + math.sqrt(5)) / 2
    places = [normalized(p) for p in ((-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t),
                                      (0, -1, -t), (0, 1, -t), (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1))]
    faces = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2),
             (10, 7, 6), (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11),
             (6, 2, 10), (8, 6, 7), (9, 8, 1)]
    for _ in range(rounds):
        halves, cut = {}, []

        def half(a, b):
            key = (min(a, b), max(a, b))
            if key not in halves:
                halves[key] = len(places)
                places.append(normalized(tuple(p + q for p, q in zip(places[a], places[b]))))
            return halves[key]
        for a, b, c in faces:
            ab, bc, ca = half(a, b), half(b, c), half(c, a)
            cut += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
        faces = cut
    return places, faces


def stones():
    made = Mesh()
    told = random.Random(11)
    # The larger by hand, where they are looked at; then smaller ones about.
    lie = [(-2.1, -0.6, 0.55), (-3.0, -1.9, 0.7), (0.9, -3.4, 0.5), (3.6, -1.2, 0.62), (-0.9, -5.2, 0.8),
           (4.6, -4.4, 0.9), (-5.2, 0.8, 0.6), (2.4, 1.9, 0.4)]
    lie += [(told.uniform(-9, 9), told.uniform(-7.5, 3.5), told.uniform(0.09, 0.3)) for _ in range(34)]
    for number, (x, z, size) in enumerate(lie):
        sphere, faces = ball(3 if size > 0.38 else 2)
        flat = told.uniform(0.5, 0.75)
        wide = told.uniform(0.8, 1.25)
        turn = told.uniform(0, math.pi)
        seed = 200 + 7 * number
        places = []
        for p in sphere:
            bump = (noise(p[0] * 1.3 + 50, p[1] * 1.3 + p[2] * 0.9 + 50, 4096, seed) - 0.5) * 0.75
            bump += (noise(p[0] * 3.1 + p[2] + 50, p[1] * 3.1 + p[2] * 2.3 + 50, 4096, seed + 1) - 0.5) * 0.22
            far = size * (1 + bump)
            px, py, pz = p[0] * far * wide, p[1] * far * flat, p[2] * far
            places.append((x + px * math.cos(turn) - pz * math.sin(turn), ground(x, z) + size * flat * 0.45 + py,
                           z + px * math.sin(turn) + pz * math.cos(turn)))
        normals = [[0.0, 0.0, 0.0] for _ in places]
        for a, b, c in faces:
            facing = cross([q - p for p, q in zip(places[a], places[b])], [q - p for p, q in zip(places[a], places[c])])
            for each in (a, b, c):
                normals[each] = [n + f for n, f in zip(normals[each], facing)]
        # The picture is laid on from the side a face looks to most, so none of it is drawn
        # out; each stone has another part of it.
        held, sides, corners = {}, [], []
        for face in faces:
            facing = [sum(normals[each][axis] for each in face) for axis in range(3)]
            side = max(range(3), key=lambda axis: abs(facing[axis]))
            for each in face:
                if (each, side) not in held:
                    held[each, side] = len(sides)
                    sides.append((each, side))
                corners.append(held[each, side])
        uvs = [(places[each][1 if side == 0 else 0] * 0.8 + number * 0.37,
                places[each][1 if side == 2 else 2] * 0.8 + number * 0.61) for each, side in sides]
        made.add([places[each] for each, _ in sides], [normalized(normals[each]) for each, _ in sides], uvs, corners)
    return made


def leaning(p, across, along):
    """A place turned about Z by `across`, then about X by `along`."""
    x, y, z = p
    x, y = x * math.cos(across) - y * math.sin(across), x * math.sin(across) + y * math.cos(across)
    y, z = y * math.cos(along) - z * math.sin(along), y * math.sin(along) + z * math.cos(along)
    return x, y, z


def woodwork():
    made = Mesh()
    # The post: 24 sides, driven in, leaning a little.
    sides, thick, low, high = 24, 0.11, -1.4, 1.35
    foot, lean = (0.35, 0.0, -1.9), (0.05, -0.04)

    def stood(p):
        return tuple(a + b for a, b in zip(leaning(p, *lean), foot))
    places, normals, uvs, corners = [], [], [], []
    for each in range(sides + 1):
        turn = 2 * math.pi * each / sides
        c, s = math.cos(turn), math.sin(turn)
        for y in (low, high):
            places.append(stood((thick * c, y, thick * s)))
            normals.append(leaning((c, 0, s), *lean))
            uvs.append((each / sides, y * 0.6))
    for each in range(sides):
        a = 2 * each
        corners += [a, a + 1, a + 2, a + 1, a + 3, a + 2]
    middle = len(places)
    places.append(stood((0, high + 0.015, 0)))
    normals.append(leaning((0, 1, 0), *lean))
    uvs.append((0.12, 0.5))
    for each in range(sides + 1):
        turn = 2 * math.pi * each / sides
        places.append(stood((thick * math.cos(turn), high, thick * math.sin(turn))))
        normals.append(leaning((0, 1, 0), *lean))
        uvs.append((0.12 + 0.08 * math.cos(turn), 0.5 + 0.08 * math.sin(turn)))
    for each in range(sides):
        corners += [middle, middle + 2 + each, middle + 1 + each]
    made.add(places, normals, uvs, corners)
    # The crate: a cube standing aslant on the bed, half out of the water.
    half, at, turned, tilt = 0.42, (1.75, -0.04, -1.55), 0.6, (0.13, -0.1)
    for axis in range(3):
        for side in (-1, 1):
            facing = [0, 0, 0]
            facing[axis] = side
            right = [0, 0, 0]
            right[(axis + 1) % 3] = side
            up = [0, 0, 0]
            up[(axis + 2) % 3] = 1
            face = []
            for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                face.append(tuple(half * (facing[k] + a * right[k] + b * up[k]) for k in range(3)))

            def set_down(p):
                x, y, z = leaning(p, *tilt)
                return x * math.cos(turned) - z * math.sin(turned), y, x * math.sin(turned) + z * math.cos(turned)
            made.add([tuple(a + b for a, b in zip(set_down(p), at)) for p in face], [set_down(facing)] * 4,
                     [(0, 0), (1, 0), (1, 1), (0, 1)], [0, 1, 2, 0, 2, 3])
    return made


def foam():
    """The sea's edge: a strip of foam along the line its level meets the bank at, and the
    one a wave before left behind it, each broken where a noise has it."""
    made = Mesh()
    rows = (-0.3, -0.17, -0.09, -0.04, -0.012, 0.012)
    for line, (beside, least) in enumerate(((0.0, 0.35), (-0.8, 0.75))):
        places, colors, uvs, corners = [], [], [], []
        across = [each * 0.12 for each in range(-125, 126)]
        for x in across:
            # Down the bank until the sea stands over it.
            z = 4.8
            while ground(x, z) > 0:
                z -= 0.02
            there = noise(x * 0.55 + 30, 4.5 + line, 4096, 31)
            for row, off in enumerate(rows):
                down = z + beside + off * (0.7 + 0.6 * there) + 0.12 * (noise(x * 2.2 + 30, 9.5, 4096, 33 + line) - 0.5)
                places.append((x, max(ground(x, down), 0.0) + 0.004, down))
                colors.append((1.0, 1.0, 1.0, (0.0, 0.22, 0.5, 0.8, 1.0, 0.0)[row] * (1 - 0.45 * line) * (1 - eased(there, 1 - least, 1.05))))
                uvs.append((x / 0.6, down / 0.6))
        for column in range(len(across) - 1):
            for row in range(len(rows) - 1):
                a = column * len(rows) + row
                corners += [a, a + 1, a + len(rows), a + 1, a + len(rows) + 1, a + len(rows)]
        made.add(places, [(0.0, 1.0, 0.0)] * len(places), uvs, corners, colors)
    return made


def lace(into):
    """Foam: bubbles of all sizes, each a hole in it, the smallest closing toward its edge."""
    told = random.Random(17)
    left = [[1.0] * TILE for _ in range(TILE)]
    for count, least, most in ((50, 12, 24), (500, 5, 12), (3600, 1.8, 5)):
        for _ in range(count):
            cx, cy, size = told.uniform(0, TILE), told.uniform(0, TILE), told.uniform(least, most)
            for y in range(int(cy - size) - 1, int(cy + size) + 2):
                for x in range(int(cx - size) - 1, int(cx + size) + 2):
                    far = math.hypot(x - cx, y - cy) / size
                    if far < 1:
                        left[y % TILE][x % TILE] = min(left[y % TILE][x % TILE], 0.1 + 0.8 * far ** 4)
    written(into / "foam.png", TILE, (((0.93, 0.95, 0.95, each) for each in line) for line in left))


def surface():
    # Level, to the horizon.
    made = Mesh()
    places = [(x, 0.0, z) for z in (9.0, -600.0) for x in (-600.0, 600.0)]
    made.add(places, [(0.0, 1.0, 0.0)] * 4, [(x / 4, z / 4) for x, _, z in places], [0, 1, 2, 1, 3, 2],
             [(1.0, 1.0, 1.0, 1.0)] * 4)
    return made


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: tools/make_shore.py <directory>")
    into = Path(sys.argv[1])
    for name, mesh in (("bank", bank()), ("stones", stones()), ("timber", woodwork()), ("water", surface()), ("foam", foam())):
        mesh.write(into / f"{name}.glb", name)
        print(f"{name}.glb: {len(mesh.places)} vertices, {len(mesh.corners) // 3} triangles")
    for name, texel in (("timber", timber), ("ripples", ripples)):
        png(into / f"{name}.png", texel)
        print(f"{name}.png")
    sand(into)
    stone(into)
    lace(into)
    print("sand.png, sand_normal.png, stone.png, stone_normal.png, foam.png")


if __name__ == "__main__":
    main()
