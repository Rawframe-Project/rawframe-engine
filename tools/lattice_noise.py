# SPDX-FileCopyrightText: 2026 Sirac Ozmen
# SPDX-FileCopyrightText: 2014-2019 Melissa O'Neill and the PCG Project contributors
# SPDX-License-Identifier: LicenseRef-Rawframe-Source-Available AND MIT
#
# `pcg` takes the steps of pcg-c's 32-bit generator (RXS-M-XS).
"""The noise the sample games' pictures are made of, for the tools that write them."""

import math

MASK = 0xFFFFFFFF


def pcg(value):
    # As rawframe/base/pcg.h has it.
    state = ((value & MASK) * 747796405 + 2891336453) & MASK
    word = (((state >> ((state >> 28) + 4)) ^ state) * 277803737) & MASK
    return (word >> 22) ^ word


def lattice(x, y, period=None, seed=0):
    # Nought to one at a whole place, the same each time, and the same again
    # after `period`, so a picture tiles.
    if period is not None:
        x, y = x % period, y % period
    return pcg(x + pcg(y + pcg(seed))) / MASK


def noise(u, v, period, seed):
    # Smooth between whole places.
    x, y = math.floor(u), math.floor(v)
    fx, fy = u - x, v - y
    sx, sy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    top = lattice(x, y, period, seed) * (1 - sx) + lattice(x + 1, y, period, seed) * sx
    bottom = lattice(x, y + 1, period, seed) * (1 - sx) + lattice(x + 1, y + 1, period, seed) * sx
    return top * (1 - sy) + bottom * sy
