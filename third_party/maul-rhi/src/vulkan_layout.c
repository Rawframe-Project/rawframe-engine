// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Where a Vulkan device's tables lie in its one block (vulkan_layout.h).

#include "vulkan_layout.h"

#include "tlsf.h"
#include "vulkan_heap.h"
#include "vulkan_memory.h"
#include "vulkan_object.h"
#include "vulkan_pipeline.h"
#include "vulkan_swapchain.h"
#include "vulkan_timing.h"

#include <stdalign.h>

// Adds each slot's command buffers, submits, batches and their
// submissions and semaphores, and the frames' marks by pass, for the
// frames' lanes.
static void LayoutBatches(mrhiVulkanLayout* at, const mrhiDeviceBudgets* limits, uint32_t slots,
                          const mrhiVulkanFrames* lanes)
{
    mrhiLayout* layout = &at->layout;
    // With one lane a frame is one batch; with more, a pass opens one at
    // most, beside the frame's first and last. A batch takes a command
    // buffer of its lane's pool, and each native pass one more of the
    // graphics lane's, and the program's.
    // The counts a slot keeps in 32 bits, its submissions' with them.
    at->batchLimit = lanes->laned ? mrhiLayoutPlus32(layout, limits->framePasses, 2) : 1;
    at->partLimit = mrhiLayoutPlus32(layout, at->batchLimit, MRHI_MAX_NATIVE_PASSES);
    uint32_t submitLimit = mrhiLayoutPlus32(layout, at->partLimit, MRHI_MAX_NATIVE_PASSES);
    at->poolCount = lanes->poolCount;
    size_t parts = mrhiLayoutTimes(layout, slots, at->partLimit);
    at->parts = mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, parts, lanes->poolCount),
                              sizeof(VkCommandBuffer), alignof(VkCommandBuffer));
    at->submits =
        mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, slots, submitLimit),
                      sizeof(VkCommandBufferSubmitInfo), alignof(VkCommandBufferSubmitInfo));
    size_t batches = mrhiLayoutTimes(layout, slots, at->batchLimit);
    at->batches = mrhiLayoutAdd(layout, batches, sizeof(mrhiVulkanBatch), alignof(mrhiVulkanBatch));
    at->infos = mrhiLayoutAdd(layout, batches, sizeof(VkSubmitInfo2), alignof(VkSubmitInfo2));
    at->semaphores = mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, batches, MRHI_VULKAN_LANES + 1),
                                   sizeof(VkSemaphoreSubmitInfo), alignof(VkSemaphoreSubmitInfo));
    size_t passes = mrhiLayoutPlus(layout, limits->framePasses, 1);
    at->followed = mrhiLayoutAdd(layout, passes, sizeof(bool), alignof(bool));
    at->passBatches = mrhiLayoutAdd(layout, passes, sizeof(uint32_t), alignof(uint32_t));
    at->passLanes = mrhiLayoutAdd(layout, passes, sizeof(uint32_t), alignof(uint32_t));
}

// The views a slot's frame makes for itself, and those kept.
static void LayoutViews(mrhiVulkanLayout* at, const mrhiDeviceBudgets* limits, uint32_t slots)
{
    mrhiLayout* layout = &at->layout;
    // A texture binding takes a record at least, and a pass's targets
    // and resolves a view each.
    at->viewLimit = mrhiLayoutPlus32(
        layout, limits->frameCommandBytes / (uint32_t)sizeof(mrhiCommand),
        mrhiLayoutTimes32(layout, limits->framePasses, 2u * MRHI_MAX_COLOR_TARGETS + 1u));
    at->frameViews = mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, slots, at->viewLimit),
                                   sizeof(VkImageView), alignof(VkImageView));
    // Room to keep one for each texture the program may have, half of the
    // table's, and each resource of a frame.
    at->keptViewCount = mrhiLayoutPlus32(layout, limits->textures / 2, limits->frameResources);
    at->keptViews =
        mrhiLayoutAdd(layout, at->keptViewCount, sizeof(mrhiVulkanView), alignof(mrhiVulkanView));
    at->viewBuckets =
        mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, 2, mrhiVulkanViewBuckets(at->keptViewCount)),
                      sizeof(uint32_t), alignof(uint32_t));
}

