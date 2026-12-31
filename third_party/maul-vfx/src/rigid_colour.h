// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The pair pool's runs coloured for the pair passes (coloured
// Gauss-Seidel): no two runs of a colour share a body, so a colour's runs
// may be solved in any order, the GPU's at once.

#ifndef MAUL_VFX_SRC_RIGID_COLOUR_H
#define MAUL_VFX_SRC_RIGID_COLOUR_H

#include "instance.h"

// The colours a run may take, a bit each of a body's word, and the rounds
// they are found in. A fixed number of both, so that what the passes wait
// for does not grow with the bodies that touch one: with a colour for each,
// a hundred boxes on a large one held an integrated GPU for 200 ms a frame.
#define MVFX_PAIR_COLOURS 32
#define MVFX_PAIR_ROUNDS  64

// Colours the runs of state's pair pool among its first count bodies, as
// Jones and Plassmann's rule over fixed priorities gives: a run of bodies
// a below b has the first word of the hash of (a, b, a salt, 0), higher
// first and the lower pool index on a tie; greedy in that order, each run
// takes the least colour no run sharing a body with it has taken. A run that
// finds none of MVFX_PAIR_COLOURS free, or whose turn does not come within
// MVFX_PAIR_ROUNDS rounds, has none, and the passes solve those together
// (mvfxPairPass). Leaves the runs' starts, their order for the passes (by
// colour, then pool order, those without one last), how many there are and
// have one, and each body's count of those without.
void mvfxColourBodyPairs(mvfxEmitterState* state, int32_t count);

#endif
