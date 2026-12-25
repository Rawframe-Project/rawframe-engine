// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Vulkan driver's guard of indirect dispatches (vulkan_guard.h). All
// of a pass's counts are copied between one barrier and the next, then
// all are checked, since a barrier between two dispatches would make the
// GPU finish the first before the second starts.

#include "vulkan_guard.h"

#include "invariant.h"
#include "vulkan_adapter.h"

#include <string.h>

// The bytes of one dispatch's counts.
#define COUNT_BYTES (3 * sizeof(uint32_t))

// A pass's commands from the first, and the pipeline set at each.
typedef struct Walk
{
    const mrhiVulkanRecording* recording;
    uint32_t chunk;
    uint32_t at;
    const mrhiVulkanPipeline* pipeline;
} Walk;

// The next indirect dispatch: NULL after the last.
static const mrhiCommand* Next(Walk* walk)
{
    const mrhiVulkanRecording* recording = walk->recording;
    while (walk->chunk != 0)
    {
        const mrhiCommandChunk* chunk = &recording->frame->chunks[walk->chunk - 1];
        while (walk->at < chunk->count)
        {
            const mrhiCommand* command = &chunk->commands[walk->at];
            walk->at += 1u + command->payload;
            if (command->type == mrhiCommandComputePipeline)
            {
                walk->pipeline = &recording->frames->pipelines->pipelines[command->b - 1];
            }
            // The core refuses a dispatch before its pass sets a pipeline.
            MRHI_ASSERT(command->type != mrhiCommandDispatchIndirect || walk->pipeline != nullptr);
            if (command->type == mrhiCommandDispatchIndirect && walk->pipeline != nullptr)
            {
                return command;
            }
        }
        walk->chunk = chunk->next;
        walk->at = 0;
    }
    return nullptr;
}

// Makes all that one stage wrote by an access seen by another's.
static void Depend(const mrhiVulkanRecording* recording, VkPipelineStageFlags2 srcStage,
                   VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                   VkAccessFlags2 dstAccess)
{
    const VkMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &barrier,
    };
    recording->frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
}

// Runs the kernel on the counts at a place in the guard buffer, for a
// dispatch of a pipeline.
static void Check(const mrhiVulkanRecording* recording, const mrhiVulkanPipeline* pipeline,
                  VkDeviceSize at)
{
    const mrhiVulkanFrames* frames = recording->frames;
    VkCommandBuffer commands = recording->slot->commands;
    uint8_t shape[sizeof(VkDeviceAddress) + 3 * sizeof(uint32_t)];
    VkDeviceAddress address = recording->slot->guardAddress + at;
    const uint32_t words[3] = {frames->workgroupsPerDimension, pipeline->flatIndices,
                               pipeline->invocations};
    memcpy(shape, &address, sizeof(address));
    memcpy(shape + sizeof(address), words, sizeof(words));
    frames->api->vkCmdPushConstants(commands, frames->guardLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                    sizeof(shape), shape);
    frames->api->vkCmdDispatch(commands, 1, 1, 1);
}

void mrhiVulkanGuardPass(mrhiVulkanRecording* recording)
{
    const uint64_t types = recording->pass->commandTypes;
    recording->guardedAt = recording->slot->guardUsed;
    if ((types & MRHI_COMMAND_BIT(mrhiCommandDispatchIndirect)) == 0)
    {
        return;
    }
    const Walk first = {.recording = recording, .chunk = recording->pass->firstChunk};
    VkDeviceSize bytes = 0;
    Walk walk = first;
    while (Next(&walk) != nullptr)
    {
        bytes += COUNT_BYTES;
    }
    const mrhiVulkanFrames* frames = recording->frames;
    mrhiVulkanSlot* slot = recording->slot;
    if (frames->guardBytes - slot->guardUsed < bytes)
    {
        recording->status = mrhi_errorCapacity;
        recording->budget = mrhi_diagnosticSubmitScratch;
        return;
    }
    slot->guardUsed += bytes;
    const mrhiVulkanDevice* api = frames->api;
    // The frame's barriers made the counts visible to indirect reads; the
    // copies read them after those.
    Depend(recording, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, 0, VK_PIPELINE_STAGE_2_COPY_BIT,
           VK_ACCESS_2_TRANSFER_READ_BIT);
    VkDeviceSize at = recording->guardedAt;
    walk = first;
    for (const mrhiCommand* command = Next(&walk); command != nullptr; command = Next(&walk))
    {
        const VkBufferCopy copy = {.srcOffset = command->c, .dstOffset = at, .size = COUNT_BYTES};
        api->vkCmdCopyBuffer(slot->commands, mrhiVulkanFrameBuffer(recording, command->a),
                             slot->guards, 1, &copy);
        at += COUNT_BYTES;
    }
    Depend(recording, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    api->vkCmdBindPipeline(slot->commands, VK_PIPELINE_BIND_POINT_COMPUTE, frames->guard);
    at = recording->guardedAt;
    walk = first;
    while (Next(&walk) != nullptr)
    {
        Check(recording, walk.pipeline, at);
        at += COUNT_BYTES;
    }
    Depend(recording, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
           VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
}

VkDeviceSize mrhiVulkanTakeGuarded(mrhiVulkanRecording* recording)
{
    VkDeviceSize at = recording->guardedAt;
    recording->guardedAt += COUNT_BYTES;
    return at;
}
