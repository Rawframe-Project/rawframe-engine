// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Stopping, clearing and restarting instances, and reading their clocks.

#include "context.h"
#include "cover.h"
#include "fpenv.h"
#include "gas.h"
#include "instance.h"
#include "instance_api.h"
#include "water.h"

void mvfxClearInstance(mvfxInstance* instance)
{
    for (int32_t e = 0; e < instance->effect->emitterCount; ++e)
    {
        instance->emitters[e].count = 0;
        instance->emitters[e].lastDeath = 0;
    }
    instance->clearPending = true;
    instance->clearTick = INT64_MAX;
    for (int32_t g = 0; g < instance->effect->gasCount; ++g)
    {
        mvfxClearGas(&instance->gases[g], &instance->effect->gases[g]);
    }
    for (int32_t w = 0; w < instance->effect->waterCount; ++w)
    {
        mvfxClearWater(&instance->waters[w], &instance->effect->waters[w]);
        // A planned surface's reports of the steps before count no more.
        instance->waters[w].countedTick = instance->clock;
    }
    for (int32_t c = 0; c < instance->effect->coverCount; ++c)
    {
        mvfxResetCover(&instance->covers[c]);
    }
}

static MVFX_NOINLINE mvfxResult mvfxInstance_StopWork(mvfxContext* context, mvfxInstanceId instance,
                                                      mvfxStopMode mode, const int64_t* tick)
{
    if (context == nullptr)
    {
        return mvfx_errorInvalid;
    }
    if (mvfxRefusesHostCall(context))
    {
        return mvfx_errorBusy;
    }
    if (mode != mvfx_stopEmitting && mode != mvfx_stopAndClear)
    {
        mvfxCountMisuse(context);
        return mvfx_errorInvalid;
    }
    mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        return mvfx_errorStale;
    }
    // A moment passed is now; a later stop lifts no earlier one.
    int64_t at = tick == nullptr || *tick < live->clock ? live->clock : *tick;
    live->stopTick = at < live->stopTick ? at : live->stopTick;
    if (mode == mvfx_stopAndClear && at == live->clock)
    {
        mvfxClearInstance(live);
    }
    else if (mode == mvfx_stopAndClear)
    {
        live->clearTick = at < live->clearTick ? at : live->clearTick;
    }
    return mvfx_success;
}

mvfxResult mvfxInstance_Stop(mvfxContext* context, mvfxInstanceId instance, mvfxStopMode mode)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_StopWork(context, instance, mode, nullptr);
    mvfxFloatEnvLeave(env);
    return result;
}

mvfxResult mvfxInstance_StopAt(mvfxContext* context, mvfxInstanceId instance, mvfxStopMode mode,
                               int64_t tick)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_StopWork(context, instance, mode, &tick);
    mvfxFloatEnvLeave(env);
    return result;
}

mvfxResult mvfxInstance_GetClock(const mvfxContext* context, mvfxInstanceId instance,
                                 int64_t* ticksOut)
{
    if (ticksOut != nullptr)
    {
        *ticksOut = 0;
    }
    if (context == nullptr || ticksOut == nullptr)
    {
        if (context != nullptr)
        {
            mvfxCountMisuse((mvfxContext*)context);
        }
        return mvfx_errorInvalid;
    }
    const mvfxInstance* live = mvfxContextInstance(context, instance);
    if (live == nullptr)
    {
        return mvfx_errorStale;
    }
    *ticksOut = live->clock + live->heldTicks;
    return mvfx_success;
}

static MVFX_NOINLINE mvfxResult mvfxInstance_RestartWork(mvfxContext* context,
                                                         mvfxInstanceId instance)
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
    mvfxResetInstance(live);
    return mvfx_success;
}

mvfxResult mvfxInstance_Restart(mvfxContext* context, mvfxInstanceId instance)
{
    uint64_t env = mvfxFloatEnvEnter();
    mvfxResult result = mvfxInstance_RestartWork(context, instance);
    mvfxFloatEnvLeave(env);
    return result;
}
