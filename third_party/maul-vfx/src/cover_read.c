// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A cover read out: where its map lies in the world, and what the whole
// body leaves behind it; and its plan for a planned instance.

#include "context.h"
#include "cover.h"
#include "cover_step.h"
#include "effect_api.h"
#include "fpenv.h"
#include "instance.h"
#include "instance_api.h"
#include "layout.h"
#include "read_format.h"
#include "refusal.h"

#include "maul-vfx/output.h"
#include "maul-vfx/plan.h"

#include <math.h>

// Cover c of a live instance on the CPU path; NULL, and why.
static const mvfxInstance* FindCover(const mvfxContext* context, mvfxInstanceId instance,
                                     int32_t cover, mvfxResult* result)
{
    *result = mvfx_errorInvalid;
    if (context == nullptr)
    {
        return nullptr;
    }
    const mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        *result = mvfx_errorStale;
        return nullptr;
    }
    if (cover < 0 || cover >= live->effect->coverCount)
    {
        mvfxCountMisuse((mvfxContext*)context);
        return nullptr;
    }
    *result = live->planned ? mvfx_errorUnsupported : mvfx_success;
    return live->planned ? nullptr : live;
}

static MVFX_NOINLINE mvfxResult mvfxInstance_GetCoverInfoWork(const mvfxContext* context,
                                                              mvfxInstanceId instance,
                                                              int32_t cover, mvfxCoverInfo* infoOut)
{
    if (infoOut == nullptr)
    {
        if (context != nullptr)
        {
            mvfxCountMisuse((mvfxContext*)context);
        }
        return mvfx_errorInvalid;
    }
    *infoOut = (mvfxCoverInfo){0};
    mvfxResult result = mvfx_success;
    const mvfxInstance* live = FindCover(context, instance, cover, &result);
    if (live == nullptr)
    {
        return result;
    }
    const mvfxCoverState* state = &live->covers[cover];
    infoOut->size = live->effect->covers[cover].size;
    infoOut->filled = state->filled;
    if (!state->filled)
    {
        return mvfx_success;
    }
    double cell = mvfxCoverCell(state);
    double side = cell * (double)infoOut->size;
    for (int32_t k = 0; k < 3; ++k)
    {
        infoOut->corner[k] = state->axes[0][k] * (state->corner[0] * cell) +
                             state->axes[1][k] * (state->corner[1] * cell) +
                             state->axes[2][k] * state->nearest;
        infoOut->edgeX[k] = (float)(state->axes[0][k] * side);
        infoOut->edgeY[k] = (float)(state->axes[1][k] * side);
        infoOut->away[k] = (float)(state->axes[2][k] * state->length);
    }
    return mvfx_success;
}

mvfxResult mvfxInstance_GetCoverInfo(const mvfxContext* context, mvfxInstanceId instance,
                                     int32_t cover, mvfxCoverInfo* infoOut)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_GetCoverInfoWork(context, instance, cover, infoOut);
    mvfxFloatEnvLeave(env);
    return result;
}

// What a column of cells holds: the body's depth in it, held to what a
// half float takes, and that depth times its mean distance from the
// nearest particle as a share of the farthest's. The mean is one less the
// slices' running sums over all of the last: at each slice, the share of
// the depth at or before it.
static void ColumnOf(const uint32_t* map, const mvfxCoverDef* def, int64_t column, float out[2])
{
    int64_t slice = (int64_t)def->size * def->size;
    uint32_t whole = map[slice * (def->slices - 1) + column];
    out[0] = 0.0f;
    out[1] = 0.0f;
    if (whole == 0)
    {
        return;
    }
    int64_t sums = 0;
    for (int32_t s = 0; s < def->slices - 1; ++s)
    {
        sums += (int64_t)map[slice * s + column];
    }
    float mean = 1.0f - (float)((double)sums / ((double)whole * (double)(def->slices - 1)));
    out[0] = fminf((float)whole / MVFX_COVER_UNITS, MVFX_MAX_COVER_DEPTH);
    out[1] = out[0] * mean;
}

