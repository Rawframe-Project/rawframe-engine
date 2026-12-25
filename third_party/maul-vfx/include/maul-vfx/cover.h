// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Covers: how much of a light a body of particles keeps from itself and
// from the ground. A cover is a map facing the light, a stack of slices
// along it. At the end of each step every particle of the emitters that
// are in it (mvfxCoverCoupling) adds the disc it hides, then reads the
// optical depth between it and the light: mvfx_recordCover, by which the
// renderer lights it with exp(-cover). The map's whole depth is what the
// body leaves the ground behind it (output.h, mvfxInstance_ReadCover).
//
// The body is the particles of the emitters that hide something. Those of
// an emitter with an opacity of 0 only read: within the map what is between
// them and the light, beside it 0; nearer the light than the body 0 and
// behind it the whole of it. What a slice hides comes in over the way of two
// slices, or of the body's particles' mean width where that is more, each
// counted by what it hides.

#ifndef MAUL_VFX_COVER_H
#define MAUL_VFX_COVER_H

#include "maul-vfx/base.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The most covers an effect has, one for each component of
// mvfx_recordCover.
#define MVFX_MAX_COVERS 4

// The least and the most cells a cover has a side, and slices.
#define MVFX_MIN_COVER_SIZE   16
#define MVFX_MAX_COVER_SIZE   128
#define MVFX_MIN_COVER_SLICES 4
#define MVFX_MAX_COVER_SLICES 64

    // A cover. Build it with mvfxDefaultCoverDef. An instance holds size x
    // size x slices words for it, and 36 bytes for each particle of the
    // emitters in it.
    typedef struct mvfxCoverDef
    {
        uint32_t cookie;
        // Toward the light, in the world, of any length but 0 (each value
        // finite); or, when directionParameter is not -1, the first three
        // values of that parameter of the instance, for a light that turns
        // (a length of 0 there is no light: every cover is 0). The light
        // is as far as the sun: its rays run side by side.
        float direction[3];
        int32_t directionParameter;
        // Its cells a side, a power of two from MVFX_MIN_COVER_SIZE to
        // MVFX_MAX_COVER_SIZE, and its slices along the light, from
        // MVFX_MIN_COVER_SLICES to MVFX_MAX_COVER_SLICES. The map covers the
        // body whatever its size, so more cells and slices tell finer parts
        // of it apart. The slices matter more for a dense body; a step's
        // cost grows with both.
        int32_t size;
        int32_t slices;
    } mvfxCoverDef;

// The cookie of a cover def, which its default sets and mvfxCreateEffect
// checks.
#define MVFX_COVER_DEF_COOKIE 0x6D766376u

    /// Returns the default cover def: a light straight above, 64 by 64
    /// cells in 32 slices.
    ///
    /// @return The def, with a valid cookie.
    /// @par Thread safety
    /// Safe from any thread.
    MVFX_API mvfxCoverDef mvfxDefaultCoverDef(void);

#ifdef __cplusplus
}
#endif

#endif
