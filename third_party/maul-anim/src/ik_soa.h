// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Four IK chains at once, one per lane: vectors and quaternions as a
// register per component. Every operation is vecmath.h's or
// ik_frame.h's scalar expression in its order, so each lane gives the
// scalar code's bits on every backend. The binary32 lengths and
// normalizes report the lanes whose sum of squares is out of range and
// whose vector is not zero (ik_frame.h's scaled forms, which the lanes
// do not take): the caller solves those lanes with the scalar code.

#ifndef MAUL_ANIM_SRC_IK_SOA_H
#define MAUL_ANIM_SRC_IK_SOA_H

#include "simd.h"

#include "maul-anim/base.h"

typedef struct maniIkV4
{
    manif4 x;
    manif4 y;
    manif4 z;
} maniIkV4;

typedef struct maniIkQ4
{
    manif4 x;
    manif4 y;
    manif4 z;
    manif4 w;
} maniIkQ4;

static inline manif4 maniIkAllOnes(void)
{
    return maniF4EQ(maniF4Zero(), maniF4Zero());
}

static inline manif4 maniIkNot(manif4 m)
{
    return maniF4Xor(m, maniIkAllOnes());
}

static inline manif4 maniIkOr(manif4 a, manif4 b)
{
    return maniF4Select(a, a, b);
}

// a >= b and a <= b, false where either is NaN as in C.
static inline manif4 maniIkGE(manif4 a, manif4 b)
{
    return maniIkOr(maniF4GT(a, b), maniF4EQ(a, b));
}

static inline manif4 maniIkLE(manif4 a, manif4 b)
{
    return maniIkOr(maniF4LT(a, b), maniF4EQ(a, b));
}

// fabsf: the sign bit cleared.
static inline manif4 maniIkAbs(manif4 a)
{
    return maniF4And(a, maniF4Xor(maniIkAllOnes(), maniF4Set1(-0.0f)));
}

static inline maniIkV4 maniIkV4Add(maniIkV4 a, maniIkV4 b)
{
    return (maniIkV4){maniF4Add(a.x, b.x), maniF4Add(a.y, b.y), maniF4Add(a.z, b.z)};
}

static inline maniIkV4 maniIkV4Sub(maniIkV4 a, maniIkV4 b)
{
    return (maniIkV4){maniF4Sub(a.x, b.x), maniF4Sub(a.y, b.y), maniF4Sub(a.z, b.z)};
}

static inline maniIkV4 maniIkV4Scale(maniIkV4 a, manif4 s)
{
    return (maniIkV4){maniF4Mul(a.x, s), maniF4Mul(a.y, s), maniF4Mul(a.z, s)};
}

static inline manif4 maniIkV4Dot(maniIkV4 a, maniIkV4 b)
{
    return maniF4Add(maniF4Add(maniF4Mul(a.x, b.x), maniF4Mul(a.y, b.y)), maniF4Mul(a.z, b.z));
}

static inline maniIkV4 maniIkV4Cross(maniIkV4 a, maniIkV4 b)
{
    return (maniIkV4){maniF4Sub(maniF4Mul(a.y, b.z), maniF4Mul(a.z, b.y)),
                      maniF4Sub(maniF4Mul(a.z, b.x), maniF4Mul(a.x, b.z)),
                      maniF4Sub(maniF4Mul(a.x, b.y), maniF4Mul(a.y, b.x))};
}

static inline maniIkV4 maniIkV4Select(manif4 m, maniIkV4 a, maniIkV4 b)
{
    return (maniIkV4){maniF4Select(m, a.x, b.x), maniF4Select(m, a.y, b.y),
                      maniF4Select(m, a.z, b.z)};
}

static inline maniIkV4 maniIkV4Set(float x, float y, float z)
{
    return (maniIkV4){maniF4Set1(x), maniF4Set1(y), maniF4Set1(z)};
}

