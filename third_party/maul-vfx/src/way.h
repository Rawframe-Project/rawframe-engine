// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The births a distance curve owes along an instance's way, counted as a
// function of how far it has gone: a step's births are the count at its end
// less those given, so nothing adds up from step to step, and where the
// curve is 0 every step length finds the same count, to the bit.

#ifndef MAUL_VFX_SRC_WAY_H
#define MAUL_VFX_SRC_WAY_H

#include "effect.h"

// Where an emitter's count along the way is. By a travel the births are
// scale times what the curve owes from the start of stretch on, plus base.
typedef struct mvfxWayCursor
{
    double stretch;
    double base;
    double scale;
    // The births given since stretch, and the travel they were counted by.
    double given;
    double travel;
    // What was owed there past the last birth.
    double carry;
    // The same by the end of the step being taken, and the births it owes.
    double nextTravel;
    double nextCarry;
    double owed;
} mvfxWayCursor;

// The cursor of an emitter that has gone nowhere.
mvfxWayCursor mvfxStartWay(void);

// Counts the whole births an emitter with a distance curve owes over a
// step, into owed: the step begins at travel and goes distance on, its rates
// times scale. A new scale, or a travel that is not the last step's end,
// keeps what is owed past the last birth.
void mvfxCountWay(const mvfxCompiledEmitter* emitter, mvfxWayCursor* cursor, double travel,
                  double distance, double scale);

// The share of the counted step's way at which its birth-th birth, from 1
// up to owed, falls.
double mvfxWayShare(const mvfxCompiledEmitter* emitter, const mvfxWayCursor* cursor, double birth);

// Ends the counted step: its births are given.
void mvfxEndWay(mvfxWayCursor* cursor);

#endif
