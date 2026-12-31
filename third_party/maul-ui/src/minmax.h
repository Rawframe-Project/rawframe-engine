// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The larger and the smaller of two numbers, for all of the library. The
// C library's fmax and fmin are not called (tools/libm-allowed.txt): of a
// zero and a negative zero they may return either, and compilers and C
// libraries do differ there, which would show in the bytes of a layout or
// a draw list. Here the second of two equal numbers is taken. A NaN, which
// lengths that overflow can give, loses to a number, as it does there.
// Inlined, they are faster in the solver's inner loops too, where GCC
// calls the C library for each.

#ifndef MAUL_UI_SRC_MINMAX_H
#define MAUL_UI_SRC_MINMAX_H

static inline float muiMax(float a, float b)
{
    return a > b || b != b ? a : b;
}

static inline float muiMin(float a, float b)
{
    return a < b || b != b ? a : b;
}

static inline double muiMaxDouble(double a, double b)
{
    return a > b || b != b ? a : b;
}

static inline double muiMinDouble(double a, double b)
{
    return a < b || b != b ? a : b;
}

#endif // MAUL_UI_SRC_MINMAX_H
