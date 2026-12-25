// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The memory of a device's card: made ahead for its buffers and textures,
// and reported. Both are the driver's to do.

#include "device_core.h"
#include "outputs.h"

#include "generated/out_copies.h"

mrhiResult mrhiDevice_ReserveMemory(mrhiDevice* device, uint64_t bufferBytes, uint64_t textureBytes)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    mrhiResult status = mrhiDeviceUsable(device);
    if (status != mrhi_success)
    {
        return status;
    }
    return mrhiDriverStatus(device, device->driver.vtable->reserveMemory(
                                        device->driver.self, bufferBytes, textureBytes));
}

mrhiResult mrhiDevice_GetMemory(mrhiDevice* device, mrhiDeviceMemory* memoryOut)
{
    mrhiClearOutput(memoryOut, sizeof(*memoryOut));
    if (device == nullptr || memoryOut == nullptr)
    {
        return device == nullptr ? mrhi_errorInvalid
                                 : mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhiDeviceUsable(device);
    if (status != mrhi_success)
    {
        return status;
    }
    mrhiDeviceMemory memory = {0};
    device->driver.vtable->deviceMemory(device->driver.self, &memory);
    mrhiOutDeviceMemory(memoryOut, &memory);
    return mrhi_success;
}
