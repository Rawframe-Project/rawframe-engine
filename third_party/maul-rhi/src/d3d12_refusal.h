// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What D3D12 refuses as a device opens, kept for the program to read
// (mrhiInstance_GetDeviceRefusal). Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_REFUSAL_H
#define MAUL_RHI_SRC_D3D12_REFUSAL_H

#include "d3d12_api.h"
#include "driver.h"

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
