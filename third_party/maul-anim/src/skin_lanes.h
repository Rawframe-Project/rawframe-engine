// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Skinning's steps over four vertices at once, one a lane, on the
// family's four-lane vectors. A vertex's influences are summed as the
// palettes store them, a register for each four floats of an entry; the
// four vertices' sums are then turned into a register a component, and
// everything after them (the matrices, the cofactors, the streams, the
// unit lengths) runs on lanes. Every step is skinning.c's scalar
// expression in its order, separate multiply and add only, so each lane
// gives the scalar code's bits on every backend.

#ifndef MAUL_ANIM_SRC_SKIN_LANES_H
#define MAUL_ANIM_SRC_SKIN_LANES_H

#include "simd.h"

#include <float.h>
#include <math.h>
#include <stdint.h>

#define MANI_SKIN_LANES 4u

// Four matrices, a register a component, in maniAffine's order.
typedef struct maniSkinMatrix4
{
    manif4 m[12];
} maniSkinMatrix4;

// Rows of four floats into columns: r[i]'s lane k becomes r[k]'s lane i.
static inline void maniSkinTranspose(manif4 r[4])
{
    manif4 zero = maniF4Zero();
    manif4 even = maniF4EQ(maniF4Set(0.0f, 1.0f, 0.0f, 1.0f), zero);
    manif4 low = maniF4EQ(maniF4Set(0.0f, 0.0f, 1.0f, 1.0f), zero);
    manif4 ab02 = maniF4Select(even, r[0], MANI_F4_SHUFFLE(r[1], 0, 0, 2, 2));
    manif4 ab13 = maniF4Select(even, MANI_F4_SHUFFLE(r[0], 1, 1, 3, 3), r[1]);
    manif4 cd02 = maniF4Select(even, r[2], MANI_F4_SHUFFLE(r[3], 0, 0, 2, 2));
    manif4 cd13 = maniF4Select(even, MANI_F4_SHUFFLE(r[2], 1, 1, 3, 3), r[3]);
    r[0] = maniF4Select(low, ab02, MANI_F4_SHUFFLE(cd02, 0, 1, 0, 1));
    r[1] = maniF4Select(low, ab13, MANI_F4_SHUFFLE(cd13, 0, 1, 0, 1));
    r[2] = maniF4Select(low, MANI_F4_SHUFFLE(ab02, 2, 3, 2, 3), cd02);
    r[3] = maniF4Select(low, MANI_F4_SHUFFLE(ab13, 2, 3, 2, 3), cd13);
}

// (a x + b y) + c z, skinning's sum of three products.
static inline manif4 maniSkinSum3(manif4 a, manif4 x, manif4 b, manif4 y, manif4 c, manif4 z)
{
    return maniF4Add(maniF4Add(maniF4Mul(a, x), maniF4Mul(b, y)), maniF4Mul(c, z));
}

static inline manif4 maniSkinCross(manif4 a, manif4 b, manif4 c, manif4 d)
{
    return maniF4Sub(maniF4Mul(a, b), maniF4Mul(c, d));
}

// Cofactor: the cofactor matrices times their determinants' signs.
static inline void maniSkinCofactor4(const maniSkinMatrix4* matrix, manif4 c[9])
{
    const manif4* a = matrix->m;
    const manif4* b = matrix->m + 3;
    const manif4* d = matrix->m + 6;
    manif4 bd[3] = {maniSkinCross(b[1], d[2], b[2], d[1]), maniSkinCross(b[2], d[0], b[0], d[2]),
                    maniSkinCross(b[0], d[1], b[1], d[0])};
    manif4 da[3] = {maniSkinCross(d[1], a[2], d[2], a[1]), maniSkinCross(d[2], a[0], d[0], a[2]),
                    maniSkinCross(d[0], a[1], d[1], a[0])};
    manif4 ab[3] = {maniSkinCross(a[1], b[2], a[2], b[1]), maniSkinCross(a[2], b[0], a[0], b[2]),
                    maniSkinCross(a[0], b[1], a[1], b[0])};
    manif4 det = maniSkinSum3(a[0], bd[0], a[1], bd[1], a[2], bd[2]);
    manif4 sign = maniF4Select(maniF4LT(det, maniF4Zero()), maniF4Set1(-1.0f), maniF4Set1(1.0f));
    for (int k = 0; k < 3; ++k)
    {
        c[k] = maniF4Mul(sign, bd[k]);
        c[3 + k] = maniF4Mul(sign, da[k]);
        c[6 + k] = maniF4Mul(sign, ab[k]);
    }
}

