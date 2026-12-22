// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the host gives an instance between steps: particles to spawn,
// frames to attach units to, a depth image, bodies woken and an
// emitter's mesh.

#include "context.h"
#include "fpenv.h"
#include "instance.h"
#include "instance_api.h"
#include "mesh_api.h"
#include "refusal.h"
#include "rigid_wake.h"
#include "spawn.h"

#include <math.h>

// Whether count values of components each are finite (else
// mvfx_errorInvalid) and each component at most its bound in size (else
// mvfx_errorLimit); mvfx_success for NULL.
static mvfxResult CheckValues(const float* values, int64_t count, int32_t components,
                              const float* bounds)
{
    mvfxResult result = mvfx_success;
    for (int64_t i = 0; values != nullptr && i < count * components; ++i)
    {
        if (!isfinite(values[i]))
        {
            return mvfx_errorInvalid;
        }
        result = fabsf(values[i]) <= bounds[i % components] ? result : mvfx_errorLimit;
    }
    return result;
}

// Whether a spawn request is valid for an emitter with room in its queue:
// mvfx_errorLimit for a value past what the emitter's particles store.
static mvfxResult CheckSpawn(const mvfxCompiledEmitter* emitter, const mvfxSpawnRequest* request)
{
    bool placed = request->positions != nullptr;
    bool gives = request->velocities != nullptr || request->colors != nullptr ||
                 request->sizes != nullptr || request->attachFrames != nullptr;
    if (request->count < 1 || (!placed && gives) ||
        (request->colors != nullptr && !mvfxHasAttribute(&emitter->plan, mvfx_attributeColorR)) ||
        (request->sizes != nullptr && !mvfxHasAttribute(&emitter->plan, mvfx_attributeSizeX)))
    {
        return mvfx_errorInvalid;
    }
    int64_t count = request->count;
    for (int64_t i = 0; placed && i < 3 * count; ++i)
    {
        if (!(fabs(request->positions[i]) <= 0x1p52))
        {
            return mvfx_errorInvalid;
        }
    }
    bool hosted = emitter->unitPoints > 1 && emitter->unit.attach == mvfx_attachHost;
    for (int64_t i = 0; request->attachFrames != nullptr && i < count; ++i)
    {
        int32_t frame = request->attachFrames[i];
        if (!hosted || frame < 0 || frame >= emitter->unit.attachFrameCapacity)
        {
            return mvfx_errorInvalid;
        }
    }
    // Sizes tied to a rigid shape's axes (mvfxRigidShape).
    for (int64_t i = 0; request->sizes != nullptr && i < count; ++i)
    {
        if (!mvfxIsSizeTied(&emitter->rigid, &request->sizes[3 * i]))
        {
            return mvfx_errorInvalid;
        }
    }
    // Colours and sizes within what the emitter's particles may store.
    static const float speeds[3] = {MVFX_MAX_EXTENT, MVFX_MAX_EXTENT, MVFX_MAX_EXTENT};
    const mvfxStoredCaps* caps = &emitter->overLife.caps;
    mvfxResult velocities = CheckValues(request->velocities, count, 3, speeds);
    mvfxResult colors = CheckValues(request->colors, count, 4, caps->color);
    mvfxResult sizes = CheckValues(request->sizes, count, 3, caps->size);
    // An invalid value anywhere before one past a bound.
    if (velocities == mvfx_errorInvalid || colors == mvfx_errorInvalid ||
        sizes == mvfx_errorInvalid)
    {
        return mvfx_errorInvalid;
    }
    return mvfxFirst(velocities, mvfxFirst(colors, sizes));
}

