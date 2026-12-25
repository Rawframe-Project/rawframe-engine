// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A frame's lanes and batches on Vulkan (vulkan_lanes.h). Batches are
// submitted in the order they open, which is the frame's order of their
// first passes, and a batch waits only for passes earlier in the frame,
// whose batches have closed by then: every wait names a value whose
// signal is submitted before it.

#include "vulkan_lanes.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "vulkan_query.h"

#include <string.h>

// Notes a failure of the device, the first only.
static void Note(mrhiVulkanRecording* recording, VkResult result)
{
    if (recording->result == VK_SUCCESS && result != VK_SUCCESS)
    {
        recording->result = result;
        // A command buffer it cannot begin or end is out of the command
        // lists budget, unless the frame failed already for another.
        recording->budget =
            recording->budget != 0 ? recording->budget : mrhi_diagnosticSubmitCommandLists;
    }
}

// Begins a lane's next part and makes it the command buffer recording.
static VkResult BeginPart(mrhiVulkanRecording* recording, uint32_t lane)
{
    mrhiVulkanSlot* slot = recording->slot;
    // A batch takes a part of its lane's pool, and each native pass one
    // more.
    uint32_t pool = recording->frames->lanePools[lane];
    MRHI_ASSERT(slot->partsUsed[pool] < recording->frames->partLimit);
    VkCommandBuffer commands = slot->parts[pool][slot->partsUsed[pool]++];
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    recording->laneCommands[lane] = commands;
    slot->commands = commands;
    return recording->frames->api->vkBeginCommandBuffer(commands, &begin);
}

// Ends a lane's part and adds it, then a command buffer of the program's
// (none when NULL), to the lane's batch.
static VkResult EndPart(mrhiVulkanRecording* recording, uint32_t lane, void* native)
{
    VkCommandBuffer commands = recording->laneCommands[lane];
    VkResult result = recording->frames->api->vkEndCommandBuffer(commands);
    VkCommandBufferSubmitInfo* submits = recording->laneSubmits[lane];
    uint32_t* count = &recording->laneSubmitCount[lane];
    MRHI_ASSERT(*count + (native != nullptr ? 2u : 1u) <= MRHI_VULKAN_BATCH_SUBMITS);
    submits[(*count)++] = (VkCommandBufferSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = commands,
    };
    if (native != nullptr)
    {
        submits[(*count)++] = (VkCommandBufferSubmitInfo){
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .commandBuffer = (VkCommandBuffer)native,
        };
    }
    return result;
}

// Orders a lane's first batch of a frame after the lane's own earlier
// work, beside the wait for the frame's first batch. That wait already
// orders it, through the graphics lane, which waited for this lane at
// the frame before's end; but the chain runs through two other
// submissions, which synchronization validation does not follow back to
// the lane's own commands. The lane has finished by then, so the barrier
// costs nothing.
static void FollowOwn(const mrhiVulkanRecording* recording)
{
    const VkMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &barrier,
    };
    recording->frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
}

// Whether a frame's first barrier of a resource begins it undefined: a
// shared texture's first frame, whose image holds nothing to acquire.
MRHI_NODISCARD static bool IsFresh(const mrhiDriverFrame* frame, uint32_t index1)
{
    for (size_t b = 0; b < frame->barrierCount; ++b)
    {
        if (frame->barriers[b].resource.index1 == index1)
        {
            return frame->barriers[b].before == mrhi_stateUndefined;
        }
    }
    return false;
}

// The most shared textures one barrier call moves.
#define HANDED 16