static inline maniIkQ4 maniIkQ4Select(manif4 m, maniIkQ4 a, maniIkQ4 b)
{
    return (maniIkQ4){maniF4Select(m, a.x, b.x), maniF4Select(m, a.y, b.y),
                      maniF4Select(m, a.z, b.z), maniF4Select(m, a.w, b.w)};
}

static inline maniIkQ4 maniIkQ4Identity(void)
{
    return (maniIkQ4){maniF4Zero(), maniF4Zero(), maniF4Zero(), maniF4Set1(1.0f)};
}

static inline maniIkQ4 maniIkQ4Neg(maniIkQ4 q)
{
    return (maniIkQ4){maniF4Neg(q.x), maniF4Neg(q.y), maniF4Neg(q.z), maniF4Neg(q.w)};
}

// maniQuatMul: each component ((w b + x b) + y b) + z b with the
// scalar's signs.
static inline maniIkQ4 maniIkQ4Mul(maniIkQ4 a, maniIkQ4 b)
{
    return (maniIkQ4){maniF4Sub(maniF4Add(maniF4Add(maniF4Mul(a.w, b.x), maniF4Mul(a.x, b.w)),
                                          maniF4Mul(a.y, b.z)),
                                maniF4Mul(a.z, b.y)),
                      maniF4Add(maniF4Add(maniF4Sub(maniF4Mul(a.w, b.y), maniF4Mul(a.x, b.z)),
                                          maniF4Mul(a.y, b.w)),
                                maniF4Mul(a.z, b.x)),
                      maniF4Add(maniF4Sub(maniF4Add(maniF4Mul(a.w, b.z), maniF4Mul(a.x, b.y)),
                                          maniF4Mul(a.y, b.x)),
                                maniF4Mul(a.z, b.w)),
                      maniF4Sub(maniF4Sub(maniF4Sub(maniF4Mul(a.w, b.w), maniF4Mul(a.x, b.x)),
                                          maniF4Mul(a.y, b.y)),
                                maniF4Mul(a.z, b.z))};
}

// maniQuatRotate: v + w t + u x t, with t = 2 (u x v).
static inline maniIkV4 maniIkQ4Rotate(maniIkQ4 q, maniIkV4 v)
{
    maniIkV4 u = {q.x, q.y, q.z};
    maniIkV4 t = maniIkV4Scale(maniIkV4Cross(u, v), maniF4Set1(2.0f));
    return maniIkV4Add(maniIkV4Add(v, maniIkV4Scale(t, q.w)), maniIkV4Cross(u, t));
}

// The lanes a binary32 sum of squares cannot serve: out of range with
// a vector not zero.
static inline manif4 maniIkSoaBad(manif4 s, manif4 zero)
{
    manif4 inRange =
        maniF4And(maniIkGE(s, maniF4Set1(0x1p-100f)), maniIkLE(s, maniF4Set1(0x1p100f)));
    return maniF4Select(maniIkOr(inRange, zero), maniF4Zero(), maniIkAllOnes());
}

static inline manif4 maniIkV4IsZero(maniIkV4 v)
{
    manif4 z = maniF4Zero();
    return maniF4And(maniF4And(maniF4EQ(v.x, z), maniF4EQ(v.y, z)), maniF4EQ(v.z, z));
}

// maniIkLength; *bad gains the lanes it cannot serve.
static inline manif4 maniIkV4Length(maniIkV4 v, manif4* bad)
{
    manif4 s = maniIkV4Dot(v, v);
    *bad = maniIkOr(*bad, maniIkSoaBad(s, maniIkV4IsZero(v)));
    return maniF4Sqrt(s);
}

// maniIkNormalize; a zero vector takes the fallback, as the scalar's.
static inline maniIkV4 maniIkV4Normalize(maniIkV4 v, maniIkV4 fallback, manif4* bad)
{
    manif4 s = maniIkV4Dot(v, v);
    manif4 zero = maniIkV4IsZero(v);
    *bad = maniIkOr(*bad, maniIkSoaBad(s, zero));
    manif4 l = maniF4Sqrt(s);
    maniIkV4 n = {maniF4Div(v.x, l), maniF4Div(v.y, l), maniF4Div(v.z, l)};
    return maniIkV4Select(zero, fallback, n);
}

