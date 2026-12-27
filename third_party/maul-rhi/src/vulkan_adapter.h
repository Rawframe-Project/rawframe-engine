// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Vulkan physical devices as adapters: the floor a device must meet to be
// listed, and its facts, features, limits and format caps, as the
// contract's Vulkan rows map them.

#ifndef MAUL_RHI_SRC_VULKAN_ADAPTER_H
#define MAUL_RHI_SRC_VULKAN_ADAPTER_H

#include "allocator.h"
#include "driver.h"
#include "vulkan_api.h"
#include "vulkan_facts.h"

// Describes a physical device as an adapter whose handle is the device: 0,
// or why a device is below the floor, with only what it is written. The
// allocator lends room to read its extensions.
MRHI_NODISCARD mrhiLeftOutReason mrhiDescribeVulkanAdapter(const mrhiVulkan* vulkan,
                                                           const mrhiAllocator* allocator,
                                                           VkPhysicalDevice device,
                                                           mrhiDriverAdapter* adapterOut);

// The depth and stencil format a device uses: the first of D24S8 and
// D32S8 it renders to.
VkFormat mrhiVulkanDepthStencil(const mrhiVulkan* vulkan, VkPhysicalDevice device);

// The Vulkan format of a format, given the device's depth and stencil
// format; VK_FORMAT_UNDEFINED for one the contract does not list.
VkFormat mrhiVulkanFormat(mrhiFormat format, VkFormat depthStencil);

// The queue family with graphics and compute a listed device has.
uint32_t mrhiVulkanQueueFamily(const mrhiVulkan* vulkan, VkPhysicalDevice device);

// The queue family each pass class runs on, by class: the graphics
// family; a family with compute and without graphics; and a family that
// only transfers, copying images texel by texel. Each other family keeps
// at least the graphics family's timestamp bits. UINT32_MAX where the
// device has none.
void mrhiVulkanQueueFamilies(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                             uint32_t familiesOut[MRHI_PASS_CLASSES]);

// The time domain of the host's monotonic clock, which present times are
// given in: QueryPerformanceCounter's on Windows, CLOCK_MONOTONIC's
// elsewhere; VK_TIME_DOMAIN_MAX_ENUM_KHR on Apple systems, where Vulkan
// names neither mach_absolute_time nor a clock that matches it.
VkTimeDomainKHR mrhiVulkanHostDomain(void);

// Which of the named extensions the instance (device VK_NULL_HANDLE) or
// a physical device offers, one bit each in the names' order, at most
// 32; 0 when the list cannot be read.
uint32_t mrhiVulkanExtensions(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                              VkPhysicalDevice device, const char* const* names, uint32_t count);

// Fills what a format can do on a device.
void mrhiGetVulkanFormatCaps(const mrhiVulkan* vulkan, VkPhysicalDevice device, mrhiFormat format,
                             mrhiFormatCaps* capsOut);

#endif // MAUL_RHI_SRC_VULKAN_ADAPTER_H
