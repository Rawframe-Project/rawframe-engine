#!/usr/bin/env python3
"""Writes modules/base/src/generated/math_constants.h, the constants of the
engine's own elementary functions (modules/base/src/elementary.cpp): the
splits of ln 2 and pi / 2 for exact argument reduction, the Taylor
coefficients of the polynomials, arctangents at multiples of 1/8, and the
bits of 2 / pi. Each is computed in decimal arithmetic to 80 digits and
rounded once to binary64. The functions and these constants are the
Rawframe family's elementary.c, carried into C++.

    tools/gen_math_constants.py [--check]

--check fails when the file differs from what would be written.
"""

import decimal
import os
import sys
from fractions import Fraction

D = decimal.Decimal
decimal.getcontext().prec = 80
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
TARGET = os.path.join(ROOT, "modules", "base", "src", "generated", "math_constants.h")


def pi():
    # Machin's formula: pi = 16 atan(1/5) - 4 atan(1/239).
    def atan_inv(n):
        x = D(1) / n
        x2 = x * x
        term, total, k = x, x, 1
        while True:
            term *= -x2
            add = term / (2 * k + 1)
            if add == 0:
                return total
            total += add
            k += 1
    return 16 * atan_inv(5) - 4 * atan_inv(239)


def atan(x):
    # Halve the argument until it is small, then sum the series.
    halvings = 0
    while abs(x) > D("0.01"):
        x = x / (1 + (1 + x * x).sqrt())
        halvings += 1
    x2 = x * x
    term, total, k = x, x, 1
    while True:
        term *= -x2
        add = term / (2 * k + 1)
        if add == 0:
            break
        total += add
        k += 1
    return total * (2 ** halvings)


