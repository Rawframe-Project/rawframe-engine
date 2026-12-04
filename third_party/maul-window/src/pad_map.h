// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A gamepad's numbered controls, as SDL numbers a device's buttons, axes
// and hats, and what they mean: through a mapping onto the standard
// layout, or as they are for a raw gamepad. The Linux and Win32 backends
// read devices into these, and post them from here. The controls live in
// rooms the backend gives, as many as the device can have, so no fixed
// count bounds them; the core keeps the context's raw limits of them.

#ifndef MAUL_WINDOW_SRC_PAD_MAP_H
#define MAUL_WINDOW_SRC_PAD_MAP_H

#include "core.h"
#include "pad_db.h"

typedef struct mwinPadControls
{
    // The mapping and the halves of the sticks from buttons, or NULL for
    // a raw gamepad.
    const mwinPadMapping* mapping;
    const mwinPadSource* halves;
    // How many of each the device has, each array holding at least that
    // many.
    uint32_t buttonCount;
    uint32_t axisCount;
    uint32_t hatCount;
    bool* buttons;
    // From -1 to 1.
    float* axes;
    // Each hat's direction bits (1 up, 2 right, 4 down, 8 left).
    uint8_t* hats;
} mwinPadControls;

// A value over a device's range as an axis's, from -1 to 1; 0 for an
// empty range.
float mwinPadNormalize(int32_t value, int32_t minimum, int32_t maximum);

// Posts what the controls mean now: a mapped gamepad's standard buttons
// and axes, or a raw one's buttons, axes, and each hat as two axes after
// the others. The core posts only changes.
void mwinPostPadControls(mwinContext* context, uint32_t slot, const mwinPadControls* controls,
                         uint64_t timeNs);

#endif // MAUL_WINDOW_SRC_PAD_MAP_H
