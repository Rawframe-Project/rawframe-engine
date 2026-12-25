// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Covers (maul-vfx/cover.h): the def's checks, and an instance's map: where
// it lies in the instance's block, and its start and reset.

#ifndef MAUL_VFX_SRC_COVER_H
#define MAUL_VFX_SRC_COVER_H

#include "allocator.h"
#include "field_path.h"

#include "maul-vfx/cover.h"

#include <stdbool.h>
#include <stdint.h>

// A particle as its cover sees it: its place along the map's two edges and
// away from the light, in the world's lengths; its disc's radius, below 0
// for a particle left out; and the optical depth at its middle, below 0
// for one of an emitter that hides nothing (MVFX_COVER_READS).
typedef struct mvfxCoverDisc
{
    double at[3];
    float radius;
    float depth;
} mvfxCoverDisc;

// The depth of a particle that reads the cover and is no part of the body.
#define MVFX_COVER_READS (-1.0f)

// No size of cell held: the body's first step takes the one it needs.
#define MVFX_COVER_NO_SIZE INT32_MIN

typedef struct mvfxCoverState
{
    // The slices from the light on, each its cells row by row: the optical
    // depth from the light to the slice's end in units of 2^-14, at most
    // MVFX_COVER_CEILING (cover_step.h). NULL in a planned instance.
    uint32_t* map;
    // Room for the particles of the emitters in it.
    mvfxCoverDisc* discs;
    // Whether the map holds a body: false before one, once it is gone, and
    // without a light.
    bool filled;
    // The cell's edge, 2^(sizeStep / 4), kept from step to step so that it
    // changes seldom.
    int32_t sizeStep;
    // The frame: the map's two edges' directions and the one away from the
    // light, unit vectors; its corner in cells along both edges from the
    // world's origin; the distance along the third of the body's nearest
    // particle, and the farthest's from it.
    double axes[3][3];
    double corner[2];
    double nearest;
    double length;
    // The mean diameter of the body's discs, each by the units it adds at
    // its middle.
    double width;
} mvfxCoverState;

// Whether a cover def is valid in an effect of so many parameters.
mvfxResult mvfxCheckCoverDef(const mvfxFieldPath* at, const mvfxCoverDef* def,
                             int32_t parameterCount);

// Where a cover's buffers lie in its instance's block.
typedef struct mvfxCoverAt
{
    size_t map;
    size_t discs;
} mvfxCoverAt;

// Places a cover's buffers for so many particles; a planned instance has
// none.
void mvfxAddCoverLayout(mvfxLayout* layout, const mvfxCoverDef* def, int64_t particles,
                        bool planned, mvfxCoverAt* at);

// Points a cover at its buffers.
void mvfxStartCover(mvfxCoverState* state, unsigned char* block, bool planned,
                    const mvfxCoverAt* at);

// Empties a cover: no body, no size held.
void mvfxResetCover(mvfxCoverState* state);

#endif
