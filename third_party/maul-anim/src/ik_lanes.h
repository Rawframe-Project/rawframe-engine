// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The IK frame maths on four-lane vectors: a quaternion in one register
// (x, y, z, w), a vector in the first three lanes. Each lane applies
// vecmath.h's scalar expression for its component, its multiplies and
// adds in the scalar's order, so the results are the scalar code's bits
// on every backend: shuffles only move values, and a term the scalar
// subtracts is added with its sign flipped, which is exact. The fourth
// lane of a vector is never read back.

#ifndef MAUL_ANIM_SRC_IK_LANES_H
#define MAUL_ANIM_SRC_IK_LANES_H

#include "simd.h"

#include "maul-anim/base.h"

#include <string.h>

static inline manif4 maniIkLanesQuat(maniQuat q)
{
    float lanes[4];
    memcpy(lanes, &q, sizeof lanes);
    return maniF4Load(lanes);
}

static inline maniQuat maniIkLanesToQuat(manif4 v)
{
    float lanes[4];
    maniF4Store(lanes, v);
    maniQuat q;
    memcpy(&q, lanes, sizeof q);
    return q;
}

static inline manif4 maniIkLanesVec(maniVec3 v)
{
    return maniF4Set(v.x, v.y, v.z, 0.0f);
}

static inline maniVec3 maniIkLanesToVec(manif4 v)
{
    float lanes[4];
    maniF4Store(lanes, v);
    return (maniVec3){lanes[0], lanes[1], lanes[2]};
}

// maniQuatMul: each component is ((w b + x b) + y b) + z b, in the
// scalar's order, with the scalar's signs.
static inline manif4 maniIkLanesQuatMul(manif4 a, manif4 b)
{
    manif4 t0 = maniF4Mul(MANI_F4_SHUFFLE(a, 3, 3, 3, 3), b);
    manif4 t1 = maniF4Mul(MANI_F4_SHUFFLE(a, 0, 0, 0, 0), MANI_F4_SHUFFLE(b, 3, 2, 1, 0));
    manif4 t2 = maniF4Mul(MANI_F4_SHUFFLE(a, 1, 1, 1, 1), MANI_F4_SHUFFLE(b, 2, 3, 0, 1));
    manif4 t3 = maniF4Mul(MANI_F4_SHUFFLE(a, 2, 2, 2, 2), MANI_F4_SHUFFLE(b, 1, 0, 3, 2));
    manif4 r = maniF4Add(t0, maniF4FlipSigns(t1, maniF4Set(0.0f, -0.0f, 0.0f, -0.0f)));
    r = maniF4Add(r, maniF4FlipSigns(t2, maniF4Set(0.0f, 0.0f, -0.0f, -0.0f)));
    return maniF4Add(r, maniF4FlipSigns(t3, maniF4Set(-0.0f, 0.0f, 0.0f, -0.0f)));
}

// maniVec3Cross on the first three lanes.
static inline manif4 maniIkLanesCross(manif4 a, manif4 b)
{
    return maniF4Sub(maniF4Mul(MANI_F4_SHUFFLE(a, 1, 2, 0, 3), MANI_F4_SHUFFLE(b, 2, 0, 1, 3)),
                     maniF4Mul(MANI_F4_SHUFFLE(a, 2, 0, 1, 3), MANI_F4_SHUFFLE(b, 1, 2, 0, 3)));
}

// maniQuatRotate: v + w t + u x t, with t = 2 (u x v).
static inline manif4 maniIkLanesRotate(manif4 q, manif4 v)
{
    manif4 t = maniF4Mul(maniIkLanesCross(q, v), maniF4Set1(2.0f));
    manif4 r = maniF4Add(v, maniF4Mul(t, MANI_F4_SHUFFLE(q, 3, 3, 3, 3)));
    return maniF4Add(r, maniIkLanesCross(q, t));
}

// maniQuatMul and maniQuatRotate on the scalar types, through the lanes.
static inline maniQuat maniIkQuatMul(maniQuat a, maniQuat b)
{
    return maniIkLanesToQuat(maniIkLanesQuatMul(maniIkLanesQuat(a), maniIkLanesQuat(b)));
}

static inline maniVec3 maniIkQuatRotate(maniQuat q, maniVec3 v)
{
    return maniIkLanesToVec(maniIkLanesRotate(maniIkLanesQuat(q), maniIkLanesVec(v)));
}

#endif // MAUL_ANIM_SRC_IK_LANES_H
