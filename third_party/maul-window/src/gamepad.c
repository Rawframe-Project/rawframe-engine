// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The gamepad component's functions: listing, facts, state, rumble and
// motion.

#include "maul-window/gamepad.h"

#include "core.h"

#include <math.h>
#include <string.h>

mwinResult mwinContext_GetGamepads(const mwinContext* context, mwinGamepadId* gamepadsOut,
                                   size_t capacity, size_t* countOut)
{
    mwinClearOut(countOut, sizeof *countOut);
    if (context == nullptr || countOut == nullptr || (gamepadsOut == nullptr && capacity != 0))
    {
        return mwinClearItemsOnFailure(mwinMisuse(context), gamepadsOut, capacity,
                                       sizeof *gamepadsOut);
    }
    // In the order they came: each round takes the earliest after the last.
    size_t count = 0;
    uint64_t after = 0;
    bool first = true;
    for (;;)
    {
        int32_t next = -1;
        for (uint32_t i = 0; i < context->limits.gamepads; i++)
        {
            const mwinGamepad* gamepad = &context->gamepads[i];
            bool later = first || gamepad->arrival > after;
            if (gamepad->status == mwin_slotLive && later &&
                (next < 0 || gamepad->arrival < context->gamepads[next].arrival))
            {
                next = (int32_t)i;
            }
        }
        if (next < 0)
        {
            break;
        }
        if (count < capacity)
        {
            gamepadsOut[count] = mwinGamepadIdOf(context, (uint32_t)next);
        }
        count += 1;
        after = context->gamepads[next].arrival;
        first = false;
    }
    *countOut = count;
    return mwin_success;
}

mwinResult mwinGamepad_GetInfo(const mwinContext* context, mwinGamepadId gamepad,
                               mwinGamepadInfo* infoOut)
{
    mwinClearOut(infoOut, sizeof *infoOut);
    if (context == nullptr || infoOut == nullptr)
    {
        return mwinMisuse(context);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwin_errorStale;
    }
    *infoOut = context->gamepads[slot].info;
    return mwin_success;
}

mwinResult mwinGamepad_GetState(const mwinContext* context, mwinGamepadId gamepad,
                                mwinGamepadState* stateOut)
{
    mwinClearOut(stateOut, sizeof *stateOut);
    if (context == nullptr || stateOut == nullptr)
    {
        return mwinMisuse(context);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwin_errorStale;
    }
    *stateOut = context->gamepads[slot].state;
    return mwin_success;
}

// Copies a raw gamepad's controls by number, as mwinGamepad_GetRawButtons
// says.
static mwinResult GetRaw(const mwinContext* context, mwinGamepadId gamepad, void* out,
                         size_t capacity, size_t size, size_t* countOut, bool axes)
{
    mwinClearOut(countOut, sizeof *countOut);
    if (context == nullptr || countOut == nullptr || (out == nullptr && capacity != 0))
    {
        return mwinClearItemsOnFailure(mwinMisuse(context), out, capacity, size);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwinClearItemsOnFailure(mwin_errorStale, out, capacity, size);
    }
    const mwinGamepad* found = &context->gamepads[slot];
    size_t count = axes ? found->info.rawAxisCount : found->info.rawButtonCount;
    size_t copied = count < capacity ? count : capacity;
    if (copied > 0)
    {
        memcpy(out, axes ? (const void*)found->rawAxes : (const void*)found->rawButtons,
               copied * size);
    }
    *countOut = count;
    return mwin_success;
}

mwinResult mwinGamepad_GetRawButtons(const mwinContext* context, mwinGamepadId gamepad,
                                     bool* buttonsOut, size_t capacity, size_t* countOut)
{
    return GetRaw(context, gamepad, buttonsOut, capacity, sizeof(bool), countOut, false);
}

mwinResult mwinGamepad_GetRawAxes(const mwinContext* context, mwinGamepadId gamepad, float* axesOut,
                                  size_t capacity, size_t* countOut)
{
    return GetRaw(context, gamepad, axesOut, capacity, sizeof(float), countOut, true);
}

MWIN_NODISCARD static bool IsStrength(float value)
{
    return isfinite(value) && value >= 0.0f && value <= 1.0f;
}

mwinResult mwinGamepad_SetRumble(mwinContext* context, mwinGamepadId gamepad, float low, float high,
                                 uint32_t durationMs)
{
    if (mwinIsBusy(context))
    {
        return mwinBusy(context);
    }
    if (context == nullptr || !IsStrength(low) || !IsStrength(high))
    {
        return mwinMisuse(context);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwin_errorStale;
    }
    if ((context->gamepads[slot].info.capabilities & mwin_padRumble) == 0)
    {
        return mwin_errorUnsupported;
    }
    return context->backend->rumble(context, (uint32_t)slot, low, high, durationMs);
}

mwinResult mwinGamepad_SetTriggerRumble(mwinContext* context, mwinGamepadId gamepad, float left,
                                        float right, uint32_t durationMs)
{
    if (mwinIsBusy(context))
    {
        return mwinBusy(context);
    }
    if (context == nullptr || !IsStrength(left) || !IsStrength(right))
    {
        return mwinMisuse(context);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwin_errorStale;
    }
    if ((context->gamepads[slot].info.capabilities & mwin_padTriggerRumble) == 0 ||
        context->backend->triggerRumble == nullptr)
    {
        return mwin_errorUnsupported;
    }
    return context->backend->triggerRumble(context, (uint32_t)slot, left, right, durationMs);
}

mwinResult mwinGamepad_EnableMotion(mwinContext* context, mwinGamepadId gamepad, bool enabled)
{
    if (mwinIsBusy(context))
    {
        return mwinBusy(context);
    }
    if (context == nullptr)
    {
        return mwinMisuse(context);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwin_errorStale;
    }
    mwinGamepad* pad = &context->gamepads[slot];
    if ((pad->info.capabilities & mwin_padMotion) == 0 || context->backend->setMotion == nullptr)
    {
        return mwin_errorUnsupported;
    }
    mwinResult status = context->backend->setMotion(context, (uint32_t)slot, enabled);
    if (status == mwin_success)
    {
        pad->motionOn = enabled;
        pad->motion = (mwinGamepadMotion){0};
    }
    return status;
}

mwinResult mwinGamepad_IsMotionEnabled(const mwinContext* context, mwinGamepadId gamepad,
                                       bool* enabledOut)
{
    mwinClearOut(enabledOut, sizeof *enabledOut);
    if (context == nullptr || enabledOut == nullptr)
    {
        return mwinMisuse(context);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwin_errorStale;
    }
    *enabledOut = context->gamepads[slot].motionOn;
    return mwin_success;
}

mwinResult mwinGamepad_TakeMotion(mwinContext* context, mwinGamepadId gamepad,
                                  mwinGamepadMotion* motionOut)
{
    if (mwinIsBusy(context))
    {
        return mwinBusy(context);
    }
    mwinClearOut(motionOut, sizeof *motionOut);
    if (context == nullptr || motionOut == nullptr)
    {
        return mwinMisuse(context);
    }
    int32_t slot = mwinFindGamepad(context, gamepad);
    if (slot < 0)
    {
        return mwin_errorStale;
    }
    mwinGamepad* pad = &context->gamepads[slot];
    if ((pad->info.capabilities & mwin_padMotion) == 0)
    {
        return mwin_errorUnsupported;
    }
    *motionOut = pad->motion;
    pad->motion.rotation[0] = 0.0f;
    pad->motion.rotation[1] = 0.0f;
    pad->motion.rotation[2] = 0.0f;
    return mwin_success;
}
