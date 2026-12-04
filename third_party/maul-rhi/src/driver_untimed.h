// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The present time function of a driver that does not grant
// present_timing, which the core therefore never calls: each driver that
// includes it puts it in its device vtable.

#ifndef MAUL_RHI_SRC_DRIVER_UNTIMED_H
#define MAUL_RHI_SRC_DRIVER_UNTIMED_H

#include "driver.h"

static size_t PresentTimes(void* self, mrhiDriverPresentTime* times, size_t capacity)
{
    (void)self;
    (void)times;
    (void)capacity;
    return 0;
}

#endif // MAUL_RHI_SRC_DRIVER_UNTIMED_H