// Copies a request's i-th particle, flagging the values it gives.
static mvfxHostBirth HostBirthOf(const mvfxSpawnRequest* request, int32_t i)
{
    if (request->positions == nullptr)
    {
        return (mvfxHostBirth){.batchIndex = i, .batchCount = request->count};
    }
    mvfxHostBirth host = {.frame = request->attachFrames != nullptr ? request->attachFrames[i] : 0};
    for (int32_t k = 0; k < 3; ++k)
    {
        host.position[k] = request->positions[3 * i + k];
    }
    if (request->velocities != nullptr)
    {
        host.given |= mvfx_givenVelocity;
        for (int32_t k = 0; k < 3; ++k)
        {
            host.velocity[k] = request->velocities[3 * i + k];
        }
    }
    if (request->colors != nullptr)
    {
        host.given |= mvfx_givenColor;
        for (int32_t k = 0; k < 4; ++k)
        {
            host.color[k] = request->colors[4 * i + k];
        }
    }
    if (request->sizes != nullptr)
    {
        host.given |= mvfx_givenSize;
        for (int32_t k = 0; k < 3; ++k)
        {
            host.size[k] = request->sizes[3 * i + k];
        }
    }
    return host;
}

mvfxResult mvfxInstance_Spawn(mvfxContext* context, mvfxInstanceId instance, int32_t emitter,
                              const mvfxSpawnRequest* request)
{
    if (context == nullptr || request == nullptr)
    {
        if (context != nullptr)
        {
            mvfxCountMisuse(context);
        }
        return mvfx_errorInvalid;
    }
    if (mvfxRefusesHostCall(context))
    {
        return mvfx_errorBusy;
    }
    mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        return mvfx_errorStale;
    }
    mvfxResult valid = emitter < 0 || emitter >= live->effect->emitterCount
                           ? mvfx_errorInvalid
                           : CheckSpawn(&live->effect->emitters[emitter], request);
    if (valid != mvfx_success)
    {
        mvfxCountMisuse(context);
        return valid;
    }
    mvfxEmitterState* state = &live->emitters[emitter];
    if (request->count > live->effect->emitters[emitter].hostSpawnCapacity - state->hostCount)
    {
        return mvfx_errorCapacity;
    }
    for (int32_t i = 0; i < request->count; ++i)
    {
        state->hostQueue[state->hostCount++] = HostBirthOf(request, i);
    }
    return mvfx_success;
}

// Whether a host's frame is valid: its place finite and at most 2^52 in
// size, its orientation of length 1 within 1e-3.
MVFX_NODISCARD static bool IsAttachFrameValid(const mvfxAttachFrame* frame)
{
    double square = 0.0;
    for (int32_t k = 0; k < 4; ++k)
    {
        square += (double)frame->rotation[k] * (double)frame->rotation[k];
    }
    bool placed = true;
    for (int32_t k = 0; k < 3; ++k)
    {
        placed = placed && fabs(frame->position[k]) <= 0x1p52;
    }
    return placed && fabs(sqrt(square) - 1.0) <= 1e-3;
}

static MVFX_NOINLINE mvfxResult mvfxInstance_SetAttachFramesWork(mvfxContext* context,
                                                                 mvfxInstanceId instance,
                                                                 int32_t emitter,
                                                                 const mvfxAttachFrame* frames,
                                                                 int32_t count)
{
    if (context == nullptr)
    {
        return mvfx_errorInvalid;
    }
    if (mvfxRefusesHostCall(context))
    {
        return mvfx_errorBusy;
    }
    mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        return mvfx_errorStale;
    }
    const mvfxCompiledEmitter* compiled = emitter >= 0 && emitter < live->effect->emitterCount
                                              ? &live->effect->emitters[emitter]
                                              : nullptr;
    bool valid = compiled != nullptr && compiled->unitPoints > 1 &&
                 compiled->unit.attach == mvfx_attachHost && count >= 0 &&
                 count <= compiled->unit.attachFrameCapacity && (count == 0 || frames != nullptr);
    for (int32_t f = 0; valid && f < count; ++f)
    {
        valid = IsAttachFrameValid(&frames[f]);
    }
    if (!valid)
    {
        mvfxCountMisuse(context);
        return mvfx_errorInvalid;
    }
    mvfxEmitterState* state = &live->emitters[emitter];
    for (int32_t f = 0; f < count; ++f)
    {
        state->attachFrames[f] = frames[f];
    }
    state->attachFrameCount = count;
    return mvfx_success;
}

