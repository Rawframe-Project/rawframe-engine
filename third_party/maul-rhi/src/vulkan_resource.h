// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Buffers and textures as Vulkan creates them: their create infos from
// the defs the core has checked, as the contract's Vulkan rows map
// them.

#ifndef MAUL_RHI_SRC_VULKAN_RESOURCE_H
#define MAUL_RHI_SRC_VULKAN_RESOURCE_H

#include "driver.h"
#include "vertex_range.h"
#include "vulkan_api.h"

#include "maul-rhi/resources.h"

// The queue families a device's buffers and images are used on. With
// more than one, each is made concurrent over them all, so that the
// passes of each family's queue use it with no ownership transfer. And the
// room past a vertex buffer's end (vertex_range.h).
typedef struct mrhiVulkanSharing
{
    uint32_t families[MRHI_PASS_CLASSES];
    uint32_t count;
    mrhiVertexRoom vertexRoom;
} mrhiVulkanSharing;

// An image's create info with the format list it points to.
typedef struct mrhiVulkanImage
{
    VkImageCreateInfo info;
    VkImageFormatListCreateInfo list;
    VkFormat formats[1 + MRHI_VIEW_FORMATS];
} mrhiVulkanImage;

// Fills an image's create info from a texture def, with the device's
// depth and stencil format and its families. The info points into the
// struct and the sharing, which must not move before it is used.
void mrhiVulkanImageOf(const mrhiTextureDef* def, VkFormat depthStencil,
                       const mrhiVulkanSharing* sharing, mrhiVulkanImage* imageOut);

// The image usage a texture usage is for a format.
VkImageUsageFlags mrhiVulkanImageUsage(mrhiTextureUsage usage, mrhiFormat format);

// The usage an image must have been made with to be in a layout, 0 where
// any will do.
VkImageUsageFlags mrhiVulkanLayoutUsage(VkImageLayout layout);

// A buffer's create info from a buffer def, shared by the device's
// families; it points into the sharing.
VkBufferCreateInfo mrhiVulkanBufferOf(const mrhiBufferDef* def, const mrhiVulkanSharing* sharing);

// A buffer's create info for a size and usage, shared by the device's
// families; it points into the sharing.
VkBufferCreateInfo mrhiVulkanBufferInfo(VkDeviceSize size, VkBufferUsageFlags usage,
                                        const mrhiVulkanSharing* sharing);

#endif // MAUL_RHI_SRC_VULKAN_RESOURCE_H
