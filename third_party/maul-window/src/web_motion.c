// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The device's motion on the web. The page pushes a record for each
// devicemotion and deviceorientation event while a window asks, with
// the screen's orientation angle; this file turns them into readings.
// The browser's units are the contract's for acceleration, which counts
// gravity as a device lying still reading +9.8 up; its rotation rate is
// in degrees a second about z (alpha), x (beta) and y (gamma), and its
// orientation the angles of an intrinsic z-x'-y'' turn from the earth's
// frame, which the W3C's own worked example makes a quaternion. A
// browser with requestPermission is asked before either is told, and
// Safari asks its user only from a gesture of the user's: then the
// request waits for the next tap or key.

#include "web_motion.h"

#include "web_js.h"

#include <math.h>

#define DEGREES_TO_RADIANS 0.017453292519943295

// clang-format off
// Whether the page has the events; whether the browser asks first. Where
// it does (Safari, and Chrome, which grants at once), the question is
// put now, and again at the user's next gesture where the browser wants
// one to ask (a NotAllowedError); the answer is an mwin_webMotionAnswered
// record of the window's generation. 0 done, 1 unsupported, -1 asked.
EM_JS(int, mwinPageAskMotion, (const mwinContext* context, uint32_t slot, uint32_t generation), {
    if (typeof window === 'undefined' || (typeof DeviceMotionEvent === 'undefined' &&
                                          typeof DeviceOrientationEvent === 'undefined')) {
        return 1;
    }
    const state = Module.mwinWeb.get(context);
    const ask = typeof DeviceMotionEvent !== 'undefined' ? DeviceMotionEvent.requestPermission : null;
    if (typeof ask !== 'function' || state.motionGranted) {
        return 0;
    }
    const answer = code => state.push(28, slot, code, 0, 0, 0, 0, 0, 0, generation);
    const gestures = ['pointerup', 'keyup', 'touchend'];
    const stop = () => gestures.forEach(type => document.removeEventListener(type, once, true));
    function put(atGesture) {
        let asked;
        try {
            asked = DeviceMotionEvent.requestPermission();
        } catch (error) {
            asked = Promise.reject(error);
        }
        Promise.resolve(asked).then(result => {
            state.motionGranted = result === 'granted';
            answer(state.motionGranted ? 0 : 2);
        }, error => {
            const notAllowed = error && error.name === 'NotAllowedError';
            if (notAllowed && !atGesture) {
                gestures.forEach(type => document.addEventListener(type, once, true));
                state.listeners.push(stop);
            } else {
                answer(notAllowed ? 2 : 5);
            }
        });
    }
    function once() {
        stop();
        put(true);
    }
    put(false);
    return -1;
});

// Listens to the events, or no longer. A reading's absent values (null)
// go as NaN, and the code says which groups it has.
EM_JS(void, mwinPageListenMotion, (const mwinContext* context, bool on), {
    const state = Module.mwinWeb.get(context);
    if (!on) {
        if (state.motionStop) {
            state.motionStop();
        }
        return;
    }
    if (state.motionStop || typeof window === 'undefined') {
        return;
    }
    const angle = () => {
        const orientation = typeof screen !== 'undefined' ? screen.orientation : null;
        if (orientation && typeof orientation.angle === 'number') {
            return orientation.angle;
        }
        return typeof window.orientation === 'number' ? window.orientation : 0;
    };
    const number = (from, key) => (from && typeof from[key] === 'number' ? from[key] : NaN);
    const has = (from, keys) => !!from && keys.every(key => from[key] !== null && from[key] !== undefined);
    const xyz = ['x', 'y', 'z'];
    const turns = ['alpha', 'beta', 'gamma'];
    const motion = event => {
        const all = event.accelerationIncludingGravity;
        const rate = event.rotationRate;
        const user = event.acceleration;
        const groups = (has(all, xyz) ? 1 : 0) | (has(rate, turns) ? 2 : 0);
        if (groups !== 0) {
            state.push(29, -1, groups, number(all, 'x'), number(all, 'y'), number(all, 'z'),
                       number(rate, 'alpha'), number(rate, 'beta'), number(rate, 'gamma'), angle());
        }
        if (has(all, xyz) && has(user, xyz)) {
            state.push(30, -1, 1, number(user, 'x'), number(user, 'y'), number(user, 'z'),
                       number(all, 'x'), number(all, 'y'), number(all, 'z'), angle());
        }
    };
    const orientation = event => {
        if (has(event, turns)) {
            state.push(31, -1, event.absolute ? 1 : 0, number(event, 'alpha'),
                       number(event, 'beta'), number(event, 'gamma'), 0, 0, 0, angle());
        }
    };
    window.addEventListener('devicemotion', motion);
    window.addEventListener('deviceorientation', orientation);
    state.motionStop = () => {
        window.removeEventListener('devicemotion', motion);
        window.removeEventListener('deviceorientation', orientation);
        state.motionStop = null;
    };
    state.listeners.push(() => state.motionStop && state.motionStop());
});
// clang-format on