// Moves the frame's shared textures, resting sampled, between
// VK_QUEUE_FAMILY_EXTERNAL and the graphics family, which alone holds
// them (vulkan_shared.h), in the batch recording: acquires at the
// frame's start, all of it beside a texture's first frame, and releases
// at its end.
static void HandShared(const mrhiVulkanRecording* recording, bool release)
{
    const mrhiVulkanFrames* frames = recording->frames;
    const mrhiDriverFrame* frame = recording->frame;
    uint32_t own = frames->sharing->families[0];
    VkImageMemoryBarrier2 barriers[HANDED];
    VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pImageMemoryBarriers = barriers,
    };
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        const mrhiVulkanTexture* texture = resource->kind == mrhiDriverDeviceTexture
                                               ? &frames->objects->textures[resource->handle - 1]
                                               : nullptr;
        if (texture == nullptr || texture->timeline == VK_NULL_HANDLE ||
            (!release && IsFresh(frame, i + 1)))
        {
            continue;
        }
        barriers[dependency.imageMemoryBarrierCount++] = (VkImageMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask =
                release ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_2_NONE,
            .srcAccessMask = release ? VK_ACCESS_2_MEMORY_WRITE_BIT : VK_ACCESS_2_NONE,
            .dstStageMask =
                release ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .dstAccessMask = release ? VK_ACCESS_2_NONE
                                     : VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = release ? own : VK_QUEUE_FAMILY_EXTERNAL,
            .dstQueueFamilyIndex = release ? VK_QUEUE_FAMILY_EXTERNAL : own,
            .image = texture->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        };
        if (dependency.imageMemoryBarrierCount == HANDED)
        {
            frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
            dependency.imageMemoryBarrierCount = 0;
        }
    }
    if (dependency.imageMemoryBarrierCount > 0)
    {
        frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
    }
}

// Opens a batch on a lane that waits for the other lanes' given values.
static void Open(mrhiVulkanRecording* recording, uint32_t lane, const uint64_t* waits)
{
    mrhiVulkanSlot* slot = recording->slot;
    // A pass opens one batch at most, beside the frame's first and last.
    MRHI_ASSERT(slot->batchCount < recording->frames->batchLimit);
    mrhiVulkanBatch* batch = &slot->batches[slot->batchCount++];
    *batch = (mrhiVulkanBatch){.lane = lane};
    for (uint32_t l = 0; l < MRHI_VULKAN_LANES; ++l)
    {
        batch->waits[l] = l == lane ? 0 : waits[l];
        recording->laneWaited[lane][l] =
            batch->waits[l] != 0 ? batch->waits[l] : recording->laneWaited[lane][l];
    }
    bool first = !recording->laneStarted[lane];
    recording->laneBatch[lane] = slot->batchCount;
    recording->laneSubmitCount[lane] = 0;
    recording->laneStarted[lane] = true;
    if (recording->result == VK_SUCCESS)
    {
        Note(recording, BeginPart(recording, lane));
    }
    if (first && lane != 0 && recording->result == VK_SUCCESS)
    {
        FollowOwn(recording);
    }
}

// Closes a lane's open batch, if any: its command buffers join the
// slot's, and when the frame uses more than one lane it signals the
// lane's next value.
// After the device failed nothing is ended, as a part may not have begun,
// and the frame is not submitted.
static void Close(mrhiVulkanRecording* recording, uint32_t lane)
{
    if (recording->laneBatch[lane] == 0 || recording->result != VK_SUCCESS)
    {
        return;
    }
    Note(recording, EndPart(recording, lane, nullptr));
    mrhiVulkanSlot* slot = recording->slot;
    mrhiVulkanBatch* batch = &slot->batches[recording->laneBatch[lane] - 1];
    batch->firstSubmit = slot->submitCount;
    batch->submitCount = recording->laneSubmitCount[lane];
    for (uint32_t i = 0; i < batch->submitCount; ++i)
    {
        slot->submits[slot->submitCount++] = recording->laneSubmits[lane][i];
    }
    if (recording->several)
    {
        batch->signal = ++recording->frames->laneValues[lane];
        recording->laneLast[lane] = batch->signal;
    }
    recording->laneBatch[lane] = 0;
}

// Whether a frame resource is a texture of a depth or stencil format, or
// one only the graphics family's queue holds: a surface image, a texture
// adopted from the program, or a shared texture. Queues without graphics
// copy no depth or stencil aspect.
MRHI_NODISCARD static bool NeedsGraphics(const mrhiVulkanRecording* recording, uint32_t index1)
{
    const mrhiDriverResource* resource = &recording->frame->resources[index1 - 1];
    switch (resource->kind)
    {
    case mrhiDriverSurfaceImage:
        return true;
    case mrhiDriverDeviceTexture:
        const mrhiVulkanTexture* texture =
            &recording->frames->objects->textures[resource->handle - 1];
        if (texture->adopted || texture->timeline != VK_NULL_HANDLE)
        {
            return true;
        }
        [[fallthrough]];
    case mrhiDriverTransientTexture:
        return mrhiFormatHasDepth(resource->texture->format) ||
               mrhiFormatHasStencil(resource->texture->format);
    default:
        return false;
    }
}

