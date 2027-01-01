// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Written anew from a specification, without the earlier code; the header
// says what its author knew before.
//
// The old speed v dies evenly over a time S, v (1 - t / S), so the motion
// runs on by v t (1 - t / (2 S)) and rests |v| S / 2 away. Of all ways to
// stop within a distance, braking evenly has the smallest peak: covering R
// from speed v takes at least v^2 / (2 R), which only a constant braking
// meets.
//
// S is the shortest stop, plus more where the new value lies further ahead
// than that stop reaches. The rest of the way, r, and the most the glide
// may add, |v| G / 2, are two limits on the extra distance; the smooth
// value below both is the one whose reciprocal is the sum of theirs. As a
// time it is G / (1 + |v| G / (2 r)). So the motion never runs past the
// new value unless its shortest stop does, by at most |v| stopTime / 2.

#include "carry_blend.h"

#include <math.h>

maniCarry maniMakeCarry(const maniCarryDef* def, float speed, float distance)
{
    float magnitude = fabsf(speed);
    // The distance along the motion, and what the shortest stop leaves of
    // it; minus infinity at worst, never NaN.
    float ahead = speed < 0.0f ? -distance : distance;
    float left = ahead - 0.5f * def->stopTime * magnitude;
    float glide = 0.0f;
    if (left > 0.0f)
    {
        // The quotient may be infinite, which adds nothing.
        glide = def->glideTime / (1.0f + 0.5f * def->glideTime * magnitude / left);
    }
    float stopTime = def->stopTime + glide;
    maniCarry carry = {speed, stopTime, 1.0f / stopTime};
    return carry;
}

float maniSampleCarry(const maniCarry* carry, float time)
{
    float t = time < carry->stopTime ? time : carry->stopTime;
    // The seconds at full speed that cover the same way, at most 1, so the
    // product with any finite speed is finite.
    float seconds = t * (1.0f - 0.5f * t * carry->inverseStopTime);
    return carry->speed * seconds;
}

float maniSampleCarryShare(float time, float length)
{
    float s = time / length;
    s = s < 1.0f ? s : 1.0f;
    // Starts and ends flat, so the output starts at the old speed and ends
    // at the new one, and is exactly 0 and 1 there.
    return s * s * (3.0f - 2.0f * s);
}
