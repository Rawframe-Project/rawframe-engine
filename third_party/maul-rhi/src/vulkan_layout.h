// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Where a Vulkan device's tables lie in the one block it takes from the
// program's allocator (vulkan_layout.c): sized from its def's budgets
// and limits when it is made, so that nothing it does later allocates.

#ifndef MAUL_RHI_SRC_VULKAN_LAYOUT_H
#define MAUL_RHI_SRC_VULKAN_LAYOUT_H

#include "allocator.h"
#include "vulkan_frame.h"

#include "maul-rhi/device.h"

// Where a Vulkan device's tables lie in its one block, after the device
// itself.
typedef struct mrhiVulkanLayout
{
    mrhiLayout layout;
    size_t pools;
    size_t blocks;
    size_t nodes;
    size_t buffers;
    size_t textures;
    size_t views;
    size_t samplers;
    size_t querySets;
    size_t shaders;
    size_t pipelines;
    size_t heaps;
    size_t pending;
    size_t pendingHandles;
    size_t constants;
    // The tables' free slot links, one after another.
    size_t slots;
    // The frame slots, their transients and readback ranges, and the
    // retiring objects.
    size_t frames;
    size_t transients;
    size_t readbacks;
    size_t frameViews;
    size_t keptViews;
    size_t viewBuckets;
    uint32_t keptViewCount;
    uint32_t viewLimit;
    // Each slot's command buffers, submits, batches and their submissions
    // and semaphores, and the frames' marks by pass.
    uint32_t partLimit;
    uint32_t batchLimit;
    size_t parts;
    size_t submits;
    size_t batches;
    size_t infos;
    size_t semaphores;
    size_t followed;
    size_t passBatches;
    size_t passLanes;
    uint32_t poolCount;
    size_t retire;
    uint32_t retireCount;
    // The swapchains, and room for one frame's surface images.
    size_t swapchains;
    size_t waits;
    size_t signals;
    size_t presentChains;
    size_t presentImages;
    size_t presentWaits;
    size_t presentResults;
    size_t presentSlots;
    size_t presentIds;
    size_t presentTimings;
    // The timed presents, of a device granted present timing.
    size_t timed;
    uint32_t blockCount;
    uint32_t nodeCount;
} mrhiVulkanLayout;

// The layout of a device of a def whose frames have the lanes given,
// after the head bytes of the device itself.
mrhiVulkanLayout mrhiVulkanLayoutOf(const mrhiDeviceDef* def, const mrhiVulkanFrames* lanes,
                                    size_t head);

#endif // MAUL_RHI_SRC_VULKAN_LAYOUT_H
