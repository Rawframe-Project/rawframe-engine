// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The four-lane steps too large to inline into both IK batches.

#include "ik_soa.h"

#include "simd.h"

// maniIkPlane on four lanes, for the lanes taken, each operation the
// scalar's in its order; a lane whose length leaves binary32's range is
// added to bad.
maniIkQ4 maniIkQ4Plane(maniIkV4 u, maniIkV4 n, maniIkV4 pole, manif4 taken, manif4* bad)
{
    manif4 zero = maniF4Zero();
    maniIkV4 none = maniIkV4Set(0.0f, 0.0f, 0.0f);
    manif4 poleLength;
    *bad = maniIkGain(*bad, taken, maniIkLengthBad(pole, &poleLength));
    n = maniIkV4Sub(n, maniIkV4Scale(u, maniIkV4Dot(n, u)));
    manif4 poled = maniF4And(taken, maniF4GT(poleLength, zero));
    manif4 nLength;
    *bad = maniIkGain(*bad, poled, maniIkLengthBad(n, &nLength));
    manif4 normal = maniF4And(poled, maniF4GT(nLength, zero));
    maniIkV4 p = maniIkV4Sub(pole, maniIkV4Scale(u, maniIkV4Dot(pole, u)));
    manif4 pLength;
    *bad = maniIkGain(*bad, normal, maniIkLengthBad(p, &pLength));
    manif4 sine = maniF4Div(pLength, poleLength);
    manif4 turned = maniF4And(normal, maniF4GT(sine, zero));
    manif4 site;
    maniIkV4 wanted = maniIkNormalizeBad(maniIkV4Cross(u, p), none, &site);
    *bad = maniIkGain(*bad, turned, site);
    maniIkV4 along = maniIkNormalizeBad(n, none, &site);
    *bad = maniIkGain(*bad, turned, site);
    maniIkQ4 full =
        maniIkQ4Half(u, maniIkV4Dot(along, wanted), maniIkV4Dot(maniIkV4Cross(along, wanted), u));
    manif4 one = maniF4Set1(1.0f);
    manif4 w = maniF4Select(maniIkGE(sine, maniF4Set1(MANI_IK_POLE_SINE)), one,
                            maniF4Div(sine, maniF4Set1(MANI_IK_POLE_SINE)));
    manif4 whole = maniIkGE(w, one);
    site = maniF4Zero();
    maniIkQ4 blended = maniIkQ4NlerpFromIdentity(full, w, &site);
    *bad = maniIkGain(*bad, maniF4And(turned, maniIkNot(whole)), site);
    return maniIkQ4Select(turned, maniIkQ4Select(whole, full, blended), maniIkQ4Identity());
}
