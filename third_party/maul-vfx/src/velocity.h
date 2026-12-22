// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Initial velocities: a direction from the mode (the shape's normal, away
// from its center, within a cone, fixed), blended toward a uniformly
// random one, times a speed drawn from its source.

#ifndef MAUL_VFX_SRC_VELOCITY_H
#define MAUL_VFX_SRC_VELOCITY_H

#include "shape.h"
#include "value.h"

// A velocity as the step draws it: its direction normalized, its cone's
// cosine and a basis about its axis.
typedef struct mvfxCompiledVelocity
{
    mvfxDirectionMode mode;
    float direction[3];
    float tangentA[3];
    float tangentB[3];
    float coneCosine;
    float randomize;
    mvfxCompiledScalar speed;
} mvfxCompiledVelocity;

// Whether a velocity is valid: mvfx_errorLimit for a direction or a
// speed past MVFX_MAX_EXTENT, mvfx_errorInvalid for anything else wrong.
// Names the field it refuses below at.
mvfxResult mvfxCheckVelocity(const mvfxFieldPath* at, const mvfxVelocity* velocity,
                             bool hasDuration, int32_t parameterCount);

// Compiles a valid velocity, its speed's table into space.
void mvfxCompileVelocity(const mvfxVelocity* velocity, bool hasDuration, mvfxTableSpace* space,
                         mvfxCompiledVelocity* out);

// The initial velocity of a particle born at a shape's sample, from four
// random words; its speed read at an age with an instance's parameters.
void mvfxDrawVelocity(const mvfxCompiledVelocity* velocity, const mvfxShapeSample* sample,
                      float age, const float (*parameters)[4], mvfxWords4 words, float out[3]);

#endif