mvfxResult mvfxInstance_SetAttachFrames(mvfxContext* context, mvfxInstanceId instance,
                                        int32_t emitter, const mvfxAttachFrame* frames,
                                        int32_t count)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_SetAttachFramesWork(context, instance, emitter, frames, count);
    mvfxFloatEnvLeave(env);
    return result;
}

static MVFX_NOINLINE mvfxResult mvfxInstance_SetDepthImageWork(mvfxContext* context,
                                                               mvfxInstanceId instance,
                                                               const mvfxDepthImage* image)
{
    if (context == nullptr)
    {
        return mvfx_errorInvalid;
    }
    if (mvfxRefusesHostCall(context))
    {
        return mvfx_errorBusy;
    }
    mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        return mvfx_errorStale;
    }
    if (image == nullptr)
    {
        live->depthSerial += 1u;
        live->hasDepthView = false;
        return mvfx_success;
    }
    mvfxDepthView view;
    mvfxResult prepared = mvfxPrepareDepthView(image, live->planned, &view);
    if (prepared != mvfx_success)
    {
        mvfxCountMisuse(context);
        return prepared;
    }
    live->depthSerial += 1u;
    live->depthView = view;
    live->hasDepthView = true;
    return mvfx_success;
}

mvfxResult mvfxInstance_SetDepthImage(mvfxContext* context, mvfxInstanceId instance,
                                      const mvfxDepthImage* image)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_SetDepthImageWork(context, instance, image);
    mvfxFloatEnvLeave(env);
    return result;
}

static MVFX_NOINLINE mvfxResult mvfxInstance_WakeBodiesWork(mvfxContext* context,
                                                            mvfxInstanceId instance,
                                                            int32_t emitter, const float center[3],
                                                            float radius)
{
    if (mvfxRefusesHostCall(context))
    {
        return mvfx_errorBusy;
    }
    bool valid = context != nullptr && center != nullptr && isfinite(center[0]) &&
                 isfinite(center[1]) && isfinite(center[2]) && radius >= 0.0f;
    if (!valid)
    {
        if (context != nullptr)
        {
            mvfxCountMisuse(context);
        }
        return mvfx_errorInvalid;
    }
    mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        return mvfx_errorStale;
    }
    if (emitter < 0 || emitter >= live->effect->emitterCount)
    {
        mvfxCountMisuse(context);
        return mvfx_errorInvalid;
    }
    mvfxWakeWithin(live, emitter, center, radius);
    return mvfx_success;
}

mvfxResult mvfxInstance_WakeBodies(mvfxContext* context, mvfxInstanceId instance, int32_t emitter,
                                   const float center[3], float radius)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_WakeBodiesWork(context, instance, emitter, center, radius);
    mvfxFloatEnvLeave(env);
    return result;
}

mvfxResult mvfxInstance_SetEmitterMesh(mvfxContext* context, mvfxInstanceId instance,
                                       int32_t emitter, mvfxMeshId mesh)
{
    if (context == nullptr)
    {
        return mvfx_errorInvalid;
    }
    if (mvfxRefusesHostCall(context))
    {
        return mvfx_errorBusy;
    }
    mvfxInstance* live = mvfxContextInstance(context, instance);
    mvfxMesh* bound = mvfxContextMesh(context, mesh);
    if (live == nullptr || bound == nullptr)
    {
        return mvfx_errorStale;
    }
    if (emitter < 0 || emitter >= live->effect->emitterCount ||
        live->effect->emitters[emitter].shape.kind != mvfx_shapeMesh ||
        !mvfxMeshHasMode(bound, live->effect->emitters[emitter].shape.meshMode))
    {
        mvfxCountMisuse(context);
        return mvfx_errorInvalid;
    }
    mvfxEmitterState* state = &live->emitters[emitter];
    state->mesh->users -= 1;
    bound->users += 1;
    state->mesh = bound;
    return mvfx_success;
}
