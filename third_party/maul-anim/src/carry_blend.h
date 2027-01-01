// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Leaving a motion that is no longer sampled: it runs on by the speed it
// had, that speed dies evenly, and the output passes from it to the new
// motion. One number at a time.
//
// Written anew from a specification, without the earlier code. The idea,
// known as dead blending, is Daniel Holden's. Its author here, a Claude
// model, knew from its training his article on it and that Unreal Engine
// has a node of that name, and opened neither, nor any code, while
// writing.

#ifndef MAUL_ANIM_SRC_CARRY_BLEND_H
#define MAUL_ANIM_SRC_CARRY_BLEND_H

// The defaults: 0.1 s to stop and up to 0.3 s more towards the new value.
#define MANI_CARRY_STOP_TIME  0.1f
#define MANI_CARRY_GLIDE_TIME 0.3f

typedef struct maniCarryDef
{
    // The seconds in which the old speed dies when it does not lead to the
    // new value, from 0.01 to 1.
    float stopTime;
    // The seconds that may be added while it does, from 0 to 1.
    float glideTime;
} maniCarryDef;

// What a switch keeps of the old motion, for one number.
typedef struct maniCarry
{
    float speed;
    float stopTime;
    float inverseStopTime;
} maniCarry;

// At the switch: the old motion's speed a second, and the signed distance
// from its value to the new motion's.
maniCarry maniMakeCarry(const maniCarryDef* def, float speed, float distance);

// How far the old motion has run on, time seconds after the switch.
float maniSampleCarry(const maniCarry* carry, float time);

// The new motion's share, time seconds into a transition of length
// seconds, above 0.
float maniSampleCarryShare(float time, float length);

#endif // MAUL_ANIM_SRC_CARRY_BLEND_H
