// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What linear drag does to a motion over a span, exactly: the integrator's
// factors (integrate.h) and a flight's between its contacts (bounce.h).

#ifndef MAUL_VFX_SRC_DRAG_H
#define MAUL_VFX_SRC_DRAG_H

// The factors drag gives a span: how much velocity is left (e), how far
// a velocity carries (h phi1) and how far an acceleration pushes
// (h^2 phi2).
typedef struct mvfxDragFactors
{
    float decay;
    float carry;
    float push;
} mvfxDragFactors;

// The factors of drag k a second over a span of seconds, in binary64.
mvfxDragFactors mvfxDragFactorsOf(double drag, double seconds);

#endif