static mvfxResult TryReadCover(const mvfxContext* context, mvfxInstanceId instance, int32_t cover,
                               const mvfxCoverRead* read, void* out, int64_t bytes)
{
    mvfxResult result = mvfx_success;
    const mvfxInstance* live = FindCover(context, instance, cover, &result);
    if (live == nullptr)
    {
        return result;
    }
    const mvfxCoverDef* def = &live->effect->covers[cover];
    bool valid = read != nullptr && out != nullptr &&
                 (read->format == mvfx_formatFloat16 || read->format == mvfx_formatFloat32);
    int64_t cell = valid ? 2 * (int64_t)mvfxReadFormatBytes(read->format) : 0;
    int64_t row = cell * def->size;
    int64_t pitch = valid && read->rowBytes != 0 ? (int64_t)read->rowBytes : row;
    if (!valid || pitch < row || bytes < pitch * (def->size - 1) + row)
    {
        mvfxCountMisuse((mvfxContext*)context);
        return mvfx_errorInvalid;
    }
    const mvfxCoverState* state = &live->covers[cover];
    const mvfxLayoutField field = {.format = read->format, .components = 2};
    static const uint32_t words[4] = {0, 0, 0, 0};
    for (int32_t y = 0; y < def->size; ++y)
    {
        for (int32_t x = 0; x < def->size; ++x)
        {
            float values[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            if (state->filled)
            {
                ColumnOf(state->map, def, (int64_t)y * def->size + x, values);
            }
            mvfxWriteField(&field, values, words, (unsigned char*)out + pitch * y + cell * x);
        }
    }
    return mvfx_success;
}

static MVFX_NOINLINE mvfxResult mvfxInstance_ReadCoverWork(const mvfxContext* context,
                                                           mvfxInstanceId instance, int32_t cover,
                                                           const mvfxCoverRead* read, void* out,
                                                           int64_t bytes)
{
    mvfxResult result = TryReadCover(context, instance, cover, read, out, bytes);
    if (result != mvfx_success)
    {
        mvfxClearSpan(out, bytes, 1, 1);
    }
    return result;
}

mvfxResult mvfxInstance_ReadCover(const mvfxContext* context, mvfxInstanceId instance,
                                  int32_t cover, const mvfxCoverRead* read, void* valuesOut,
                                  int64_t bytes)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result =
        mvfxInstance_ReadCoverWork(context, instance, cover, read, valuesOut, bytes);
    mvfxFloatEnvLeave(env);
    return result;
}

int32_t mvfxEffect_GetCoverCount(const mvfxContext* context, mvfxEffectId effect)
{
    const mvfxEffect* live = context != nullptr ? mvfxContextEffect(context, effect) : nullptr;
    return live != nullptr ? live->coverCount : 0;
}

static MVFX_NOINLINE mvfxResult mvfxInstance_GetCoverPlanWork(const mvfxContext* context,
                                                              mvfxInstanceId instance,
                                                              int32_t cover, mvfxCoverPlan* planOut)
{
    if (planOut != nullptr)
    {
        *planOut = (mvfxCoverPlan){0};
    }
    if (context == nullptr || planOut == nullptr)
    {
        return mvfx_errorInvalid;
    }
    const mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        return mvfx_errorStale;
    }
    if (cover < 0 || cover >= live->effect->coverCount)
    {
        return mvfx_errorInvalid;
    }
    if (!live->planned)
    {
        return mvfx_errorUnsupported;
    }
    const mvfxCoverDef* def = &live->effect->covers[cover];
    planOut->size = def->size;
    planOut->slices = def->slices;
    planOut->lit = mvfxCoverAxes(live, def, planOut->axes);
    for (int32_t k = 0; k < 3; ++k)
    {
        planOut->origin[k] = live->to.origin[k];
    }
    return mvfx_success;
}

mvfxResult mvfxInstance_GetCoverPlan(const mvfxContext* context, mvfxInstanceId instance,
                                     int32_t cover, mvfxCoverPlan* planOut)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_GetCoverPlanWork(context, instance, cover, planOut);
    mvfxFloatEnvLeave(env);
    return result;
}