// maniIkQuatNormalize; a zero quaternion gives the identity.
static inline maniIkQ4 maniIkQ4Normalize(maniIkQ4 q, manif4* bad)
{
    manif4 s = maniF4Add(
        maniF4Add(maniF4Add(maniF4Mul(q.x, q.x), maniF4Mul(q.y, q.y)), maniF4Mul(q.z, q.z)),
        maniF4Mul(q.w, q.w));
    manif4 z = maniF4Zero();
    manif4 zero = maniF4And(maniIkV4IsZero((maniIkV4){q.x, q.y, q.z}), maniF4EQ(q.w, z));
    *bad = maniIkOr(*bad, maniIkSoaBad(s, zero));
    manif4 l = maniF4Sqrt(s);
    maniIkQ4 n = {maniF4Div(q.x, l), maniF4Div(q.y, l), maniF4Div(q.z, l), maniF4Div(q.w, l)};
    return maniIkQ4Select(zero, maniIkQ4Identity(), n);
}

// maniIkNlerp from the identity: a + t (b - a) with a the identity,
// b negated where the dot is negative.
static inline maniIkQ4 maniIkQ4NlerpFromIdentity(maniIkQ4 b, manif4 t, manif4* bad)
{
    manif4 z = maniF4Zero();
    manif4 one = maniF4Set1(1.0f);
    manif4 dot =
        maniF4Add(maniF4Add(maniF4Add(maniF4Mul(z, b.x), maniF4Mul(z, b.y)), maniF4Mul(z, b.z)),
                  maniF4Mul(one, b.w));
    b = maniIkQ4Select(maniF4LT(dot, z), maniIkQ4Neg(b), b);
    maniIkQ4 r = {maniF4Add(z, maniF4Mul(t, maniF4Sub(b.x, z))),
                  maniF4Add(z, maniF4Mul(t, maniF4Sub(b.y, z))),
                  maniF4Add(z, maniF4Mul(t, maniF4Sub(b.z, z))),
                  maniF4Add(one, maniF4Mul(t, maniF4Sub(b.w, one)))};
    return maniIkQ4Normalize(r, bad);
}

// maniIkHalf: the turn about unit u by the angle of cosine c and sine s.
static inline maniIkQ4 maniIkQ4Half(maniIkV4 u, manif4 c, manif4 s)
{
    manif4 z = maniF4Zero();
    manif4 l = maniF4Sqrt(maniF4Add(maniF4Mul(c, c), maniF4Mul(s, s)));
    manif4 some = maniF4GT(l, z);
    c = maniF4Div(c, l);
    s = maniF4Div(s, l);
    manif4 two = maniF4Set1(2.0f);
    manif4 half = maniF4Set1(0.5f);
    manif4 one = maniF4Set1(1.0f);
    manif4 w1 = maniF4Sqrt(maniF4Mul(half, maniF4Add(one, c)));
    manif4 x1 = maniF4Div(s, maniF4Mul(two, w1));
    manif4 x2 = maniF4Sqrt(maniF4Mul(half, maniF4Sub(one, c)));
    x2 = maniF4Select(maniF4LT(s, z), maniF4Neg(x2), x2);
    manif4 w2 = maniF4Div(s, maniF4Mul(two, x2));
    manif4 positive = maniIkGE(c, z);
    manif4 w = maniF4Select(positive, w1, w2);
    manif4 x = maniF4Select(positive, x1, x2);
    maniIkQ4 q = {maniF4Mul(u.x, x), maniF4Mul(u.y, x), maniF4Mul(u.z, x), w};
    return maniIkQ4Select(some, q, maniIkQ4Identity());
}

