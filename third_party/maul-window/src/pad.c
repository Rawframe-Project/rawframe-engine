// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Gamepads in the core: slots the backend fills as the platform reports
// hotplug, their state, and their records. A removed gamepad's slot waits
// until its record is drained, so its id cannot come back while the
// program may still hold it.

#include "core.h"

#include "maul-unicode/encoding.h"

mwinGamepadId mwinGamepadIdOf(const mwinContext* context, uint32_t slot)
{
    return (mwinGamepadId){slot + 1, context->gamepads[slot].generation};
}

int32_t mwinFindGamepad(const mwinContext* context, mwinGamepadId gamepad)
{
    if (gamepad.index1 == 0 || gamepad.index1 > context->limits.gamepads)
    {
        return -1;
    }
    const mwinGamepad* found = &context->gamepads[gamepad.index1 - 1];
    return found->status == mwin_slotLive && found->generation == gamepad.generation
               ? (int32_t)(gamepad.index1 - 1)
               : -1;
}

// Keeps a gamepad's facts: its name cut to its longest well-formed
// prefix (a device's bytes, which a backend may cut inside a character)
// and raw counts kept to what the state holds.
static void Store(mwinGamepad* gamepad, const mwinGamepadInfo* info)
{
    gamepad->info = *info;
    uint32_t length =
        info->nameLength < MWIN_GAMEPAD_NAME_BYTES ? info->nameLength : MWIN_GAMEPAD_NAME_BYTES;
    muniTextResult valid = muniValidateUtf8(info->name, length);
    gamepad->info.nameLength = valid.status == muni_success ? length : (uint32_t)valid.offset;
    gamepad->info.rawButtonCount = info->mapped ? 0 : info->rawButtonCount;
    gamepad->info.rawAxisCount = info->mapped ? 0 : info->rawAxisCount;
}

// Keeps a gamepad's facts, its raw counts held to what its storage holds.
static void StoreWithin(const mwinContext* context, mwinGamepad* gamepad,
                        const mwinGamepadInfo* info)
{
    Store(gamepad, info);
    uint32_t buttons = context->limits.rawButtonsPerGamepad;
    uint32_t axes = context->limits.rawAxesPerGamepad;
    gamepad->info.rawButtonCount =
        gamepad->info.rawButtonCount < buttons ? gamepad->info.rawButtonCount : buttons;
    gamepad->info.rawAxisCount =
        gamepad->info.rawAxisCount < axes ? gamepad->info.rawAxisCount : axes;
}

static void PostGlobal(mwinContext* context, uint32_t slot, mwinEventKind type, uint64_t timeNs)
{
    mwinEvent event = {.kind = type, .timeNs = timeNs};
    event.data.gamepad = mwinGamepadIdOf(context, slot);
    mwinPostGlobal(context, &event);
}

int32_t mwinAddGamepad(mwinContext* context, const mwinGamepadInfo* info, uint64_t timeNs)
{
    for (uint32_t i = 0; i < context->limits.gamepads; i++)
    {
        mwinGamepad* gamepad = &context->gamepads[i];
        if (gamepad->status == mwin_slotFree)
        {
            gamepad->status = mwin_slotLive;
            gamepad->generation += 1;
            gamepad->arrival = context->arrivals++;
            gamepad->state = (mwinGamepadState){0};
            memset(gamepad->rawButtons, 0, context->limits.rawButtonsPerGamepad * sizeof(bool));
            memset(gamepad->rawAxes, 0, context->limits.rawAxesPerGamepad * sizeof(float));
            gamepad->motionOn = false;
            gamepad->motion = (mwinGamepadMotion){0};
            StoreWithin(context, gamepad, info);
            PostGlobal(context, i, mwin_eventGamepadAdded, timeNs);
            return (int32_t)i;
        }
    }
    return -1;
}

