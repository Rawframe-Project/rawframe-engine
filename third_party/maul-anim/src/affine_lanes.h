// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// maniAffineMul on four lanes, a matrix's column a register: the scalar's
// products and sums in the scalar's order, so the scalar's bits. The
// model pass and the skinning palette compose through it.

#ifndef MAUL_ANIM_SRC_AFFINE_LANES_H
#define MAUL_ANIM_SRC_AFFINE_LANES_H

#include "simd.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

// An affine matrix's three columns and translation, loaded from its
// twelve floats; the fourth lane of each is not used.
static inline void maniAffineLanesLoad(const float* m, manif4 a[4])
{
    a[0] = maniF4Load(m);
    a[1] = maniF4Load(m + 3);
    a[2] = maniF4Load(m + 6);
    a[3] = MANI_F4_SHUFFLE(maniF4Load(m + 8), 1, 2, 3, 3);
}

// maniAffineMul of a and b into c, b's twelve floats step apart: each
// column a's three columns times b's entries, the translation's then plus
// a's.
static inline void maniAffineLanesMul(const manif4 a[4], const float* b, size_t step, manif4 c[4])
{
    for (size_t j = 0; j < 4; ++j)
    {
        c[j] = maniF4Add(maniF4Add(maniF4Mul(a[0], maniF4Set1(b[3 * j * step])),
                                   maniF4Mul(a[1], maniF4Set1(b[(3 * j + 1) * step]))),
                         maniF4Mul(a[2], maniF4Set1(b[(3 * j + 2) * step])));
    }
    c[3] = maniF4Add(c[3], a[3]);
}

// Columns c into a matrix's twelve floats at to, each store's fourth lane
// overwritten by the next. The last matrix's translation goes through a
// copy, so no store passes the matrices' end.
static inline void maniAffineLanesStore(const manif4 c[4], float* to, bool last)
{
    maniF4Store(to, c[0]);
    maniF4Store(to + 3, c[1]);
    maniF4Store(to + 6, c[2]);
    if (!last)
    {
        maniF4Store(to + 9, c[3]);
        return;
    }
    float t[4];
    maniF4Store(t, c[3]);
    memcpy(to + 9, t, 3 * sizeof(float));
}

#endif // MAUL_ANIM_SRC_AFFINE_LANES_H
