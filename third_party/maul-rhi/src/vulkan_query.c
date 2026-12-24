// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Queries on Vulkan (vulkan_query.h), pipeline statistics among them. A
// frame's recording marks the queries it writes, so that a resolve
// copies those, waiting for their results, and fills the rest with 0:
// Vulkan leaves a query that was never written unwritten in the buffer.

#include "vulkan_query.h"

#include "invariant.h"

#include <string.h>

static mrhiVulkanQuerySet* SetOf(const mrhiVulkanRecording* recording, uint64_t handle)
{
    MRHI_ASSERT(handle != 0 && handle <= recording->frames->objects->querySetSlots.capacity);
    return &recording->frames->objects->querySets[handle - 1];
}

static void Reset(const mrhiVulkanRecording* recording, uint64_t handle)
{
    mrhiVulkanQuerySet* set = SetOf(recording, handle);
    if (set->resetRecorded == recording->recorded)
    {
        return;
    }
    set->resetRecorded = recording->recorded;
    memset(set->written, 0, sizeof(set->written));
    recording->frames->api->vkCmdResetQueryPool(recording->slot->commands, set->pool, 0,
                                                set->count);
}

// Resets the statistics sets a pass begins queries of, which only its
// commands name.
static void ResetStatistics(const mrhiVulkanRecording* recording, const mrhiDriverPass* pass)
{
    const mrhiDriverFrame* frame = recording->frame;
    for (uint32_t chunk = pass->firstChunk; chunk != 0; chunk = frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            const mrhiCommand* command = &at->commands[i];
            if (command->type == mrhiCommandBeginStatisticsQuery)
            {
                Reset(recording, command->b);
            }
        }
    }
}

void mrhiVulkanResetQueries(const mrhiVulkanRecording* recording)
{
    const mrhiDriverFrame* frame = recording->frame;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        if (pass->timestampSet != 0)
        {
            Reset(recording, pass->timestampSet);
        }
        if (pass->occlusionSet != 0)
        {
            Reset(recording, pass->occlusionSet);
        }
        // Looking through every command of a frame takes long, so not where
        // no set of the kind exists.
        if (recording->frames->objects->statisticsSets != 0)
        {
            ResetStatistics(recording, pass);
        }
    }
}

static void Mark(mrhiVulkanQuerySet* set, uint32_t query)
{
    set->written[query / 64] |= UINT64_C(1) << (query % 64);
}

// Whether the recording has written a query: none of a set it did not
// reset, whose marks are an earlier recording's.
MRHI_NODISCARD static bool IsWritten(const mrhiVulkanRecording* recording,
                                     const mrhiVulkanQuerySet* set, uint32_t query)
{
    return set->resetRecorded == recording->recorded &&
           (set->written[query / 64] >> (query % 64) & 1u) != 0;
}

void mrhiVulkanPassTimestamp(const mrhiVulkanRecording* recording, bool end)
{
    const mrhiDriverPass* pass = recording->pass;
    uint32_t query = end ? pass->timestampEnd : pass->timestampBegin;
    if (pass->timestampSet == 0 || query == MRHI_NO_QUERY)
    {
        return;
    }
    mrhiVulkanQuerySet* set = SetOf(recording, pass->timestampSet);
    Mark(set, query);
    VkPipelineStageFlags2 stage =
        end ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
    recording->frames->api->vkCmdWriteTimestamp2(recording->slot->commands, stage, set->pool,
                                                 query);
}

// Zeros the geometry and tessellation counters of a run of copied
// pipeline statistics, after the copy: the library's pipelines run no
// such stage and the contract gives 0, but a driver may count one (an
// AMD Radeon integrated GPU counts a geometry invocation per draw). The
// counters are Vulkan's, in the order of their flag bits.
static void ZeroUnranStages(const mrhiVulkanRecording* recording, VkBuffer buffer,
                            VkDeviceSize offset, uint32_t run, VkDeviceSize stride)
{
    const mrhiVulkanDevice* api = recording->frames->api;
    VkCommandBuffer commands = recording->slot->commands;
    const VkBufferMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = buffer,
        .offset = offset,
        .size = run * stride,
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &barrier,
    };
    api->vkCmdPipelineBarrier2(commands, &dependency);
    // Geometry invocations and primitives, then tessellation control
    // patches and evaluation invocations: two pairs of 64-bit counters.
    static const VkDeviceSize kPairs[2] = {3 * sizeof(uint64_t), 8 * sizeof(uint64_t)};
    for (uint32_t query = 0; query < run; ++query)
    {
        for (uint32_t pair = 0; pair < 2; ++pair)
        {
            api->vkCmdFillBuffer(commands, buffer, offset + query * stride + kPairs[pair],
                                 2 * sizeof(uint64_t), 0);
        }
    }
}

// Copies the queries the frame wrote and fills the others with 0, in
// runs of either.
static void Resolve(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    const mrhiVulkanDevice* api = recording->frames->api;
    VkCommandBuffer commands = recording->slot->commands;
    const mrhiVulkanQuerySet* set = SetOf(recording, command->b);
    VkBuffer buffer = mrhiVulkanFrameBuffer(recording, (uint32_t)command->a);
    uint32_t first = (uint32_t)command->c;
    uint32_t count = (uint32_t)(command->c >> 32);
    VkDeviceSize stride = mrhiQueryBytes(set->kind);
    mrhiVulkanOrderBytes(recording, (uint32_t)command->a, command->d, count * stride);
    uint32_t i = 0;
    while (i < count)
    {
        bool written = IsWritten(recording, set, first + i);
        uint32_t run = 1;
        while (i + run < count && IsWritten(recording, set, first + i + run) == written)
        {
            ++run;
        }
        VkDeviceSize offset = command->d + i * stride;
        if (written)
        {
            api->vkCmdCopyQueryPoolResults(commands, set->pool, first + i, run, buffer, offset,
                                           stride,
                                           VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
            if (set->kind == mrhi_queryPipelineStatistics)
            {
                ZeroUnranStages(recording, buffer, offset, run, stride);
            }
        }
        else
        {
            api->vkCmdFillBuffer(commands, buffer, offset, run * stride, 0);
        }
        i += run;
    }
}

void mrhiVulkanQuery(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    const mrhiVulkanDevice* api = recording->frames->api;
    VkCommandBuffer commands = recording->slot->commands;
    switch (command->type)
    {
    case mrhiCommandBeginOcclusionQuery:
    {
        mrhiVulkanQuerySet* set = SetOf(recording, command->b);
        Mark(set, (uint32_t)command->a);
        recording->openQuery = (uint32_t)command->a;
        api->vkCmdBeginQuery(commands, set->pool, recording->openQuery, 0);
        break;
    }
    case mrhiCommandEndOcclusionQuery:
        api->vkCmdEndQuery(commands, SetOf(recording, recording->pass->occlusionSet)->pool,
                           recording->openQuery);
        break;
    case mrhiCommandBeginStatisticsQuery:
    {
        mrhiVulkanQuerySet* set = SetOf(recording, command->b);
        Mark(set, (uint32_t)command->a);
        api->vkCmdBeginQuery(commands, set->pool, (uint32_t)command->a, 0);
        break;
    }
    case mrhiCommandEndStatisticsQuery:
        api->vkCmdEndQuery(commands, SetOf(recording, command->b)->pool, (uint32_t)command->a);
        break;
    default:
        Resolve(recording, command);
        break;
    }
}
