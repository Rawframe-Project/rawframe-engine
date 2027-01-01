// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A tail's step at its reference rate, near where it hangs, is a linear
// recurrence. The step at another rate has the same roots raised to the
// ratio, so the swing keeps its period and dies as fast, and the same lag
// behind a head that moves evenly and behind one that speeds up. In
// binary64, since near a ratio of 0 the terms are differences of near
// equals.

#include "spring_rate.h"

#include "scalar.h"

#include <math.h>

// Forces near 0 push by this much, so that no case is apart; those that
// push a tail back into its head by no more than half the bone.
static const double kLeastStretch = 1e-5;
static const double kLowestStretch = -0.5;
// The most of the way to where it hangs a tail goes in a step.
static const double kMostPull = 0.98;
// The most a swing grows by in a step, for forces that push a tail back
// into its head: far past where more would change a share, and its products
// stay within binary64.
static const double kMostGrowth = 1e100;

// x to the power e, 0 for 0.
static double Power(double x, double e)
{
    return x > 0.0 ? maniPowDouble(x, e) : 0.0;
}

maniSpringShares maniSpringSharesAt(double kept, double stretch, double ratio)
{
    double p = stretch > kLowestStretch ? stretch : kLowestStretch;
    p = fabs(p) > kLeastStretch ? p : kLeastStretch;
    // The roots' half sum and product, then those of the step asked for:
    // pull is the product of 1 less each root, held the roots' product.
    double half = (1.0 + kept) / (2.0 * (1.0 + p));
    double product = kept / (1.0 + p);
    double inside = half * half - product;
    double held = 0.0;
    double pull = 0.0;
    if (inside < 0.0)
    {
        double size = Power(product, 0.5 * ratio);
        double angle = maniAtan2Double(sqrt(-inside), half);
        double s = (double)maniSin((float)(0.5 * ratio * angle));
        held = size * size;
        pull = (1.0 - size) * (1.0 - size) + 4.0 * size * s * s;
    }
    else
    {
        double root = sqrt(inside);
        double slow = Power(half + root, ratio);
        double fast = Power(product / (half + root), ratio);
        slow = slow < kMostGrowth ? slow : kMostGrowth;
        held = slow * fast;
        pull = (1.0 - slow) * (1.0 - fast);
    }
    pull = pull < kMostPull ? pull : kMostPull;
    double out = pull / (1.0 - pull);
    double push = out / p;
    double lost = 1.0 - kept;
    double way = 1.0 - lost * push / ratio;
    double head = way - held * (1.0 + out);
    double turn = 0.5 * (1.0 + way - head) - lost * push / ratio - lost * head / (p * ratio) +
                  push * (lost - 0.5 * (1.0 + kept)) / (ratio * ratio);
    return (maniSpringShares){(float)(way - head), (float)push, (float)head, (float)turn};
}