// What a pass needs of the queue it runs on: everything for a native
// pass, whose command buffer is of the graphics family, and for one that
// uses a texture NeedsGraphics names; compute for one that clears a
// texture (vkCmdClearColorImage), or copies between a buffer and a
// texture at a buffer offset a transfer queue does not take, one not a
// multiple of 4; copies otherwise.
static mrhiVulkanTakes NeedOf(const mrhiVulkanRecording* recording, const mrhiDriverPass* pass)
{
    if (pass->native)
    {
        return mrhiVulkanTakesGraphics;
    }
    for (uint32_t i = 0; i < pass->accessCount; ++i)
    {
        if (NeedsGraphics(recording, pass->accesses[i].resource))
        {
            return mrhiVulkanTakesGraphics;
        }
    }
    const mrhiDriverFrame* frame = recording->frame;
    if ((pass->commandTypes & MRHI_COMMAND_BIT(mrhiCommandClearTexture)) != 0)
    {
        return mrhiVulkanTakesCompute;
    }
    const uint64_t sides = MRHI_COMMAND_BIT(mrhiCommandCopyBufferToTexture) |
                           MRHI_COMMAND_BIT(mrhiCommandCopyTextureToBuffer);
    if ((pass->commandTypes & sides) == 0)
    {
        return mrhiVulkanTakesTransfer;
    }
    for (uint32_t chunk = pass->firstChunk; chunk != 0; chunk = frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            const mrhiCommand* command = &at->commands[i];
            mrhiCommandBufferSide side = {0};
            if (command->type == mrhiCommandCopyBufferToTexture ||
                command->type == mrhiCommandCopyTextureToBuffer)
            {
                bool first = command->type == mrhiCommandCopyBufferToTexture;
                memcpy(&side, &command[first ? 1 : 2], sizeof(side));
            }
            if (side.offset % 4 != 0)
            {
                return mrhiVulkanTakesCompute;
            }
        }
    }
    return mrhiVulkanTakesTransfer;
}

// The lane a pass runs on: its class's, or where that lane's queue does
// not take the pass, the async compute lane's or the graphics lane.
static uint32_t LaneOf(const mrhiVulkanRecording* recording, const mrhiDriverPass* pass)
{
    const mrhiVulkanFrames* frames = recording->frames;
    uint32_t lane = frames->classLanes[pass->passClass];
    if (lane == 0)
    {
        return 0;
    }
    mrhiVulkanTakes need = NeedOf(recording, pass);
    if (frames->takes[lane] >= need)
    {
        return lane;
    }
    uint32_t compute = frames->classLanes[mrhi_passAsyncCompute];
    return frames->takes[compute] >= need ? compute : 0;
}

// The pass a pass follows on another lane, by class and then the pass
// of its own class before it: none (0) where it is on the pass's lane.
// A class keeps its order so even where its passes run on two lanes.
static uint32_t FollowedOn(const mrhiVulkanRecording* recording, const mrhiDriverPass* pass,
                           uint32_t c, const uint32_t* lastOf)
{
    const mrhiVulkanFrames* frames = recording->frames;
    uint32_t followed = c < MRHI_PASS_CLASSES ? pass->waitFor[c].index1 : lastOf[pass->passClass];
    return followed != 0 && frames->passLanes[followed] != frames->passLanes[pass->id.index1]
               ? followed
               : 0;
}

void mrhiVulkanBeginLanes(mrhiVulkanRecording* recording)
{
    mrhiVulkanFrames* frames = recording->frames;
    const mrhiDriverFrame* frame = recording->frame;
    recording->several = MRHI_VULKAN_SPLIT;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        frames->followed[pass->id.index1] = false;
        frames->passLanes[pass->id.index1] = LaneOf(recording, pass);
        recording->several = recording->several || frames->passLanes[pass->id.index1] != 0;
    }
    // Of the passes a pass follows on another lane, only the latest is
    // waited for, and only if the pass's lane has not waited for it or a
    // later one: a pass's index rises in the frame's order.
    uint32_t lastOf[MRHI_PASS_CLASSES] = {0};
    uint32_t met[MRHI_VULKAN_LANES][MRHI_VULKAN_LANES] = {0};
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        MRHI_ASSERT(p == 0 || frame->passes[p - 1].id.index1 < pass->id.index1);
        uint32_t lane = frames->passLanes[pass->id.index1];
        for (uint32_t other = 0; other < MRHI_VULKAN_LANES; ++other)
        {
            uint32_t latest = 0;
            for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
            {
                uint32_t followed = FollowedOn(recording, pass, c, lastOf);
                latest =
                    followed > latest && frames->passLanes[followed] == other ? followed : latest;
            }
            if (latest > met[lane][other])
            {
                met[lane][other] = latest;
                frames->followed[latest] = true;
            }
        }
        lastOf[pass->passClass] = pass->id.index1;
    }
    const uint64_t none[MRHI_VULKAN_LANES] = {0};
    Open(recording, 0, none);
    // A part that failed to begin records nothing.
    if (recording->result != VK_SUCCESS)
    {
        return;
    }
    mrhiVulkanResetQueries(recording);
    HandShared(recording, false);
    // With more than one lane the resets and the acquires are a batch
    // every lane waits for.
    if (recording->several)
    {
        Close(recording, 0);
    }
}

