// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A cover's map made anew from the particles as a step left them.

#ifndef MAUL_VFX_SRC_COVER_STEP_H
#define MAUL_VFX_SRC_COVER_STEP_H

#include "instance.h"

// A map's units in an optical depth of 1, and the most a cell holds: a
// depth of 1,024, far past the 17 or so that leave no light in binary32.
// A cell takes its sum up to it and exactly it past it, so the order of
// the sum never shows.
#define MVFX_COVER_UNITS   16384.0f
#define MVFX_COVER_CEILING (1 << 24)

// Whether a cover's light has a direction: the one away from it, and the
// map's two edges, unit vectors at right angles that turn with it without a
// jump but where it passes through the horizon (Duff et al., "Building an
// Orthonormal Basis, Revisited", 2017, about Y). In binary64 throughout: a
// place put together again from its parts along them is off by their
// rounding times its distance from the world's origin.
MVFX_NODISCARD bool mvfxCoverAxes(const mvfxInstance* instance, const mvfxCoverDef* def,
                                  double axes[3][3]);

// Fills each of an instance's covers from the particles of the emitters
// in it, and gives each of those particles its cover.
void mvfxStepCovers(mvfxInstance* instance);

// The edge of a filled cover's cells, in the world's lengths.
double mvfxCoverCell(const mvfxCoverState* state);

#endif