def two_over_pi_words(count):
    """The first 64 * count bits of 2 / pi after the binary point, as
    64-bit words, most significant first: pi from Machin's formula in
    integers with 256 guard bits, so every bit is exact."""
    bits = 64 * count
    scale = bits + 256

    def atan_inv(n):
        x = (1 << scale) // n
        total, k, n2 = x, 1, n * n
        while x:
            x //= n2
            total += -(x // (2 * k + 1)) if k % 2 else x // (2 * k + 1)
            k += 1
        return total

    pi_scaled = 16 * atan_inv(5) - 4 * atan_inv(239)
    value = (1 << (bits + 1 + scale)) // pi_scaled
    return [(value >> (64 * (count - 1 - i))) & ((1 << 64) - 1) for i in range(count)]


def word_table(out, name, count, note):
    out.append(f"/// {note}")
    out.append(f"inline constexpr std::array<std::uint64_t, {count}> {name}{{")
    for w in two_over_pi_words(count):
        out.append(f"    0x{w:016X}U,")
    out.append("};")


def to_double(value):
    # The nearest binary64, ties to even: Python's float of a Fraction
    # is correctly rounded.
    return float(Fraction(value))


def to_bits(value, bits):
    # value rounded to `bits` significant bits, so that products with
    # small integers are exact.
    f = Fraction(value)
    if f == 0:
        return 0.0
    e = 0
    while abs(f) >= 2:
        f /= 2
        e += 1
    while abs(f) < 1:
        f *= 2
        e -= 1
    scaled = f * (2 ** (bits - 1))
    n = round(scaled)
    return float(Fraction(n, 2 ** (bits - 1)) * Fraction(2) ** e)


def split(value, bits):
    hi = to_bits(value, bits)
    return hi, D(value) - D(Fraction(hi).numerator) / D(Fraction(hi).denominator)


def exact(x):
    f = Fraction(x)
    return D(f.numerator) / D(f.denominator)


def factorial(n):
    out = 1
    for i in range(2, n + 1):
        out *= i
    return out


def lines():
    ln2 = D(2).ln()
    pio2 = pi() / 2
    out = []

    def const(name, value, note):
        out.append(f"/// {note}")
        out.append(f"inline constexpr double {name} = {value.hex()};")

    ln2hi, rest = split(ln2, 40)
    const("kLn2High", ln2hi, "ln 2 to 40 bits: k times it is exact for |k| < 2^13.")
    const("kLn2Low", to_double(rest), "ln 2 minus kLn2High.")
    const("kInverseLn2", to_double(1 / ln2), "1 / ln 2.")
    ln2_near = to_double(ln2)
    const("kLn2", ln2_near, "ln 2, the nearest double.")
    const("kLn2Tail", to_double(ln2 - exact(ln2_near)), "ln 2 minus kLn2.")
    p1, rest = split(pio2, 33)
    p2, rest = split(rest, 33)
    const("kHalfPi1", p1, "pi / 2 to 33 bits: k times it is exact for |k| < 2^20.")
    const("kHalfPi2", p2, "The next 33 bits of pi / 2.")
    const("kHalfPi3", to_double(rest), "The rest of pi / 2.")
    const("kInverseHalfPi", to_double(1 / pio2), "2 / pi.")
    pi_hi = to_double(2 * pio2)
    const("kPiHigh", pi_hi, "pi.")
    const("kPiLow", to_double(2 * pio2 - exact(pi_hi)), "pi minus kPiHigh.")
    pio2_hi = to_double(pio2)
    const("kHalfPiHigh", pio2_hi, "pi / 2.")
    const("kHalfPiLow", to_double(pio2 - exact(pio2_hi)), "pi / 2 minus kHalfPiHigh.")

    def table(name, values, note):
        out.append(f"/// {note}")
        out.append(f"inline constexpr std::array<double, {len(values)}> {name}{{")
        for v in values:
            out.append(f"    {v.hex()},")
        out.append("};")

    table("kExpTaylor", [to_double(D(1) / factorial(n)) for n in range(2, 14)],
          "1 / n! for n from 2 to 13: e^r for |r| <= ln 2 / 2.")
    table("kExp2Taylor", [to_double(ln2 ** n / factorial(n)) for n in range(1, 14)],
          "(ln 2)^n / n! for n from 1 to 13: 2^f for |f| <= 1/2.")
    table("kLogSeries", [to_double(D(2) / (2 * n + 1)) for n in range(1, 12)],
          "2 / (2n + 1) for n from 1 to 11: the atanh series of the logarithm.")
    table("kSinTaylor", [to_double(D((-1) ** n) / factorial(2 * n + 1)) for n in range(1, 9)],
          "(-1)^n / (2n + 1)! for n from 1 to 8: sine for |r| <= pi / 4.")
    table("kCosTaylor", [to_double(D((-1) ** n) / factorial(2 * n)) for n in range(2, 10)],
          "(-1)^n / (2n)! for n from 2 to 9: cosine for |r| <= pi / 4.")
    table("kAtanSeries", [to_double(D((-1) ** n) / (2 * n + 1)) for n in range(1, 7)],
          "(-1)^n / (2n + 1) for n from 1 to 6: arctangent for |u| <= 1/16.")
    eighths = [atan(D(k) / 8) for k in range(0, 9)]
    highs = [to_double(v) for v in eighths]
    table("kAtanEighths", highs, "atan(k / 8) for k from 0 to 8.")
    table("kAtanEighthsLow", [to_double(v - exact(h)) for v, h in zip(eighths, highs)],
          "atan(k / 8) minus kAtanEighths[k].")
    word_table(out, "kTwoOverPi", 19,
               "2 / pi's bits after the point, most significant first: a window of 192 from any bit a double's "
               "reduction starts at.")
    return out


def render():
    head = [
        "#pragma once",
        "",
        "// Generated by tools/gen_math_constants.py; do not edit. The constants of",
        "// elementary.cpp, each computed to 80 digits and rounded once to binary64.",
        "// clang-format off",
        "",
        "#include <array>",
        "#include <cstdint>",
        "",
        "namespace rawframe::base::math_constants {",
        "",
    ]
    return "\n".join(head + lines() + ["", "} // namespace rawframe::base::math_constants", ""])


def main():
    check = len(sys.argv) > 1 and sys.argv[1] == "--check"
    text = render()
    if check:
        current = ""
        if os.path.exists(TARGET):
            with open(TARGET, encoding="utf-8") as f:
                current = f.read()
        if current != text:
            print("modules/base/src/generated/math_constants.h is stale: run tools/gen_math_constants.py")
            return 1
        print("math constants: current")
        return 0
    os.makedirs(os.path.dirname(TARGET), exist_ok=True)
    with open(TARGET, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote " + os.path.relpath(TARGET, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
