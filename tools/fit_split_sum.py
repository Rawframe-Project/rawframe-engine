#!/usr/bin/env python3
"""Writes modules/render_scene_gpu/shaders/split_sum.slang: how much of the
light from all around a surface gives the eye, as a curve over its roughness
and the cosine to the eye.

The lit pass takes a picture's light, already spread by the roughness, times
this (the split sum). So it has to be the integral, over all ways light may
come, of the very lobe that lighting.slang gives a lamp: GGX, Smith's
height-correlated visibility and Schlick's Fresnel, and no light back for what
bounces twice. The integral is taken here on a grid, by the halfway vectors GGX
draws, and two quotients are fitted to it so that their greatest error is small:
what a mirror's lobe gives back in all, and the part Schlick's fifth power weighs.

    tools/fit_split_sum.py [--write]

Without --write it tells how far the curve in the shader is from the integral,
and fails past kMost.
"""

import math
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
TARGET = os.path.join(ROOT, "modules", "render_scene_gpu", "shaders", "split_sum.slang")
# The greatest error allowed where the cosine is 0.05 or more, and below it.
MOST = (0.03, 0.09)
ROUGHNESSES = [at / 32 for at in range(33)]
COSINES = [0.0, 0.01, 0.02, 0.035] + [0.05 + 0.95 * at / 32 for at in range(33)]


def integral(roughness, nv, across=256, around=48):
    """What the lobe gives in all, and the part weighed by (1 - v.h)^5."""
    alpha = max(roughness * roughness, 1e-3)
    alpha2 = alpha * alpha
    nv = max(nv, 1e-4)
    aside = math.sqrt(max(1 - nv * nv, 0.0))
    # Half the turn is enough: the other half is its mirror image.
    turns = [math.cos(math.pi * (at + 0.5) / around) for at in range(around)]
    whole = part = 0.0
    for at in range(across):
        share = (at + 0.5) / across
        square = (1 - share) / (1 + (alpha2 - 1) * share)
        nh = math.sqrt(square)
        tilt = math.sqrt(max(1 - square, 0.0))
        for turn in turns:
            vh = aside * tilt * turn + nv * nh
            nl = 2 * vh * nh - nv
            if nl <= 0 or vh <= 0:
                continue
            visibility = 0.5 / (nl * math.sqrt(nv * nv * (1 - alpha2) + alpha2)
                                + nv * math.sqrt(nl * nl * (1 - alpha2) + alpha2))
            # The halfway's density is D nh, the light's that over 4 v.h.
            given = 4 * visibility * nl * vh / nh
            whole += given
            part += given * (1 - min(vh, 1.0)) ** 5
    return whole / (across * around), part / (across * around)


def whole_terms(a, n):
    """The quotient of what is lost of the whole: its upper row, its lower."""
    return (a * a, a * a * n, a * a * a, a * a * a * n), (n * n, a * n, a * a)


def part_terms(a, n):
    """The quotient of the part, times (1 - n)^5."""
    fifth = (1 - n) ** 5
    return (fifth, fifth * n, fifth * a), (n, a, a * n, a * n * n)


def quotient(terms, constants, first):
    """Its upper row's sum, and its lower's; `first` is what the lower has besides,
    whose own constant is one."""
    upper, lower = terms
    top = sum(c * t for c, t in zip(constants, upper))
    return top, first + sum(c * t for c, t in zip(constants[len(upper):], lower))


def solved(rows, right):
    """`rows` times x is `right`, by elimination."""
    size = len(right)
    rows = [row[:] + [value] for row, value in zip(rows, right)]
    for column in range(size):
        pivot = max(range(column, size), key=lambda at: abs(rows[at][column]))
        rows[column], rows[pivot] = rows[pivot], rows[column]
        for at in range(column + 1, size):
            factor = rows[at][column] / rows[column][column]
            for into in range(column, size + 1):
                rows[at][into] -= factor * rows[column][into]
    x = [0.0] * size
    for at in reversed(range(size)):
        x[at] = (rows[at][size] - sum(rows[at][into] * x[into] for into in range(at + 1, size))) / rows[at][at]
    return x


def fitted(terms, wanted, constants, firsts):
    """Levenberg and Marquardt's steps, the places that are farthest off
    weighed more from round to round, so the greatest error falls."""
    weights = [0.3 if n < 0.04 else 1.0 for _, n in PLACES]
    base = weights[:]
    best = (float("inf"), constants)
    damping = 1e-3
    rounds = 160

    def errors(at):
        made = []
        for both, value, first in zip(terms, wanted, firsts):
            top, bottom = quotient(both, at, first)
            if bottom < 1e-9:
                return None
            made.append(top / bottom - value)
        return made

    now = errors(constants)
    for _ in range(rounds):
        most = max(abs(e) * b for e, b in zip(now, base))
        if most < best[0]:
            best = (most, constants[:])
        size = len(constants)
        normal = [[0.0] * size for _ in range(size)]
        right = [0.0] * size
        for both, error, weight, first in zip(terms, now, weights, firsts):
            top, bottom = quotient(both, constants, first)
            slopes = [t / bottom for t in both[0]] + [-top * t / (bottom * bottom) for t in both[1]]
            for row in range(size):
                right[row] -= weight * slopes[row] * error
                for column in range(size):
                    normal[row][column] += weight * slopes[row] * slopes[column]
        cost = sum(w * e * e for w, e in zip(weights, now))
        for _ in range(12):
            damped = [row[:] for row in normal]
            for at in range(size):
                damped[at][at] *= 1 + damping
            step = solved(damped, right)
            tried = [c + s for c, s in zip(constants, step)]
            then = errors(tried)
            if then is not None and sum(w * e * e for w, e in zip(weights, then)) <= cost:
                constants, now, damping = tried, then, damping * 0.3
                break
            damping *= 4
        damping = min(max(damping, 1e-9), 1e3)
        mean = sum(abs(e) for e in now) / len(now)
        weights = [w * (abs(e) * b / mean + 0.2) ** 0.12 for w, e, b in zip(weights, now, base)]
        scale = len(weights) / sum(weights)
        weights = [w * scale for w in weights]
    return best[1]