// Unit's common case: v to unit length, and the lanes it serves as a
// mask. The others, whose squared length is no normal binary32, keep no
// result: the scalar code gives theirs from v.
static inline int32_t maniSkinUnit4(const manif4 v[3], manif4 out[3])
{
    manif4 squared = maniSkinSum3(v[0], v[0], v[1], v[1], v[2], v[2]);
    // At least FLT_MIN and at most FLT_MAX, said by the values beside them.
    manif4 normal = maniF4And(maniF4GT(squared, maniF4Set1(FLT_MIN - FLT_TRUE_MIN)),
                              maniF4LT(squared, maniF4Set1(INFINITY)));
    manif4 inverse = maniF4Div(maniF4Set1(1.0f), maniF4Sqrt(squared));
    for (int k = 0; k < 3; ++k)
    {
        out[k] = maniF4Mul(v[k], inverse);
    }
    return maniF4LaneMask(normal);
}

// DualMatrix past its sums, given a register a component (the real and
// dual parts, S's rows): the real part to unit length, t, and [R S | t].
static inline void maniSkinDualMatrix4(const manif4 real[4], const manif4 dual[4],
                                       manif4 scale[3][4], maniSkinMatrix4* out)
{
    manif4 one = maniF4Set1(1.0f);
    manif4 two = maniF4Set1(2.0f);
    manif4 squared = maniF4Add(maniSkinSum3(real[0], real[0], real[1], real[1], real[2], real[2]),
                               maniF4Mul(real[3], real[3]));
    manif4 inverse = maniF4Div(one, maniF4Sqrt(squared));
    manif4 x = maniF4Mul(real[0], inverse);
    manif4 y = maniF4Mul(real[1], inverse);
    manif4 z = maniF4Mul(real[2], inverse);
    manif4 w = maniF4Mul(real[3], inverse);
    manif4 e0 = maniF4Mul(dual[0], inverse);
    manif4 e1 = maniF4Mul(dual[1], inverse);
    manif4 e2 = maniF4Mul(dual[2], inverse);
    manif4 e3 = maniF4Mul(dual[3], inverse);
    out->m[9] = maniF4Mul(
        two, maniF4Add(maniF4Sub(maniSkinCross(e0, w, e3, x), maniF4Mul(e1, z)), maniF4Mul(e2, y)));
    out->m[10] = maniF4Mul(
        two, maniF4Add(maniF4Sub(maniSkinCross(e1, w, e3, y), maniF4Mul(e2, x)), maniF4Mul(e0, z)));
    out->m[11] = maniF4Mul(
        two, maniF4Add(maniF4Sub(maniSkinCross(e2, w, e3, z), maniF4Mul(e0, y)), maniF4Mul(e1, x)));
    // maniAffineFromTrs of the turn alone.
    manif4 xx = maniF4Mul(x, x);
    manif4 yy = maniF4Mul(y, y);
    manif4 zz = maniF4Mul(z, z);
    manif4 xy = maniF4Mul(x, y);
    manif4 xz = maniF4Mul(x, z);
    manif4 yz = maniF4Mul(y, z);
    manif4 wx = maniF4Mul(w, x);
    manif4 wy = maniF4Mul(w, y);
    manif4 wz = maniF4Mul(w, z);
    manif4 r[9] = {
        maniF4Sub(one, maniF4Mul(two, maniF4Add(yy, zz))),
        maniF4Mul(two, maniF4Add(xy, wz)),
        maniF4Mul(two, maniF4Sub(xz, wy)),
        maniF4Mul(two, maniF4Sub(xy, wz)),
        maniF4Sub(one, maniF4Mul(two, maniF4Add(xx, zz))),
        maniF4Mul(two, maniF4Add(yz, wx)),
        maniF4Mul(two, maniF4Add(xz, wy)),
        maniF4Mul(two, maniF4Sub(yz, wx)),
        maniF4Sub(one, maniF4Mul(two, maniF4Add(xx, yy))),
    };
    for (int c = 0; c < 3; ++c)
    {
        for (int k = 0; k < 3; ++k)
        {
            out->m[3 * c + k] =
                maniSkinSum3(r[k], scale[0][c], r[3 + k], scale[1][c], r[6 + k], scale[2][c]);
        }
    }
}

#endif // MAUL_ANIM_SRC_SKIN_LANES_H
