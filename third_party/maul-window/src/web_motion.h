// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The device's motion on the web: devicemotion and deviceorientation,
// listened to while a window asks, after the permission a browser asks
// the user for where it has one (Safari's).

#ifndef MAUL_WINDOW_SRC_WEB_MOTION_H
#define MAUL_WINDOW_SRC_WEB_MOTION_H

#include "web.h"

// A request's answer: done or unsupported now, or -1 when the browser
// asks the user first, answered by an mwin_webMotionAnswered record.
int mwinWebSetDeviceMotion(mwinContext* context, uint32_t slot, bool enabled);

// Listens to the device's motion while the windows ask, or no longer;
// each pump calls it.
void mwinWebPumpMotion(mwinWebPlatform* platform);

// A record of the motion's: an answer, or a reading. Its numbers are as
// the page wrote them, as the core drops a reading's that are not
// finite.
void mwinWebHandleMotionRecord(mwinWebPlatform* platform, const mwinWebRecord* record);

#endif // MAUL_WINDOW_SRC_WEB_MOTION_H
