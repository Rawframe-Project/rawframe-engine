// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What a program is told of a call D3D12 refuses, and what it refuses as a
// device opens, kept for the program to read
// (mrhiInstance_GetDeviceRefusal). Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_REFUSAL_H
#define MAUL_RHI_SRC_D3D12_REFUSAL_H

#include "d3d12_api.h"
#include "driver.h"

// The result of a D3D12 or DXGI call, the one place that turns their codes
// into ours. A removed device may answer any code: the device's entry
// points ask D3D12 for that (AnswerOf in d3d12_device.c, and the frames).
static inline mrhiResult mrhiD3d12Status(HRESULT result)
{
    return SUCCEEDED(result)         ? mrhi_success
           : result == E_OUTOFMEMORY ? mrhi_errorMemory
                                     : mrhi_errorPlatform;
}

// The result of something D3D12 did not make: where it says that nothing
// failed, the platform has.
static inline mrhiResult mrhiD3d12Refused(HRESULT result)
{
    return FAILED(result) ? mrhiD3d12Status(result) : mrhi_errorPlatform;
}

// Whether D3D12 took a call that makes a part of a device: a refusal is
// kept, with how much of the part was asked for.
MRHI_NODISCARD static inline bool mrhiD3d12Took(HRESULT result, mrhiDeviceRefusal* refusal,
                                                mrhiRefusedPart part, uint64_t size)
{
    if (FAILED(result))
    {
        mrhiRefusePart(refusal, part, size, result);
    }
    return SUCCEEDED(result);
}

#endif // MAUL_RHI_SRC_D3D12_REFUSAL_H