// Below this sine of the pole's angle to the aim line the pole's plane
// blends toward the chain's own (ik_frame.c's POLE_SINE).
#define MANI_IK_POLE_SINE 0.05f

// A bad lane's mask gains a site's bad lanes where the scalar code
// computes that site.
static inline manif4 maniIkGain(manif4 bad, manif4 taken, manif4 site)
{
    return maniIkOr(bad, maniF4And(taken, site));
}

// A length or normalize's bad lanes alone.
static inline manif4 maniIkLengthBad(maniIkV4 v, manif4* length)
{
    manif4 bad = maniF4Zero();
    *length = maniIkV4Length(v, &bad);
    return bad;
}

static inline maniIkV4 maniIkNormalizeBad(maniIkV4 v, maniIkV4 fallback, manif4* bad)
{
    *bad = maniF4Zero();
    return maniIkV4Normalize(v, fallback, bad);
}

// maniIkPlane on four lanes, for the lanes taken. Defined once, in
// ik_soa.c, for both batches.
maniIkQ4 maniIkQ4Plane(maniIkV4 u, maniIkV4 n, maniIkV4 pole, manif4 taken, manif4* bad);

// Lanes kept as four floats per component, one lane per solve.
static inline void maniIkPutVec(float to[3][4], int k, maniVec3 v)
{
    to[0][k] = v.x;
    to[1][k] = v.y;
    to[2][k] = v.z;
}

static inline maniIkV4 maniIkLoadVec(const float from[3][4])
{
    return (maniIkV4){maniF4Load(from[0]), maniF4Load(from[1]), maniF4Load(from[2])};
}

static inline void maniIkStoreVec(float to[3][4], maniIkV4 v)
{
    maniF4Store(to[0], v.x);
    maniF4Store(to[1], v.y);
    maniF4Store(to[2], v.z);
}

static inline maniIkQ4 maniIkLoadQuat(const float from[4][4])
{
    return (maniIkQ4){maniF4Load(from[0]), maniF4Load(from[1]), maniF4Load(from[2]),
                      maniF4Load(from[3])};
}

static inline void maniIkStoreQuat(float to[4][4], maniIkQ4 q)
{
    maniF4Store(to[0], q.x);
    maniF4Store(to[1], q.y);
    maniF4Store(to[2], q.z);
    maniF4Store(to[3], q.w);
}

static inline maniVec3 maniIkVecAt(const float from[3][4], int k)
{
    return (maniVec3){from[0][k], from[1][k], from[2][k]};
}

static inline maniQuat maniIkQuatAt(const float from[4][4], int k)
{
    return (maniQuat){from[0][k], from[1][k], from[2][k], from[3][k]};
}

static inline void maniIkPutQuat(float to[4][4], int k, maniQuat q)
{
    to[0][k] = q.x;
    to[1][k] = q.y;
    to[2][k] = q.z;
    to[3][k] = q.w;
}

static inline void maniIkCopyLane(float* lanes, int to, int from)
{
    lanes[to] = lanes[from];
}

// The lanes whose two vectors' components are all finite with the
// largest in [2^-24, 2^24], which maniIkRescale leaves as they are.
static inline manif4 maniIkOrdinary(maniIkV4 a, maniIkV4 b)
{
    const manif4 c[6] = {a.x, a.y, a.z, b.x, b.y, b.z};
    manif4 finite = maniIkAllOnes();
    manif4 largest = maniF4Zero();
    for (int i = 0; i < 6; ++i)
    {
        finite = maniF4And(finite, maniF4EQ(maniF4Sub(c[i], c[i]), maniF4Zero()));
        largest = maniF4Max(largest, maniIkAbs(c[i]));
    }
    return maniF4And(finite, maniF4And(maniIkGE(largest, maniF4Set1(0x1p-24f)),
                                       maniIkLE(largest, maniF4Set1(0x1p24f))));
}

#endif // MAUL_ANIM_SRC_IK_SOA_H
