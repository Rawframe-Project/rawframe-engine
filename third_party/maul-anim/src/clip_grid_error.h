// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// How far a skeleton strays from its keys when they are played from
// samples on a grid, in the space it stands in: what a sample rate costs,
// known before a clip is built.

#ifndef MAUL_ANIM_SRC_CLIP_GRID_ERROR_H
#define MAUL_ANIM_SRC_CLIP_GRID_ERROR_H

#include "arena.h"
#include "clip_shell.h"

#include "maul-anim/base.h"
#include "maul-anim/build.h"

#include <stdbool.h>
#include <stdint.h>

// The farthest a bone strays, when, and which; zeroes where none does.
typedef struct maniGridError
{
    double error;
    double time;
    uint32_t bone;
} maniGridError;

// Where the skeleton stands: its space in the one errors are told in, whose
// unit is the metre. Where the root's track only holds samples of its true
// place, at gives that; NULL where the track has its own keys.
typedef struct maniGridPlace
{
    maniShellMatrix above;
    void (*at)(const void* context, double time, maniShellMatrix* out);
    const void* context;
} maniGridPlace;

// Measures a source's bone tracks played from samples samples at its rate,
// seven times between any two: a bone strays by the farthest of its points
// 3 cm along each axis (as its rest scales them), and of the farthest bone that hangs on it without
// keys. A step channel does not count: it keeps its value up to a sample.
// The source must have passed maniCheckClipSource, its sampleRate and
// duration given. Stops at the first error above enough. False when memory runs out.
MANI_NODISCARD bool maniMeasureGrid(maniArena* arena, const maniClipSource* source,
                                    uint32_t samples, const maniGridPlace* place, double enough,
                                    maniGridError* out);

#endif // MAUL_ANIM_SRC_CLIP_GRID_ERROR_H