mrhiVulkanLayout mrhiVulkanLayoutOf(const mrhiDeviceDef* def, const mrhiVulkanFrames* lanes,
                                    size_t head)
{
    const mrhiDeviceBudgets* limits = &def->budgets;
    uint32_t slots = def->limits.framesInFlight;
    mrhiVulkanLayout at = {.layout = {.size = head}};
    mrhiLayout* layout = &at.layout;
    mrhiVulkanMemoryCounts(layout, (uint64_t)limits->buffers + limits->textures, &at.blockCount,
                           &at.nodeCount);
    at.pools = mrhiLayoutAdd(layout, 2 * VK_MAX_MEMORY_TYPES, sizeof(mrhiVulkanPool),
                             alignof(mrhiVulkanPool));
    at.blocks =
        mrhiLayoutAdd(layout, at.blockCount, sizeof(mrhiVulkanBlock), alignof(mrhiVulkanBlock));
    at.nodes = mrhiLayoutAdd(layout, at.nodeCount, sizeof(mrhiTlsfNode), alignof(mrhiTlsfNode));
    at.buffers =
        mrhiLayoutAdd(layout, limits->buffers, sizeof(mrhiVulkanBuffer), alignof(mrhiVulkanBuffer));
    at.textures = mrhiLayoutAdd(layout, limits->textures, sizeof(mrhiVulkanTexture),
                                alignof(mrhiVulkanTexture));
    at.views = mrhiLayoutAdd(layout, limits->views, sizeof(mrhiVulkanObjectView),
                             alignof(mrhiVulkanObjectView));
    at.samplers = mrhiLayoutAdd(layout, limits->samplers, sizeof(VkSampler), alignof(VkSampler));
    at.querySets = mrhiLayoutAdd(layout, limits->querySets, sizeof(mrhiVulkanQuerySet),
                                 alignof(mrhiVulkanQuerySet));
    at.shaders =
        mrhiLayoutAdd(layout, limits->shaders, sizeof(VkShaderModule), alignof(VkShaderModule));
    at.pipelines = mrhiLayoutAdd(layout, limits->pipelines, sizeof(mrhiVulkanPipeline),
                                 alignof(mrhiVulkanPipeline));
    at.heaps =
        mrhiLayoutAdd(layout, limits->heaps, sizeof(mrhiVulkanHeap), alignof(mrhiVulkanHeap));
    at.pending =
        mrhiLayoutAdd(layout, limits->pipelines, sizeof(mrhiDriverEvent), alignof(mrhiDriverEvent));
    at.pendingHandles =
        mrhiLayoutAdd(layout, limits->pipelines, sizeof(uint64_t), alignof(uint64_t));
    at.constants = mrhiLayoutAdd(layout, MRHI_VULKAN_CONSTANTS, sizeof(mrhiVulkanConstant),
                                 alignof(mrhiVulkanConstant));
    uint64_t links = (uint64_t)limits->buffers + limits->textures + limits->views +
                     limits->samplers + limits->querySets + limits->shaders + limits->pipelines;
    at.slots = mrhiLayoutAdd(layout, mrhiLayoutPlus(layout, links, limits->heaps), sizeof(uint32_t),
                             alignof(uint32_t));
    at.frames = mrhiLayoutAdd(layout, slots, sizeof(mrhiVulkanSlot), alignof(mrhiVulkanSlot));
    // Each slot's used and kept transients.
    at.transients = mrhiLayoutAdd(
        layout, mrhiLayoutTimes(layout, mrhiLayoutTimes(layout, slots, 2), limits->frameResources),
        sizeof(mrhiVulkanTransient), alignof(mrhiVulkanTransient));
    LayoutViews(&at, limits, slots);
    at.readbacks = mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, slots, limits->readbacks),
                                 sizeof(mrhiVulkanRange), alignof(mrhiVulkanRange));
    LayoutBatches(&at, limits, slots, lanes);
    uint64_t retirees = (uint64_t)limits->buffers + limits->textures + limits->views +
                        limits->samplers + limits->querySets + limits->pipelines;
    at.retireCount = mrhiLayoutPlus32(layout, retirees, limits->heaps);
    at.retire =
        mrhiLayoutAdd(layout, at.retireCount, sizeof(mrhiVulkanRetire), alignof(mrhiVulkanRetire));
    uint32_t surfaces = limits->surfaces;
    at.swapchains =
        mrhiLayoutAdd(layout, surfaces, sizeof(mrhiVulkanSwapchain), alignof(mrhiVulkanSwapchain));
    // The frame's serial and each surface's semaphore, and with shared
    // textures a wait and a signal of each of the frame's resources.
    uint32_t shared = def->features.sharedTextures ? limits->frameResources : 0;
    size_t submissions = mrhiLayoutPlus(layout, mrhiLayoutPlus(layout, surfaces, 1), shared);
    at.waits = mrhiLayoutAdd(layout, submissions, sizeof(VkSemaphoreSubmitInfo),
                             alignof(VkSemaphoreSubmitInfo));
    at.signals = mrhiLayoutAdd(layout, submissions, sizeof(VkSemaphoreSubmitInfo),
                               alignof(VkSemaphoreSubmitInfo));
    at.presentChains =
        mrhiLayoutAdd(layout, surfaces, sizeof(VkSwapchainKHR), alignof(VkSwapchainKHR));
    at.presentImages = mrhiLayoutAdd(layout, surfaces, sizeof(uint32_t), alignof(uint32_t));
    at.presentWaits = mrhiLayoutAdd(layout, surfaces, sizeof(VkSemaphore), alignof(VkSemaphore));
    at.presentResults = mrhiLayoutAdd(layout, surfaces, sizeof(VkResult), alignof(VkResult));
    at.presentSlots = mrhiLayoutAdd(layout, surfaces, sizeof(uint32_t), alignof(uint32_t));
    at.presentIds = mrhiLayoutAdd(layout, surfaces, sizeof(uint64_t), alignof(uint64_t));
    at.presentTimings = mrhiLayoutAdd(layout, surfaces, sizeof(VkPresentTimingInfoEXT),
                                      alignof(VkPresentTimingInfoEXT));
    uint32_t timed = def->features.presentTiming ? limits->presentTimings : 0;
    at.timed = mrhiLayoutAdd(layout, timed, sizeof(mrhiVulkanTimed), alignof(mrhiVulkanTimed));
    return at;
}
