// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The motion of the device the program runs on: the request that asks
// for its sensors, whether they should run, and their readings turned
// from the device's axes into the display's and kept until taken. The
// readings come from the platform, so each is checked here: a value that
// is not finite is dropped with its sensor, and an attitude is made a
// unit quaternion or dropped.

#include "core.h"

#include <math.h>

// A reading apart from the one before by more than this is after a gap
// (the sensors paused, the program stalled): it turns the device only by
// its rate over this long, as a gamepad's does (pad.c).
#define MOTION_GAP_NS 100000000ull

// An attitude whose length is below this is no rotation.
#define ATTITUDE_LENGTH_MIN 0.5f

mwinResult mwinWindow_RequestDeviceMotion(mwinContext* context, mwinWindowId window, bool enabled,
                                          mwinRequestId* requestOut)
{
    mwinClearOut(requestOut, sizeof *requestOut);
    if (mwinIsBusy(context))
    {
        return mwinBusy(context);
    }
    uint32_t slot = 0;
    int32_t request = 0;
    mwinResult status =
        mwinBeginRequest(context, window, mwin_requestDeviceMotion, &slot, &request);
    if (status == mwin_success)
    {
        context->windows[slot].requests[request].value.deviceMotion = enabled;
        mwinSubmitRequest(context, slot, request, requestOut);
    }
    return status;
}

mwinResult mwinContext_TakeDeviceMotion(mwinContext* context, mwinDeviceMotion* motionOut)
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
    *motionOut = context->deviceMotion;
    context->deviceMotion.rotation[0] = 0.0f;
    context->deviceMotion.rotation[1] = 0.0f;
    context->deviceMotion.rotation[2] = 0.0f;
    return mwin_success;
}

bool mwinFollowDeviceMotion(mwinContext* context)
{
    bool wanted = false;
    for (uint32_t i = 0; i < context->limits.windows && !wanted; i++)
    {
        const mwinWindow* window = &context->windows[i];
        wanted = window->status == mwin_slotLive && window->state.deviceMotion &&
                 window->state.visible && window->state.mode != mwin_modeMinimized;
    }
    if (wanted != context->deviceMotionOn)
    {
        context->deviceMotionOn = wanted;
        context->deviceMotion = (mwinDeviceMotion){0};
        context->rotationRateNs = 0;
    }
    return wanted;
}

MWIN_NODISCARD static bool IsFinite(const float* values, int count)
{
    for (int i = 0; i < count; i++)
    {
        if (!isfinite(values[i]))
        {
            return false;
        }
    }
    return true;
}

// Turns a vector from the device's axes into the display's, for a device
// turned counter-clockwise by quarterTurns: about z, the other way.
static void TurnVector(const float in[3], uint32_t quarterTurns, float out[3])
{
    switch (quarterTurns & 3u)
    {
    case 1:
        out[0] = -in[1];
        out[1] = in[0];
        break;
    case 2:
        out[0] = -in[0];
        out[1] = -in[1];
        break;
    case 3:
        out[0] = in[1];
        out[1] = -in[0];
        break;
    default:
        out[0] = in[0];
        out[1] = in[1];
        break;
    }
    out[2] = in[2];
}

// Makes an attitude, which takes the device's axes to the world's, one
// that takes the display's: the device's attitude after a turn about z
// that takes the display's axes to the device's. False for one that is
// no rotation.
MWIN_NODISCARD static bool TurnAttitude(const float in[4], uint32_t quarterTurns, float out[4])
{
    float length = sqrtf(in[0] * in[0] + in[1] * in[1] + in[2] * in[2] + in[3] * in[3]);
    if (!isfinite(length) || length < ATTITUDE_LENGTH_MIN)
    {
        return false;
    }
    float x = in[0] / length;
    float y = in[1] / length;
    float z = in[2] / length;
    float w = in[3] / length;
    // The turn about z by -quarterTurns quarters, as (0, 0, s, c).
    static const float s_sin[4] = {0.0f, -0.70710678f, -1.0f, -0.70710678f};
    static const float s_cos[4] = {1.0f, 0.70710678f, 0.0f, -0.70710678f};
    float s = s_sin[quarterTurns & 3u];
    float c = s_cos[quarterTurns & 3u];
    // (x, y, z, w) * (0, 0, s, c).
    out[0] = x * c + y * s;
    out[1] = y * c - x * s;
    out[2] = z * c + w * s;
    out[3] = w * c - z * s;
    return true;
}

void mwinPostDeviceMotion(mwinContext* context, const mwinMotionSample* sample)
{
    if (!context->deviceMotionOn)
    {
        return;
    }
    mwinDeviceMotion* motion = &context->deviceMotion;
    mwinDeviceSensors sensors = sample->sensors;
    if ((sensors & mwin_sensorAcceleration) != 0 && IsFinite(sample->acceleration, 3))
    {
        TurnVector(sample->acceleration, sample->quarterTurns, motion->acceleration);
        motion->sensors |= mwin_sensorAcceleration;
    }
    if ((sensors & mwin_sensorGravity) != 0 && IsFinite(sample->gravity, 3))
    {
        TurnVector(sample->gravity, sample->quarterTurns, motion->gravity);
        motion->sensors |= mwin_sensorGravity;
    }
    if ((sensors & mwin_sensorAttitude) != 0 &&
        TurnAttitude(sample->attitude, sample->quarterTurns, motion->attitude))
    {
        motion->sensors |= mwin_sensorAttitude;
    }
    if ((sensors & mwin_sensorRotationRate) != 0 && IsFinite(sample->rotationRate, 3))
    {
        float rate[3];
        TurnVector(sample->rotationRate, sample->quarterTurns, rate);
        uint64_t since = context->rotationRateNs != 0 && sample->timeNs > context->rotationRateNs
                             ? sample->timeNs - context->rotationRateNs
                             : 0;
        float seconds = (float)(since < MOTION_GAP_NS ? since : MOTION_GAP_NS) * 1e-9f;
        for (int i = 0; i < 3; i++)
        {
            motion->rotationRate[i] = rate[i];
            float turned = motion->rotation[i] + rate[i] * seconds;
            // A rate near the float's end would make the sum infinite.
            if (isfinite(turned))
            {
                motion->rotation[i] = turned;
            }
        }
        if (sample->timeNs > context->rotationRateNs)
        {
            context->rotationRateNs = sample->timeNs;
        }
        motion->sensors |= mwin_sensorRotationRate;
    }
    if (sample->timeNs > motion->timeNs)
    {
        motion->timeNs = sample->timeNs;
    }
}