void mwinChangeGamepad(mwinContext* context, uint32_t slot, const mwinGamepadInfo* info,
                       uint64_t timeNs)
{
    StoreWithin(context, &context->gamepads[slot], info);
    PostGlobal(context, slot, mwin_eventGamepadChanged, timeNs);
}

void mwinRemoveGamepad(mwinContext* context, uint32_t slot, uint64_t timeNs)
{
    PostGlobal(context, slot, mwin_eventGamepadRemoved, timeNs);
    context->gamepads[slot].status = mwin_slotDestroyed;
}

void mwinReleaseGamepad(mwinContext* context, mwinGamepadId gamepad)
{
    mwinGamepad* slot = &context->gamepads[gamepad.index1 - 1];
    if (slot->status == mwin_slotDestroyed && slot->generation == gamepad.generation)
    {
        slot->status = mwin_slotFree;
    }
}

void mwinPostGamepadButton(mwinContext* context, uint32_t slot, uint32_t button, bool down,
                           uint64_t timeNs)
{
    mwinGamepad* gamepad = &context->gamepads[slot];
    bool mapped = gamepad->info.mapped;
    if (button >= (mapped ? MWIN_GAMEPAD_BUTTONS : gamepad->info.rawButtonCount))
    {
        return;
    }
    uint32_t bit = 1u << (button & 31u);
    bool held = mapped ? (gamepad->state.buttons & bit) != 0 : gamepad->rawButtons[button];
    if (held == down)
    {
        return;
    }
    if (mapped)
    {
        gamepad->state.buttons =
            down ? gamepad->state.buttons | bit : gamepad->state.buttons & ~bit;
    }
    else
    {
        gamepad->rawButtons[button] = down;
    }
    mwinEvent event = {.kind = down ? mwin_eventGamepadButtonDown : mwin_eventGamepadButtonUp,
                       .timeNs = timeNs};
    event.data.gamepadButton = (mwinGamepadButtonEvent){mwinGamepadIdOf(context, slot),
                                                        (mwinGamepadButton)button, !mapped};
    mwinPostGamepadRecord(context, &event);
}

void mwinPostGamepadAxis(mwinContext* context, uint32_t slot, uint32_t axis, float value,
                         uint64_t timeNs)
{
    mwinGamepad* gamepad = &context->gamepads[slot];
    bool mapped = gamepad->info.mapped;
    if (axis >= (mapped ? MWIN_GAMEPAD_AXES : gamepad->info.rawAxisCount))
    {
        return;
    }
    float* kept = mapped ? &gamepad->state.axes[axis] : &gamepad->rawAxes[axis];
    if (*kept == value)
    {
        return;
    }
    *kept = value;
    mwinEvent event = {.kind = mwin_eventGamepadAxisMoved, .timeNs = timeNs};
    event.data.gamepadAxis = (mwinGamepadAxisEvent){mwinGamepadIdOf(context, slot),
                                                    (mwinGamepadAxis)axis, !mapped, value};
    mwinPostGamepadRecord(context, &event);
}

// A sample apart from the one before by more than this is after a gap
// (the sensors paused, the link dropped): it turns the pad only by its
// rate over this long.
#define MOTION_GAP_NS 100000000ull

void mwinPostGamepadMotion(mwinContext* context, uint32_t slot, const float acceleration[3],
                           const float rotationRate[3], uint64_t timeNs)
{
    mwinGamepad* gamepad = &context->gamepads[slot];
    if (!gamepad->motionOn)
    {
        return;
    }
    mwinGamepadMotion* motion = &gamepad->motion;
    uint64_t since = motion->timeNs != 0 && timeNs > motion->timeNs ? timeNs - motion->timeNs : 0;
    float seconds = (float)(since < MOTION_GAP_NS ? since : MOTION_GAP_NS) * 1e-9f;
    for (int i = 0; i < 3; i++)
    {
        motion->acceleration[i] = acceleration[i];
        motion->rotationRate[i] = rotationRate[i];
        motion->rotation[i] += rotationRate[i] * seconds;
    }
    motion->timeNs = timeNs;
}
