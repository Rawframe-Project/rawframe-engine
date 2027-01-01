// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What a program is told of a call Vulkan refuses, and what it refuses as a
// device opens, kept for the program to read
// (mrhiInstance_GetDeviceRefusal). Included by the driver's files only.

#ifndef MAUL_RHI_SRC_VULKAN_REFUSAL_H
#define MAUL_RHI_SRC_VULKAN_REFUSAL_H

#include "driver.h"
#include "vulkan_api.h"

// The result of a Vulkan call, the one place that turns its codes into
// ours. A descriptor pool fails with codes of its own for want of memory.
// Where a code means more, as for a surface or another process's handle,
// the caller takes it out first.
static inline mrhiResult mrhiVulkanStatus(VkResult result)
{
    switch (result)
    {
    case VK_SUCCESS:
        return mrhi_success;
    case VK_ERROR_OUT_OF_HOST_MEMORY:
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
    case VK_ERROR_OUT_OF_POOL_MEMORY:
    case VK_ERROR_FRAGMENTATION:
        return mrhi_errorMemory;
    case VK_ERROR_DEVICE_LOST:
        return mrhi_errorDeviceLost;
    default:
        return mrhi_errorPlatform;
    }
}

// The answer to a call that makes a part of a device, as it is: a refusal is
// kept, with how much of the part was asked for.
static inline VkResult mrhiVulkanTook(VkResult result, mrhiDeviceRefusal* refusal,
                                      mrhiRefusedPart part, uint64_t size)
{
    if (result != VK_SUCCESS)
    {
        mrhiRefusePart(refusal, part, size, result);
    }
    return result;
}

#endif // MAUL_RHI_SRC_VULKAN_REFUSAL_H
