// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What Vulkan refuses as a device opens, kept for the program to read
// (mrhiInstance_GetDeviceRefusal). Included by the driver's files only.

#ifndef MAUL_RHI_SRC_VULKAN_REFUSAL_H
#define MAUL_RHI_SRC_VULKAN_REFUSAL_H

#include "driver.h"
#include "vulkan_api.h"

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
