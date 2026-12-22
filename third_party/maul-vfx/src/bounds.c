// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "bounds.h"

#include "appearance.h"
#include "direction.h"
#include "space.h"
#include "spawn.h"

#include <math.h>

enum
{
    // The lanes LeastMost keeps apart.
    BOUNDS_LANES = 8
};

// Runs each lane's least and most over the whole blocks of n values,
// lane j taking every value j past a block's start, and gives the index
// after the last whole block.
static int32_t InLanes(const float* x, int32_t n, float low[BOUNDS_LANES], float high[BOUNDS_LANES])
{
    int32_t i = 0;
    for (; i + BOUNDS_LANES <= n; i += BOUNDS_LANES)
    {
        for (int32_t j = 0; j < BOUNDS_LANES; ++j)
        {
            float v = x[i + j];
            low[j] = v < low[j] ? v : low[j];
            high[j] = v > high[j] ? v : high[j];
        }
    }
    return i;
}

// The first zero of values that hold one, of either sign.
static float FirstZero(const float* x)
{
    int32_t first = 0;
    while (x[first] != 0.0f)
    {
        ++first;
    }
    return x[first];
}

// The least and the most of n values, each as the loop in order
// low = x < low ? x : low (and its mirror) finds them: a NaN passed over,
// the first seen of equal values kept. Eight lanes at a time, which the
// compiler can vectorize, as the loop's order it cannot change. Equal
// values have equal bits but for a zero's sign, so only a zero result can
// differ from the loop's: the loop keeps the first zero it meets, whose
// sign is then taken.
static void LeastMost(const float* x, int32_t n, float* lowOut, float* highOut)
{
    float low[BOUNDS_LANES];
    float high[BOUNDS_LANES];
    for (int32_t j = 0; j < BOUNDS_LANES; ++j)
    {
        low[j] = *lowOut;
        high[j] = *highOut;
    }
    int32_t i = InLanes(x, n, low, high);
    float least = low[0];
    float most = high[0];
    for (int32_t j = 1; j < BOUNDS_LANES; ++j)
    {
        least = low[j] < least ? low[j] : least;
        most = high[j] > most ? high[j] : most;
    }
    for (; i < n; ++i)
    {
        least = x[i] < least ? x[i] : least;
        most = x[i] > most ? x[i] : most;
    }
    *lowOut = least == 0.0f ? FirstZero(x) : least;
    *highOut = most == 0.0f ? FirstZero(x) : most;
}

void mvfxMeasureBounds(mvfxInstance* instance, int32_t emitter)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    mvfxEmitterState* state = &instance->emitters[emitter];
    state->hasBounds = !compiled->fixedBounds && state->count > 0;
    if (!state->hasBounds)
    {
        return;
    }
    const float* p[3];
    for (int32_t k = 0; k < 3; ++k)
    {
        p[k] = mvfxAttributeArray(instance, emitter, (mvfxAttribute)(mvfx_attributePositionX + k));
        state->boundsMin[k] = INFINITY;
        state->boundsMax[k] = -INFINITY;
    }
    // An axis at a time (a NaN place is passed over, as fminf would).
    for (int32_t k = 0; k < 3; ++k)
    {
        LeastMost(p[k], state->count, &state->boundsMin[k], &state->boundsMax[k]);
    }
    // Grown by the largest size any particle can have: its largest stored
    // size component times the most its size over life scales that axis,
    // and its margin.
    const mvfxCompiledOverLife* over = &compiled->overLife;
    float largest = 0.0f;
    for (int32_t k = 0; k < 3; ++k)
    {
        float stored =
            mvfxLargestStored(instance, emitter, (mvfxAttribute)(mvfx_attributeSizeX + k));
        largest = fmaxf(largest, stored * over->sizeBounds[k]);
    }
    largest *= over->sizeMargin;
    for (int32_t k = 0; k < 3; ++k)
    {
        state->boundsMin[k] -= largest;
        state->boundsMax[k] += largest;
    }
}

// The world's box around a box's eight corners, each mapped by a point
// map into the world.
typedef void CornerMap(const void* how, const float corner[3], double out[3]);

static mvfxBounds AroundCorners(const float low[3], const float high[3], CornerMap* map,
                                const void* how)
{
    const double far = (double)INFINITY;
    mvfxBounds out = {.min = {far, far, far}, .max = {-far, -far, -far}};
    for (int32_t c = 0; c < 8; ++c)
    {
        const float corner[3] = {(c & 1) != 0 ? high[0] : low[0], (c & 2) != 0 ? high[1] : low[1],
                                 (c & 4) != 0 ? high[2] : low[2]};
        double world[3];
        map(how, corner, world);
        for (int32_t k = 0; k < 3; ++k)
        {
            out.min[k] = fmin(out.min[k], world[k]);
            out.max[k] = fmax(out.max[k], world[k]);
        }
    }
    return out;
}

static void ThroughMap(const void* how, const float corner[3], double out[3])
{
    mvfxUnmapPoint(how, corner, out);
}

// A corner in the instance's space into the world: scaled, turned, moved.
static void ThroughTransform(const void* how, const float corner[3], double out[3])
{
    const mvfxTransform* t = how;
    const double scaled[3] = {(double)corner[0] * (double)t->scale,
                              (double)corner[1] * (double)t->scale,
                              (double)corner[2] * (double)t->scale};
    double turned[3];
    mvfxRotateDouble(t->rotation, scaled, turned);
    for (int32_t k = 0; k < 3; ++k)
    {
        out[k] = t->origin[k] + turned[k];
    }
}

mvfxBounds mvfxBoundsOf(const mvfxInstance* instance, int32_t emitter)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    const mvfxEmitterState* state = &instance->emitters[emitter];
    if (compiled->fixedBounds)
    {
        return AroundCorners(compiled->boundsMin, compiled->boundsMax, ThroughTransform,
                             &instance->to);
    }
    mvfxBounds box = {.empty = true};
    if (state->hasBounds)
    {
        mvfxSpaceMap map = mvfxSpaceMapAt(instance, emitter, mvfx_spaceWorld, &instance->to);
        box = AroundCorners(state->boundsMin, state->boundsMax, ThroughMap, &map);
    }
    // A ribbon's pinned head joins its particles' box.
    double head[3];
    if (box.empty || !mvfxRibbonHeadPlace(instance, emitter, head))
    {
        return box;
    }
    for (int32_t k = 0; k < 3; ++k)
    {
        box.min[k] = fmin(box.min[k], head[k]);
        box.max[k] = fmax(box.max[k], head[k]);
    }
    return box;
}