int mwinWebSetDeviceMotion(mwinContext* context, uint32_t slot, bool enabled)
{
    // Stopping needs nothing of the page; the pump stops listening.
    if (!enabled)
    {
        return mwin_outcomeDone;
    }
    int asked = mwinPageAskMotion(context, slot, context->windows[slot].generation);
    return asked < 0 ? -1 : asked == 0 ? mwin_outcomeDone : mwin_outcomeUnsupported;
}

void mwinWebPumpMotion(mwinWebPlatform* platform)
{
    bool wanted = mwinFollowDeviceMotion(platform->context);
    if (wanted != platform->motion)
    {
        platform->motion = wanted;
        mwinPageListenMotion(platform->context, wanted);
    }
}

// The screen's angle as quarter turns of the device, counter-clockwise:
// 0 for one that is not a whole quarter.
static uint32_t QuarterTurns(int32_t angle)
{
    int32_t turned = angle % 360;
    turned = turned < 0 ? turned + 360 : turned;
    return turned % 90 == 0 ? (uint32_t)(turned / 90) : 0;
}

static void Answer(mwinWebPlatform* platform, const mwinWebRecord* record)
{
    mwinContext* context = platform->context;
    if (record->slot < 0 || (uint32_t)record->slot >= context->limits.windows)
    {
        return;
    }
    uint32_t slot = (uint32_t)record->slot;
    const mwinWindow* window = &context->windows[slot];
    if (window->status != mwin_slotLive || window->generation != (uint32_t)record->extra)
    {
        return;
    }
    mwinOutcome outcome = record->code == mwin_outcomeDone || record->code == mwin_outcomeDenied
                              ? (mwinOutcome)record->code
                              : mwin_outcomeFailed;
    int32_t request =
        mwinFindActiveRequest(window, context->limits.requestsPerWindow, mwin_requestDeviceMotion);
    if (request >= 0)
    {
        mwinComplete(context, slot, (uint32_t)request, outcome);
    }
}

// The W3C's worked example: the quaternion of the turn by alpha about
// z, then beta about x, then gamma about y, which takes the device's
// axes to the earth's.
static void Attitude(double alpha, double beta, double gamma, float out[4])
{
    double x = beta * DEGREES_TO_RADIANS * 0.5;
    double y = gamma * DEGREES_TO_RADIANS * 0.5;
    double z = alpha * DEGREES_TO_RADIANS * 0.5;
    double cX = cos(x);
    double cY = cos(y);
    double cZ = cos(z);
    double sX = sin(x);
    double sY = sin(y);
    double sZ = sin(z);
    out[0] = (float)(sX * cY * cZ - cX * sY * sZ);
    out[1] = (float)(cX * sY * cZ + sX * cY * sZ);
    out[2] = (float)(cX * cY * sZ + sX * sY * cZ);
    out[3] = (float)(cX * cY * cZ - sX * sY * sZ);
}

void mwinWebHandleMotionRecord(mwinWebPlatform* platform, const mwinWebRecord* record)
{
    if (record->kind == mwin_webMotionAnswered)
    {
        Answer(platform, record);
        return;
    }
    mwinMotionSample sample = {
        .quarterTurns = QuarterTurns(record->extra),
        .timeNs = mwinWebNanoseconds(record->timeMs),
    };
    switch (record->kind)
    {
    case mwin_webDeviceMotion:
        sample.sensors = ((record->code & 1) != 0 ? mwin_sensorAcceleration : 0u) |
                         ((record->code & 2) != 0 ? mwin_sensorRotationRate : 0u);
        sample.acceleration[0] = record->x;
        sample.acceleration[1] = record->y;
        sample.acceleration[2] = record->z;
        // Beta about x, gamma about y, alpha about z.
        sample.rotationRate[0] = (float)((double)record->v * DEGREES_TO_RADIANS);
        sample.rotationRate[1] = (float)((double)record->u * DEGREES_TO_RADIANS);
        sample.rotationRate[2] = (float)((double)record->w * DEGREES_TO_RADIANS);
        break;
    case mwin_webDeviceGravity:
        // Gravity is what the acceleration with it has over the one
        // without.
        sample.sensors = mwin_sensorGravity;
        sample.gravity[0] = record->w - record->x;
        sample.gravity[1] = record->v - record->y;
        sample.gravity[2] = record->u - record->z;
        break;
    case mwin_webDeviceOrientation:
        sample.sensors = mwin_sensorAttitude;
        Attitude((double)record->x, (double)record->y, (double)record->z, sample.attitude);
        break;
    default:
        return;
    }
    mwinPostDeviceMotion(platform->context, &sample);
}