PLACES = [(max(r * r, 1e-3), n) for r in ROUGHNESSES for n in COSINES]
WHOLE_FIRSTS = [a * a * n for a, n in PLACES]
PART_FIRSTS = [1.0] * len(PLACES)
# Where the fit sets out.
WHOLE_START = [0.0257, -0.0656, -0.01, 0.8423, 0.109, -0.3153, 0.3563]
PART_START = [1.0055, 1.7682, -0.9985, 1.3024, 12.7509, -49.485, 113.8274]


def told(whole, part):
    """The greatest and the mean error of both, where pictures have pixels and
    at the very edge."""
    lines = []
    good = True
    for name, terms, constants, firsts, wanted in (
            ("the whole", WHOLE_TERMS, whole, WHOLE_FIRSTS, [1 - w for w, _ in TRUE]),
            ("the part", PART_TERMS, part, PART_FIRSTS, [p for _, p in TRUE])):
        for edge, limit in ((False, MOST[0]), (True, MOST[1])):
            off = []
            for both, value, first, (_, n) in zip(terms, wanted, firsts, PLACES):
                if (n < 0.05) == edge:
                    top, bottom = quotient(both, constants, first)
                    off.append(abs(top / bottom - value))
            good = good and max(off) <= limit
            lines.append(f"{name}, {'under' if edge else 'from'} a cosine of 0.05: "
                         f"{max(off):.4f} at the most, {sum(off) / len(off):.4f} on the mean")
    return lines, good


def row(numbers):
    return ", ".join(format(number, ".5f") for number in numbers)


def written(whole, part):
    return f"""// Written by tools/fit_split_sum.py: change that, not this.
//
// How much of the light from all around a surface gives the eye, in Slang: the
// integral over every way light may come of the lobe that lighting.slang gives a
// lamp, as two quotients fitted to it.

module split_sum;

static const float4 kWholeUpper = float4({row(whole[:4])});
static const float3 kWholeLower = float3({row(whole[4:])});
static const float3 kPartUpper = float3({row(part[:3])});
static const float4 kPartLower = float4({row(part[3:])});

// The scale on what a surface of `roughness` reflects head on, and what is added
// of what it reflects at a grazing angle, `nv` the cosine to the eye.
public float2 splitSum(float roughness, float nv)
{{
    const float a = max(roughness * roughness, 1e-3);
    const float an = a * nv;
    // What is lost behind the facets of a surface that reflects all.
    const float lost = a * a * dot(kWholeUpper, float4(1.0, nv, a, an)) /
                       (a * an + dot(kWholeLower, float3(nv * nv, an, a * a)));
    // The part that Schlick's fifth power weighs.
    const float less = 1.0 - nv;
    const float square = less * less;
    const float part = square * square * less * dot(kPartUpper, float3(1.0, nv, a)) /
                       (1.0 + dot(kPartLower, float4(nv, a, an, an * nv)));
    // No more than the whole, as at the very edge the two curves would have it.
    const float whole = 1.0 - lost;
    const float weighed = min(part, whole);
    return float2(whole - weighed, weighed);
}}
"""


def constants_of(text):
    numbers = {}
    for name, inside in re.findall(r"static const float\d (k\w+) = float\d\(([^)]*)\);", text):
        numbers[name] = [float(each) for each in inside.split(",")]
    return numbers["kWholeUpper"] + numbers["kWholeLower"], numbers["kPartUpper"] + numbers["kPartLower"]


def main():
    if "--write" in sys.argv[1:]:
        whole = fitted(WHOLE_TERMS, [1 - w for w, _ in TRUE], WHOLE_START, WHOLE_FIRSTS)
        part = fitted(PART_TERMS, [p for _, p in TRUE], PART_START, PART_FIRSTS)
        with open(TARGET, "w", encoding="utf-8", newline="\n") as out:
            out.write(written(whole, part))
    with open(TARGET, encoding="utf-8") as shader:
        lines, good = told(*constants_of(shader.read()))
    print("\n".join(lines))
    if not good:
        sys.exit("the split sum's curve is farther from the integral than it may be: tools/fit_split_sum.py --write")


TRUE = [integral(math.sqrt(a) if a > 1e-3 else 0.0, n) for a, n in PLACES]
WHOLE_TERMS = [whole_terms(a, n) for a, n in PLACES]
PART_TERMS = [part_terms(a, n) for a, n in PLACES]

if __name__ == "__main__":
    main()
