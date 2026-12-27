// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The version of a graphics card's driver as text in an adapter's info,
// from the numbers a system gives. Included by the drivers' files only.

#ifndef MAUL_RHI_SRC_VERSION_TEXT_H
#define MAUL_RHI_SRC_VERSION_TEXT_H

#include "maul-rhi/instance.h"

// Writes the numbers with points between them, such as 32.0.16.1088, those
// after the first with at least so many digits, 1 or 2. At most four
// numbers, which the info always has room for.
static inline void mrhiWriteDriverVersion(mrhiAdapterInfo* info, const uint32_t* numbers,
                                          uint32_t count, uint32_t digits)
{
    size_t length = 0;
    for (uint32_t i = 0; i < count && i < 4; ++i)
    {
        if (i > 0)
        {
            info->driverVersion[length++] = '.';
        }
        // The digits from the last to the first: ten at most.
        char reversed[10];
        uint32_t written = 0;
        uint32_t left = numbers[i];
        do
        {
            reversed[written++] = (char)('0' + left % 10);
            left /= 10;
        } while (left > 0 || (i > 0 && written < digits));
        while (written > 0)
        {
            info->driverVersion[length++] = reversed[--written];
        }
    }
    info->driverVersionLength = length;
}

#endif // MAUL_RHI_SRC_VERSION_TEXT_H
