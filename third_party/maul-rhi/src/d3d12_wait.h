// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Waiting for a D3D12 fence. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_WAIT_H
#define MAUL_RHI_SRC_D3D12_WAIT_H

#include "d3d12_api.h"

// Waits, without end, until a fence reaches a value or the device is
// removed, which takes it past every value. The event is the device's one,
// so a wait that ran out of time earlier may wake this one before its own
// value: the fence is asked again. False for a fence that takes no wait,
// which is one of a device that is gone.
MRHI_NODISCARD static inline bool mrhiD3d12Await(ID3D12Fence* fence, uint64_t value, HANDLE event)
{
    while (ID3D12Fence_GetCompletedValue(fence) < value)
    {
        (void)ResetEvent(event);
        if (FAILED(ID3D12Fence_SetEventOnCompletion(fence, value, event)))
        {
            return false;
        }
        (void)WaitForSingleObject(event, INFINITE);
    }
    return true;
}

#endif // MAUL_RHI_SRC_D3D12_WAIT_H
