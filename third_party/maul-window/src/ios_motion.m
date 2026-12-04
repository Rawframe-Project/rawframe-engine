// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The device's motion on iOS: Core Motion's device motion, started while
// a window asks (mwinFollowDeviceMotion) and read at every pump. Updates
// are started with no handler, so Core Motion keeps the latest reading
// and no queue or thread is involved. Core Motion measures in g, its
// gravity points down and its raw acceleration is gravity's sign turned:
// both are turned and scaled into the contract's m/s^2, up positive. Its
// attitude takes the device's axes to a frame whose z is vertical and
// whose x is fixed when the updates start (iOS gives north only with
// the compass, which asks the user for location).

#include "ios.h"

#import <CoreMotion/CoreMotion.h>
#include <math.h>

// Standard gravity, in m/s^2 per g.
#define STANDARD_GRAVITY 9.80665f

// Readings a second asked for: a frame's worth at 60 Hz.
#define UPDATES_PER_SECOND 60.0

// The manager, made at the first request: Apple asks for one an app.
static CMMotionManager* Manager(mwinIOSPlatform* platform)
{
    if (platform->motion == nil)
    {
        platform->motion = [[CMMotionManager alloc] init];
        ((CMMotionManager*)platform->motion).deviceMotionUpdateInterval = 1.0 / UPDATES_PER_SECOND;
    }
    return platform->motion;
}

mwinOutcome mwinIOSSetDeviceMotion(mwinIOSPlatform* platform, bool enabled)
{
    // Stopping needs nothing of the device; the pump stops the updates.
    if (!enabled)
    {
        return mwin_outcomeDone;
    }
    return Manager(platform).deviceMotionAvailable ? mwin_outcomeDone : mwin_outcomeUnsupported;
}

// How far the device is turned from portrait, counter-clockwise, as the
// interface of the first window that asks follows it.
static uint32_t QuarterTurns(const mwinIOSPlatform* platform)
{
    const mwinContext* context = platform->context;
    for (uint32_t i = 0; i < context->limits.windows; i++)
    {
        const mwinWindow* window = &context->windows[i];
        UIWindowScene* scene = platform->windows[i].scene;
        if (window->status != mwin_slotLive || !window->state.deviceMotion || scene == nil)
        {
            continue;
        }
        UIInterfaceOrientation orientation;
        if (@available(iOS 16.0, *))
        {
            orientation = scene.effectiveGeometry.interfaceOrientation;
        }
        else
        {
            orientation = scene.interfaceOrientation;
        }
        switch (orientation)
        {
        case UIInterfaceOrientationLandscapeRight:
            // The home side on the right: the top turned to the left.
            return 1;
        case UIInterfaceOrientationPortraitUpsideDown:
            return 2;
        case UIInterfaceOrientationLandscapeLeft:
            return 3;
        default:
            return 0;
        }
    }
    return 0;
}

void mwinIOSPumpMotion(mwinIOSPlatform* platform)
{
    bool wanted = mwinFollowDeviceMotion(platform->context);
    CMMotionManager* manager = platform->motion;
    if (manager == nil)
    {
        return;
    }
    if (wanted && !manager.deviceMotionActive && manager.deviceMotionAvailable)
    {
        [manager startDeviceMotionUpdatesUsingReferenceFrame:
                     CMAttitudeReferenceFrameXArbitraryCorrectedZVertical];
        platform->motionTime = 0.0;
    }
    else if (!wanted && manager.deviceMotionActive)
    {
        [manager stopDeviceMotionUpdates];
    }
    CMDeviceMotion* motion = wanted ? manager.deviceMotion : nil;
    if (motion == nil || motion.timestamp <= platform->motionTime)
    {
        return;
    }
    platform->motionTime = motion.timestamp;
    CMAcceleration gravity = motion.gravity;
    CMAcceleration user = motion.userAcceleration;
    CMRotationRate rate = motion.rotationRate;
    CMQuaternion attitude = motion.attitude.quaternion;
    // The timestamp counts from boot as CLOCK_UPTIME_RAW does.
    double seconds = motion.timestamp;
    mwinMotionSample sample = {
        .sensors = mwin_sensorAcceleration | mwin_sensorRotationRate | mwin_sensorGravity |
                   mwin_sensorAttitude,
        .acceleration = {-STANDARD_GRAVITY * (float)(gravity.x + user.x),
                         -STANDARD_GRAVITY * (float)(gravity.y + user.y),
                         -STANDARD_GRAVITY * (float)(gravity.z + user.z)},
        .rotationRate = {(float)rate.x, (float)rate.y, (float)rate.z},
        .gravity = {-STANDARD_GRAVITY * (float)gravity.x, -STANDARD_GRAVITY * (float)gravity.y,
                    -STANDARD_GRAVITY * (float)gravity.z},
        .attitude = {(float)attitude.x, (float)attitude.y, (float)attitude.z, (float)attitude.w},
        .quarterTurns = QuarterTurns(platform),
        .timeNs = isfinite(seconds) && seconds > 0.0 && seconds < 1.0e9
                      ? (uint64_t)(seconds * 1.0e9)
                      : mwinIOSNow(),
    };
    mwinPostDeviceMotion(platform->context, &sample);
}

void mwinIOSStopMotion(mwinIOSPlatform* platform)
{
    CMMotionManager* manager = platform->motion;
    if (manager != nil)
    {
        [manager stopDeviceMotionUpdates];
        [manager release];
        platform->motion = nil;
    }
}
