// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "cover.h"

#include "defaults.h"
#include "refusal.h"

#include <math.h>
#include <stdalign.h>

mvfxCoverDef mvfxDefaultCoverDef(void)
{
    return (mvfxCoverDef)MVFX_DEFAULT_COVER_DEF;
}

mvfxResult mvfxCheckCoverDef(const mvfxFieldPath* at, const mvfxCoverDef* def,
                             int32_t parameterCount)
{
    if (def->cookie != MVFX_COVER_DEF_COOKIE)
    {
        return mvfxRefuseHere(at, mvfx_errorInvalid);
    }
    const float* d = def->direction;
    bool finite = isfinite(d[0]) && isfinite(d[1]) && isfinite(d[2]);
    bool points = d[0] != 0.0f || d[1] != 0.0f || d[2] != 0.0f;
    if (!finite || (def->directionParameter == -1 && !points))
    {
        return mvfxRefuseField(at, MVFX_TAG_COVER_DEF_DIRECTION, mvfx_errorInvalid);
    }
    if (def->directionParameter < -1 || def->directionParameter >= parameterCount)
    {
        return mvfxRefuseField(at, MVFX_TAG_COVER_DEF_DIRECTION_PARAMETER, mvfx_errorInvalid);
    }
    mvfxResult size = mvfxCountUpTo(def->size, MVFX_MIN_COVER_SIZE, MVFX_MAX_COVER_SIZE);
    if (size == mvfx_success && (def->size & (def->size - 1)) != 0)
    {
        size = mvfx_errorInvalid;
    }
    return size != mvfx_success ? mvfxRefuseField(at, MVFX_TAG_COVER_DEF_SIZE, size)
                                : mvfxRefuseField(at, MVFX_TAG_COVER_DEF_SLICES,
                                                  mvfxCountUpTo(def->slices, MVFX_MIN_COVER_SLICES,
                                                                MVFX_MAX_COVER_SLICES));
}

void mvfxAddCoverLayout(mvfxLayout* layout, const mvfxCoverDef* def, int64_t particles,
                        bool planned, mvfxCoverAt* at)
{
    size_t cells = (size_t)def->size * (size_t)def->size * (size_t)def->slices;
    at->map = mvfxLayoutAdd(layout, planned ? 0 : cells, sizeof(uint32_t), alignof(uint32_t));
    at->discs = mvfxLayoutAdd(layout, planned ? 0 : (size_t)particles, sizeof(mvfxCoverDisc),
                              alignof(mvfxCoverDisc));
}

void mvfxStartCover(mvfxCoverState* state, unsigned char* block, bool planned,
                    const mvfxCoverAt* at)
{
    state->map = planned ? nullptr : (uint32_t*)(block + at->map);
    state->discs = planned ? nullptr : (mvfxCoverDisc*)(block + at->discs);
}

void mvfxResetCover(mvfxCoverState* state)
{
    state->filled = false;
    state->sizeStep = MVFX_COVER_NO_SIZE;
}
