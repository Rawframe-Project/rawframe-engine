// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Focus requests through xdg-activation: a token
// asked for with the latest input serial and the surface that has the
// keyboard, and the window activated with it once it comes. The first
// window shown activates itself with the launcher's token.

#ifndef MAUL_WINDOW_SRC_WAYLAND_ACTIVATION_H
#define MAUL_WINDOW_SRC_WAYLAND_ACTIVATION_H

#include "wayland.h"

// Carries out a focus request: -1 while the token comes, else the
// outcome.
int mwinWaylandRequestFocus(mwinWaylandWindow* window, uint32_t request);

// Keeps XDG_ACTIVATION_TOKEN and removes the variable, so that programs
// this one starts do not take it. Only as the context starts: changing
// the environment later would race with a getenv on a thread the
// program has started since.
void mwinWaylandTakeLaunchToken(mwinWaylandPlatform* platform);

// Activates a window with the token kept, once for the context.
void mwinWaylandActivateAtStart(mwinWaylandWindow* window);

// Lets go of a token still coming.
void mwinWaylandDropActivation(mwinWaylandWindow* window);

#endif // MAUL_WINDOW_SRC_WAYLAND_ACTIVATION_H