// Leaves out of a lane's waits those its batches of the frame have waited
// for: whether one is left.
MRHI_NODISCARD static bool LeaveNew(const mrhiVulkanRecording* recording, uint32_t lane,
                                    uint64_t* waits)
{
    bool left = false;
    for (uint32_t other = 0; other < MRHI_VULKAN_LANES; ++other)
    {
        waits[other] =
            other != lane && waits[other] > recording->laneWaited[lane][other] ? waits[other] : 0;
        left = left || waits[other] != 0;
    }
    return left;
}

void mrhiVulkanEnterPass(mrhiVulkanRecording* recording)
{
    mrhiVulkanFrames* frames = recording->frames;
    mrhiVulkanSlot* slot = recording->slot;
    const mrhiDriverPass* pass = recording->pass;
    uint32_t lane = frames->passLanes[pass->id.index1];
    uint64_t waits[MRHI_VULKAN_LANES] = {0};
    for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
    {
        uint32_t followed = FollowedOn(recording, pass, c, recording->lastOf);
        if (followed == 0)
        {
            continue;
        }
        // The latest pass of a lane that is waited for has ended its batch,
        // so those before it have too.
        uint32_t other = frames->passLanes[followed];
        const mrhiVulkanBatch* batch = &slot->batches[frames->passBatches[followed] - 1];
        MRHI_ASSERT(batch->signal != 0);
        waits[other] = batch->signal > waits[other] ? batch->signal : waits[other];
    }
    recording->lastOf[pass->passClass] = pass->id.index1;
    if (!recording->laneStarted[lane])
    {
        waits[0] = slot->batches[0].signal > waits[0] ? slot->batches[0].signal : waits[0];
    }
    if (LeaveNew(recording, lane, waits))
    {
        Close(recording, lane);
    }
    if (recording->laneBatch[lane] == 0)
    {
        Open(recording, lane, waits);
    }
    frames->passBatches[pass->id.index1] = recording->laneBatch[lane];
    slot->commands = recording->laneCommands[lane];
    recording->lane = lane;
}

void mrhiVulkanLeavePass(mrhiVulkanRecording* recording)
{
    uint32_t index1 = recording->pass->id.index1;
    if (recording->frames->followed[index1])
    {
        Close(recording, recording->frames->passLanes[index1]);
    }
}

void mrhiVulkanEndLanes(mrhiVulkanRecording* recording)
{
    recording->lane = 0;
    if (!recording->several)
    {
        recording->slot->commands = recording->laneCommands[0];
        return;
    }
    uint64_t waits[MRHI_VULKAN_LANES] = {0};
    for (uint32_t l = 1; l < MRHI_VULKAN_LANES; ++l)
    {
        Close(recording, l);
        waits[l] = recording->laneLast[l];
    }
    // The graphics lane's open batch ends only for a wait it has not had.
    if (LeaveNew(recording, 0, waits))
    {
        Close(recording, 0);
    }
    if (recording->laneBatch[0] == 0)
    {
        Open(recording, 0, waits);
    }
    recording->slot->commands = recording->laneCommands[0];
}

void mrhiVulkanCloseLanes(mrhiVulkanRecording* recording)
{
    HandShared(recording, true);
    Close(recording, 0);
}

bool mrhiVulkanNextPart(mrhiVulkanRecording* recording, void* native)
{
    uint32_t lane = recording->frames->passLanes[recording->pass->id.index1];
    Note(recording, EndPart(recording, lane, native));
    if (recording->result == VK_SUCCESS)
    {
        Note(recording, BeginPart(recording, lane));
    }
    return recording->result == VK_SUCCESS;
}
