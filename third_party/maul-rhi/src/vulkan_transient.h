// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan frame slot's transients: the blocks of memory the core's plan
// places them in, the images and buffers the slot's running frame uses,
// and those of its frames before, kept to be used again. Included by the
// driver's files only.

#ifndef MAUL_RHI_SRC_VULKAN_TRANSIENT_H
#define MAUL_RHI_SRC_VULKAN_TRANSIENT_H

#include "driver.h"
#include "transient_blocks.h"
#include "transient_shape.h"
#include "vulkan_resource.h"
#include "vulkan_view.h"

// What a transient was made from, by which a later frame knows it, and
// its place and block, or none for a target a tile GPU keeps on chip.
typedef struct mrhiVulkanShape
{
    mrhiTransientShape made;
    uint64_t offset;
    uint32_t block;
} mrhiVulkanShape;

// A transient: its image with its number (vulkan_view.h) or its buffer, the memory of its own a
// target kept on chip has, the memory types it takes, whether it has its memory yet, whether
// another of the running frame had it before, and when a frame last used it.
typedef struct mrhiVulkanTransient
{
    VkImage image;
    uint64_t number;
    VkBuffer buffer;
    VkDeviceMemory own;
    mrhiVulkanShape shape;
    uint32_t types;
    uint64_t usedNs;
    bool bound;
    bool aliased;
} mrhiVulkanTransient;

typedef struct mrhiVulkanTransients
{
    // The blocks and their memory, all of one type, which the frame takes.
    mrhiFrameBlocks blocks;
    VkDeviceMemory memory[MRHI_FRAME_BLOCKS];
    uint32_t memoryType;
    // The host's clock as the slot's last frame took its transients.
    uint64_t nowNs;
    // The frame's, by frame slot, with no object where it has none.
    mrhiVulkanTransient* used;
    uint32_t usedCount;
    // Those kept, in the order of their last use, the last frame's last and
    // in its order, from next on; a
    // frame like it finds each where it looks first. Both tables have a
    // place for each resource a frame may have.
    mrhiVulkanTransient* kept;
    uint32_t keptCount;
    uint32_t next;
    uint32_t limit;
} mrhiVulkanTransients;

// What transients are made with: the device, its memory, its depth and
// stencil format, the families that share it and its kept views.
typedef struct mrhiVulkanMaker
{
    const mrhiVulkanDevice* api;
    VkDevice device;
    const VkPhysicalDeviceMemoryProperties* memory;
    VkFormat depthStencil;
    const mrhiVulkanSharing* sharing;
    mrhiVulkanViews* views;
} mrhiVulkanMaker;

// Gives each of a frame's transients that a pass uses its object: a kept
// one made the same at the same place, or a new one bound where the core
// put it. On a failure those taken are still in the set, to be dropped.
MRHI_NODISCARD VkResult mrhiVulkanTakeTransients(mrhiVulkanTransients* set,
                                                 const mrhiVulkanMaker* maker,
                                                 const mrhiDriverFrame* frame);

// Whether a barrier of the running frame, taken in their order, is a first
// use of memory that another of its transients had before. The plan marks
// the resource's first pass; its parts first used later are from the
// undefined state too, and an image barrier covers only the part it names.
MRHI_NODISCARD bool mrhiVulkanAliases(mrhiVulkanTransients* set, const mrhiBarrier* barrier);

// Keeps a finished frame's transients for the slot's next frame, and
// destroys those that went unused too long.
void mrhiVulkanKeepTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker);

// Destroys the transients of a frame that failed.
void mrhiVulkanDropTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker);

// Destroys every transient and frees the blocks.
void mrhiVulkanCloseTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker);

#endif // MAUL_RHI_SRC_VULKAN_TRANSIENT_H
