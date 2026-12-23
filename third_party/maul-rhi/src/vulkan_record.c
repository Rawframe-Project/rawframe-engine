// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Records a submitted frame on Vulkan (vulkan_frame.h): the core's
// barriers, each state standing for a stage, an access and a layout,
// then each kept pass's commands: pipelines, binding tables, the root
// block, dynamic state, draws and dispatches in passes (vulkan_pass.c),
// queries (vulkan_query.c), copies, uploads and readbacks, and each
// pass's label and debug groups and markers (vulkan_label.c).

#include "capabilities_core.h"
#include "invariant.h"
#include "vulkan_adapter.h"
#include "vulkan_heap.h"
#include "vulkan_label.h"
#include "vulkan_lanes.h"
#include "vulkan_pass.h"
#include "vulkan_query.h"

#include "maul-rhi/encoder.h"

#include <string.h>

// The barriers one vkCmdPipelineBarrier2 takes at most.
#define BATCH 32

// Every shader stage a state may name.
#define SHADERS                                                                                    \
    (VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |             \
     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)

// What a resource state is to Vulkan.
typedef struct Use
{
    VkPipelineStageFlags2 stages;
    VkAccessFlags2 access;
    VkImageLayout layout;
} Use;

static const Use s_uses[] = {
    [mrhi_stateUndefined] = {VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_UNDEFINED},
    [mrhi_stateSampled] = {SHADERS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
    [mrhi_stateUniform] = {SHADERS, VK_ACCESS_2_UNIFORM_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED},
    [mrhi_stateVertex] = {VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT,
                          VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED},
    [mrhi_stateIndex] = {VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, VK_ACCESS_2_INDEX_READ_BIT,
                         VK_IMAGE_LAYOUT_UNDEFINED},
    [mrhi_stateIndirect] = {VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED},
    [mrhi_stateStorageRead] = {SHADERS, VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                               VK_IMAGE_LAYOUT_GENERAL},
    [mrhi_stateStorageWrite] = {SHADERS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                VK_IMAGE_LAYOUT_GENERAL},
    [mrhi_stateStorageReadWrite] = {SHADERS,
                                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    VK_IMAGE_LAYOUT_GENERAL},
    [mrhi_stateCopySource] = {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
    // Copies and clears write a copy destination.
    [mrhi_stateCopyDestination] = {VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                   VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL},
    [mrhi_stateColorTarget] = {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
    [mrhi_stateResolve] = {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
    [mrhi_stateDepthTarget] = {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                               VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL},
    [mrhi_stateDepthRead] = {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                 VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | SHADERS,
                             VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                             VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
    [mrhi_stateQueryResolve] = {VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED},
    // The present semaphore is signalled after all commands, which orders
    // the transition to presenting before it.
    [mrhi_statePresent] = {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                           VK_IMAGE_LAYOUT_PRESENT_SRC_KHR},
    // A sealed texture is sampled by every shader stage.
    [mrhi_stateSealed] = {SHADERS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
};

static_assert(sizeof s_uses / sizeof s_uses[0] == mrhi_stateSealed + 1, "a use per state");

// A sealed buffer is read every way a buffer is read.
static const Use s_sealedBuffer = {
    SHADERS | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT |
        VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
    VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
        VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
        VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
    VK_IMAGE_LAYOUT_UNDEFINED,
};

// What a state is to Vulkan for a buffer.
static const Use* BufferUse(mrhiResourceState state)
{
    return state == mrhi_stateSealed ? &s_sealedBuffer : &s_uses[state];
}

// The barriers gathered for one vkCmdPipelineBarrier2.
typedef struct Batch
{
    VkImageMemoryBarrier2 images[BATCH];
    VkBufferMemoryBarrier2 buffers[BATCH];
    uint32_t imageCount;
    uint32_t bufferCount;
} Batch;

static void Flush(const mrhiVulkanRecording* recording, Batch* batch)
{
    if (batch->imageCount + batch->bufferCount == 0)
    {
        return;
    }
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .bufferMemoryBarrierCount = batch->bufferCount,
        .pBufferMemoryBarriers = batch->buffers,
        .imageMemoryBarrierCount = batch->imageCount,
        .pImageMemoryBarriers = batch->images,
    };
    recording->frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
    batch->imageCount = 0;
    batch->bufferCount = 0;
}

// Ends a frame that copied into the readback ring with its copies' writes
// made visible to the host, which a wait for the frame's timeline value
// alone does not do, and ordered before every later copy, which may reuse
// the ring's bytes in a frame that waits for nothing of this one.
static void ReleaseReadbacks(const mrhiVulkanRecording* recording)
{
    if (recording->slot->readbackCount == 0)
    {
        return;
    }
    const VkMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &barrier,
    };
    recording->frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
}

MRHI_NODISCARD static bool IsTexture(const mrhiDriverFrame* frame, uint32_t index1)
{
    MRHI_ASSERT(index1 != 0 && index1 <= frame->resourceCount);
    mrhiDriverResourceKind kind = frame->resources[index1 - 1].kind;
    return kind == mrhiDriverDeviceTexture || kind == mrhiDriverTransientTexture ||
           kind == mrhiDriverSurfaceImage;
}

// What a barrier waits for where another had the memory: all uses of it.
static const Use s_aliased = {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                              VK_IMAGE_LAYOUT_UNDEFINED};

// What a barrier into a native pass waits for and makes visible: the
// program's commands may use any stage.
static const Use s_native = {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                             VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                             VK_IMAGE_LAYOUT_UNDEFINED};

// A use into a native pass: the state's layout, at every stage and
// access.
static Use NativeUse(const Use* use)
{
    return (Use){s_native.stages, s_native.access, use->layout};
}

// The stages a lane's queue runs (beside all commands, the top and
// bottom of the pipe and the host's), and the accesses those make.
#define TRANSFER_STAGES                                                                            \
    (VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT |                                \
     VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT)
#define COMPUTE_STAGES                                                                             \
    (TRANSFER_STAGES | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |                                    \
     VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT)
#define TRANSFER_ACCESSES                                                                          \
    (VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT |                              \
     VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT)
#define COMPUTE_ACCESSES                                                                           \
    (TRANSFER_ACCESSES | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT |      \
     VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |                  \
     VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT)

// A scope of a barrier on the lane recording. A queue without graphics
// runs only some stages, and what the stages it lacks did ran on another
// queue, which the lane's semaphore wait at all commands orders before
// the batch and makes visible. So the scope keeps the stages and the
// accesses the queue has; a first scope left with none, which must still
// chain with that wait for its layout transition, waits for all
// commands, and a second scope left with none takes all commands too.
static Use Fit(const mrhiVulkanRecording* recording, const Use* use)
{
    mrhiVulkanTakes takes = recording->frames->takes[recording->lane];
    if (takes == mrhiVulkanTakesGraphics || use->stages == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT)
    {
        return *use;
    }
    bool compute = takes == mrhiVulkanTakesCompute;
    VkPipelineStageFlags2 stages = use->stages & (compute ? COMPUTE_STAGES : TRANSFER_STAGES);
    return (Use){
        .stages = stages != 0 || use->stages == 0 ? stages : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .access = use->access & (compute ? COMPUTE_ACCESSES : TRANSFER_ACCESSES),
        .layout = use->layout,
    };
}

static void AddBarrier(const mrhiVulkanRecording* recording, const mrhiBarrier* barrier,
                       bool native, Batch* batch)
{
    bool aliased = mrhiVulkanAliases(&recording->slot->transients, barrier);
    const Use* before = aliased ? &s_aliased : &s_uses[barrier->before];
    Use into = NativeUse(&s_uses[barrier->after]);
    const Use* after = native ? &into : &s_uses[barrier->after];
    uint32_t index1 = barrier->resource.index1;
    if (!IsTexture(recording->frame, index1))
    {
        before = aliased ? &s_aliased : BufferUse(barrier->before);
        into = NativeUse(BufferUse(barrier->after));
        after = native ? &into : BufferUse(barrier->after);
        Use from = Fit(recording, before);
        Use to = Fit(recording, after);
        batch->buffers[batch->bufferCount++] = (VkBufferMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask = from.stages,
            .srcAccessMask = from.access,
            .dstStageMask = to.stages,
            .dstAccessMask = to.access,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = mrhiVulkanFrameBuffer(recording, index1),
            .size = VK_WHOLE_SIZE,
        };
    }
    else
    {
        const mrhiTextureRange* range = &barrier->range;
        mrhiVulkanFrameTexture texture = mrhiVulkanFrameImage(recording, index1);
        Use from = Fit(recording, before);
        Use to = Fit(recording, after);
        // An image's first transition follows the frame's semaphore waits, a
        // surface image's acquire and the slot's last frame, which may have
        // used the same transient, only through a stage it waits for itself.
        from.stages = from.stages == VK_PIPELINE_STAGE_2_NONE ? to.stages : from.stages;
        batch->images[batch->imageCount++] = (VkImageMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = from.stages,
            .srcAccessMask = from.access,
            .dstStageMask = to.stages,
            .dstAccessMask = to.access,
            .oldLayout = before->layout,
            .newLayout = after->layout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = texture.image,
            .subresourceRange = {mrhiVulkanAspect(range->aspect, texture.def->format),
                                 range->baseMip, range->mipCount, range->baseLayer,
                                 range->layerCount},
        };
    }
    if (batch->imageCount == BATCH || batch->bufferCount == BATCH)
    {
        Flush(recording, batch);
    }
}

// Records the barriers from the cursor on that come before a pass (a
// null id for the frame's end), moving the cursor past them.
static void Barriers(const mrhiVulkanRecording* recording, size_t* cursor, mrhiPassId pass)
{
    const mrhiDriverFrame* frame = recording->frame;
    Batch batch = {.imageCount = 0};
    size_t at = *cursor;
    bool native = pass.index1 != 0 && recording->pass->native;
    while (at < frame->barrierCount && frame->barriers[at].pass.index1 == pass.index1 &&
           frame->barriers[at].pass.generation == pass.generation)
    {
        AddBarrier(recording, &frame->barriers[at], native, &batch);
        ++at;
    }
    Flush(recording, &batch);
    *cursor = at;
}

// A copy's region between a buffer side and a texture side, and the
// bytes it spans in the buffer.
static VkBufferImageCopy RegionOf(const mrhiCommandBufferSide* buffer,
                                  const mrhiCommandTextureSide* texture, const mrhiTextureDef* def,
                                  const mrhiCommand* command, uint64_t* bytesOut)
{
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    uint32_t texelBytes = mrhiGetFormatCopy(def->format, texture->aspect).bytes;
    MRHI_ASSERT(texelBytes > 0);
    bool volume = def->kind == mrhi_texture3d;
    uint32_t width = (uint32_t)command->b;
    uint32_t height = (uint32_t)command->c;
    uint32_t depth = (uint32_t)command->d;
    uint64_t rows = height / block.height;
    uint64_t rowBytes = (uint64_t)width / block.width * texelBytes;
    *bytesOut = (uint64_t)buffer->bytesPerRow * buffer->rowsPerImage * (depth - 1) +
                (uint64_t)buffer->bytesPerRow * (rows - 1) + rowBytes;
    return (VkBufferImageCopy){
        .bufferOffset = buffer->offset,
        .bufferRowLength = buffer->bytesPerRow / texelBytes * block.width,
        .bufferImageHeight = buffer->rowsPerImage * block.height,
        .imageSubresource =
            {
                .aspectMask = mrhiVulkanAspect(texture->aspect, def->format),
                .mipLevel = texture->mip,
                .baseArrayLayer = volume ? 0 : texture->z,
                .layerCount = volume ? 1 : depth,
            },
        .imageOffset = {(int32_t)texture->x, (int32_t)texture->y, volume ? (int32_t)texture->z : 0},
        .imageExtent = {width, height, volume ? depth : 1},
    };
}

// A buffer side's Vulkan buffer: staging and the readback ring are
// object 0.
static VkBuffer SideBuffer(const mrhiVulkanRecording* recording, const mrhiCommand* command,
                           uint32_t object)
{
    if (object != 0)
    {
        return mrhiVulkanFrameBuffer(recording, object);
    }
    bool upload =
        command->type == mrhiCommandWriteBuffer || command->type == mrhiCommandWriteTexture;
    return upload ? recording->slot->staging : recording->frames->readback;
}

static void NoteReadback(const mrhiVulkanRecording* recording, uint64_t offset, uint64_t size)
{
    mrhiVulkanSlot* slot = recording->slot;
    MRHI_ASSERT(slot->readbackCount < recording->frames->readbackLimit);
    slot->readbacks[slot->readbackCount++] = (mrhiVulkanRange){.offset = offset, .size = size};
}

static void CopyBuffers(const mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    mrhiCommandBufferSide sides[2];
    memcpy(&sides[0], &command[1], sizeof(sides[0]));
    memcpy(&sides[1], &command[2], sizeof(sides[1]));
    const VkBufferCopy region = {
        .srcOffset = sides[0].offset,
        .dstOffset = sides[1].offset,
        .size = command->b,
    };
    recording->frames->api->vkCmdCopyBuffer(
        recording->slot->commands, SideBuffer(recording, command, sides[0].object),
        SideBuffer(recording, command, sides[1].object), 1, &region);
    if (command->type == mrhiCommandReadBuffer)
    {
        NoteReadback(recording, sides[1].offset, command->b);
    }
}

static void CopyWithTexture(const mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    bool fromBuffer =
        command->type == mrhiCommandCopyBufferToTexture || command->type == mrhiCommandWriteTexture;
    mrhiCommandBufferSide buffer;
    mrhiCommandTextureSide texture;
    memcpy(&buffer, fromBuffer ? &command[1] : &command[2], sizeof(buffer));
    memcpy(&texture, fromBuffer ? &command[2] : &command[1], sizeof(texture));
    mrhiVulkanFrameTexture image = mrhiVulkanFrameImage(recording, texture.object);
    uint64_t bytes = 0;
    VkBufferImageCopy region = RegionOf(&buffer, &texture, image.def, command, &bytes);
    VkBuffer side = SideBuffer(recording, command, buffer.object);
    const mrhiVulkanDevice* api = recording->frames->api;
    if (fromBuffer)
    {
        api->vkCmdCopyBufferToImage(recording->slot->commands, side, image.image,
                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        return;
    }
    api->vkCmdCopyImageToBuffer(recording->slot->commands, image.image,
                                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, side, 1, &region);
    if (command->type == mrhiCommandReadTexture)
    {
        NoteReadback(recording, buffer.offset, bytes);
    }
}

static void CopyTextures(const mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    mrhiCommandTextureSide sides[2];
    memcpy(&sides[0], &command[1], sizeof(sides[0]));
    memcpy(&sides[1], &command[2], sizeof(sides[1]));
    const mrhiCommandTextureSide* source = &sides[0];
    const mrhiCommandTextureSide* target = &sides[1];
    mrhiVulkanFrameTexture from = mrhiVulkanFrameImage(recording, source->object);
    mrhiVulkanFrameTexture to = mrhiVulkanFrameImage(recording, target->object);
    bool volume = from.def->kind == mrhi_texture3d;
    uint32_t depth = (uint32_t)command->d;
    const VkImageCopy region = {
        .srcSubresource = {mrhiVulkanAspect(source->aspect, from.def->format), source->mip,
                           volume ? 0 : source->z, volume ? 1 : depth},
        .srcOffset = {(int32_t)source->x, (int32_t)source->y, volume ? (int32_t)source->z : 0},
        .dstSubresource = {mrhiVulkanAspect(target->aspect, to.def->format), target->mip,
                           volume ? 0 : target->z, volume ? 1 : depth},
        .dstOffset = {(int32_t)target->x, (int32_t)target->y, volume ? (int32_t)target->z : 0},
        .extent = {(uint32_t)command->b, (uint32_t)command->c, volume ? depth : 1},
    };
    recording->frames->api->vkCmdCopyImage(recording->slot->commands, from.image,
                                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image,
                                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

// The regions one copy of zeros takes at most.
#define ZERO_REGIONS 32

// The copies of zeros that cover a mip's layer or depth slice from the
// band of rows of blocks at *nextBand on, at most `room` of them: bands
// of as many rows as the device's zeros hold, each laid out tightly from
// their start. The zeros hold a row of the widest texture the device
// takes. Returns the regions it added.
static uint32_t ZeroRegions(VkBufferImageCopy* regions, uint32_t room, const mrhiTextureDef* def,
                            uint64_t zeroBytes, uint32_t mip, uint32_t z, uint32_t* nextBand)
{
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    bool volume = def->kind == mrhi_texture3d;
    uint32_t width = def->width >> mip > 0 ? def->width >> mip : 1;
    uint32_t height = def->height >> mip > 0 ? def->height >> mip : 1;
    uint64_t rowBytes = (uint64_t)((width + block.width - 1) / block.width) *
                        mrhiGetFormatCopy(def->format, mrhi_aspectAll).bytes;
    MRHI_ASSERT(rowBytes > 0 && rowBytes <= zeroBytes);
    uint32_t down = (height + block.height - 1) / block.height;
    uint32_t rows = (uint32_t)(zeroBytes / rowBytes);
    uint32_t added = 0;
    for (; *nextBand < down && added < room; *nextBand += rows)
    {
        uint32_t y = *nextBand * block.height;
        regions[added++] = (VkBufferImageCopy){
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, volume ? 0 : z, 1},
            .imageOffset = {0, (int32_t)y, volume ? (int32_t)z : 0},
            .imageExtent = {width,
                            height - y < rows * block.height ? height - y : rows * block.height, 1},
        };
    }
    return added;
}

// Zeroes a compressed texture, which no clear takes, by copies from the
// device's zeros, ZERO_REGIONS at a time.
static void CopyZeros(const mrhiVulkanRecording* recording, mrhiVulkanFrameTexture image)
{
    const mrhiTextureDef* def = image.def;
    const mrhiVulkanFrames* frames = recording->frames;
    bool volume = def->kind == mrhi_texture3d;
    VkBufferImageCopy regions[ZERO_REGIONS];
    uint32_t count = 0;
    for (uint32_t mip = 0; mip < def->mipLevels; ++mip)
    {
        uint32_t depth = def->depthOrLayers >> mip > 0 ? def->depthOrLayers >> mip : 1;
        for (uint32_t z = 0; z < (volume ? depth : def->depthOrLayers); ++z)
        {
            uint32_t band = 0;
            uint32_t added = 0;
            do
            {
                added = ZeroRegions(&regions[count], ZERO_REGIONS - count, def, frames->zeroBytes,
                                    mip, z, &band);
                count += added;
                if (count == ZERO_REGIONS)
                {
                    frames->api->vkCmdCopyBufferToImage(
                        recording->slot->commands, frames->zeros, image.image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
                    count = 0;
                }
            } while (added > 0);
        }
    }
    if (count > 0)
    {
        frames->api->vkCmdCopyBufferToImage(recording->slot->commands, frames->zeros, image.image,
                                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
    }
}

// Zeroes a whole texture in the transfer destination layout: one clear
// of every mip and layer for a color or depth format, copies of zeros
// for a compressed one.
static void ClearTexture(const mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    mrhiVulkanFrameTexture image = mrhiVulkanFrameImage(recording, command->a);
    const mrhiTextureDef* def = image.def;
    const mrhiVulkanDevice* api = recording->frames->api;
    const VkImageSubresourceRange range = {
        .aspectMask = mrhiVulkanAspect(mrhi_aspectAll, def->format),
        .levelCount = VK_REMAINING_MIP_LEVELS,
        .layerCount = VK_REMAINING_ARRAY_LAYERS,
    };
    if (mrhiFormatHasDepth(def->format) || mrhiFormatHasStencil(def->format))
    {
        const VkClearDepthStencilValue zero = {0};
        api->vkCmdClearDepthStencilImage(recording->slot->commands, image.image,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
        return;
    }
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    if (block.width == 1 && block.height == 1)
    {
        const VkClearColorValue zero = {0};
        api->vkCmdClearColorImage(recording->slot->commands, image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
        return;
    }
    CopyZeros(recording, image);
}

// Binds the pass's pipeline with its push constants and the pass's heap.
static void BindPipeline(mrhiVulkanRecording* recording)
{
    const mrhiVulkanPipeline* pipeline = recording->pipeline;
    recording->frames->api->vkCmdBindPipeline(recording->slot->commands, pipeline->bindPoint,
                                              pipeline->pipeline);
    if (pipeline->rootStages != 0)
    {
        recording->frames->api->vkCmdPushConstants(recording->slot->commands, pipeline->layout,
                                                   pipeline->rootStages, 0, pipeline->rootBytes,
                                                   recording->root);
    }
    // The pass's heap, bound again with each pipeline reading heaps,
    // since pipelines of other table layouts disturb it.
    uint64_t heap = recording->pass->heap;
    if (pipeline->heap && heap != 0)
    {
        VkDescriptorSet set = mrhiVulkanHeapSet(recording->frames->heaps, heap);
        recording->frames->api->vkCmdBindDescriptorSets(recording->slot->commands,
                                                        pipeline->bindPoint, pipeline->layout,
                                                        MRHI_VULKAN_TABLES, 1, &set, 0, nullptr);
    }
}

static void SetPipeline(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    recording->pipeline = &recording->frames->pipelines->pipelines[command->b - 1];
    BindPipeline(recording);
}

// Makes the dependency of one range of a buffer.
static void Depend(mrhiVulkanRecording* recording, VkBuffer buffer, VkDeviceSize offset,
                   VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                   VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
    const VkBufferMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = buffer,
        .offset = offset,
        .size = 3 * sizeof(uint32_t),
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &barrier,
    };
    recording->frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
}

// Orders a pass's dispatch after the one before it, as WebGPU's each
// dispatch is a usage scope of its own: a memory dependency from the
// compute shader's writes to its reads and writes, since Vulkan lets
// dispatches of one command buffer overlap.
static void OrderDispatch(mrhiVulkanRecording* recording)
{
    if (recording->dispatched)
    {
        const VkMemoryBarrier2 barrier = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
        };
        const VkDependencyInfo dependency = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .memoryBarrierCount = 1,
            .pMemoryBarriers = &barrier,
        };
        recording->frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
    }
    recording->dispatched = true;
}

// An indirect dispatch, as WebGPU's: its counts copied into the slot's
// guard buffer, where the library's kernel zeroes them when one passes
// workgroupsPerDimension, since Vulkan leaves such a dispatch undefined,
// or when they pass 2^32 - 1 workgroups, or invocations, for a pipeline
// reading a flattened index;
// the dispatch reads the copy. The kernel's pipeline and push constants
// replace the pass's, which are set again, with the sets of the tables
// the pipeline reads, before the dispatch: the core has the pass set
// each of those for the pipeline's container first.
static void GuardedDispatch(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    OrderDispatch(recording);
    mrhiVulkanFrames* frames = recording->frames;
    mrhiVulkanSlot* slot = recording->slot;
    const mrhiVulkanDevice* api = frames->api;
    VkCommandBuffer commands = slot->commands;
    VkDeviceSize bytes = 3 * sizeof(uint32_t);
    if (frames->guardBytes - slot->guardUsed < bytes)
    {
        recording->status = mrhi_errorCapacity;
        recording->budget = mrhi_diagnosticSubmitScratch;
        return;
    }
    VkDeviceSize at = slot->guardUsed;
    slot->guardUsed += bytes;
    VkBuffer arguments = mrhiVulkanFrameBuffer(recording, (uint32_t)command->a);
    // The frame's barriers made the counts visible to indirect reads; the
    // copy reads them after those.
    Depend(recording, arguments, command->c, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, 0,
           VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkBufferCopy copy = {.srcOffset = command->c, .dstOffset = at, .size = bytes};
    api->vkCmdCopyBuffer(commands, arguments, slot->guards, 1, &copy);
    Depend(recording, slot->guards, at, VK_PIPELINE_STAGE_2_COPY_BIT,
           VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    api->vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, frames->guard);
    uint8_t shape[sizeof(VkDeviceAddress) + 3 * sizeof(uint32_t)];
    VkDeviceAddress address = slot->guardAddress + at;
    const mrhiVulkanPipeline* running = recording->pipeline;
    const uint32_t words[3] = {frames->workgroupsPerDimension, running->flatIndices,
                               running->invocations};
    memcpy(shape, &address, sizeof(address));
    memcpy(shape + sizeof(address), words, sizeof(words));
    api->vkCmdPushConstants(commands, frames->guardLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                            sizeof(shape), shape);
    api->vkCmdDispatch(commands, 1, 1, 1);
    Depend(recording, slot->guards, at, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
           VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    BindPipeline(recording);
    const mrhiVulkanPipeline* pipeline = recording->pipeline;
    for (uint32_t t = 0; t < MRHI_VULKAN_TABLES; ++t)
    {
        if ((pipeline->tablesRead & (1u << t)) != 0)
        {
            MRHI_ASSERT((recording->tablesBound & (1u << t)) != 0 && t < pipeline->setCount);
            api->vkCmdBindDescriptorSets(commands, pipeline->bindPoint, pipeline->layout, t, 1,
                                         &recording->tables[t], 0, nullptr);
        }
    }
    api->vkCmdDispatchIndirect(commands, slot->guards, at);
}

// Sets dynamic state from a command and the payload that follows it.
static void SetState(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    const mrhiVulkanDevice* api = recording->frames->api;
    VkCommandBuffer commands = recording->slot->commands;
    switch (command->type)
    {
    case mrhiCommandRootBlock:
    {
        // Kept whole; pushed as far as the pipeline set reads, the rest
        // with the next pipeline that reads it.
        MRHI_ASSERT(command->a + command->b <= MRHI_MAX_CONTAINER_ROOT_BLOCK_BYTES);
        uint32_t offset = (uint32_t)command->a;
        uint32_t end = offset + (uint32_t)command->b;
        memcpy(recording->root + offset, &command[1], (size_t)command->b);
        const mrhiVulkanPipeline* pipeline = recording->pipeline;
        if (pipeline != nullptr && pipeline->rootStages != 0 && offset < pipeline->rootBytes)
        {
            end = end < pipeline->rootBytes ? end : pipeline->rootBytes;
            api->vkCmdPushConstants(commands, pipeline->layout, pipeline->rootStages, offset,
                                    end - offset, recording->root + offset);
        }
        break;
    }
    case mrhiCommandViewport:
    {
        mrhiViewport viewport;
        memcpy(&viewport, &command[1], sizeof(viewport));
        mrhiVulkanSetViewport(recording, viewport.x, viewport.y, viewport.width, viewport.height,
                              viewport.minDepth, viewport.maxDepth);
        break;
    }
    case mrhiCommandScissor:
    {
        const VkRect2D scissor = {{(int32_t)command->a, (int32_t)command->b},
                                  {(uint32_t)command->c, (uint32_t)command->d}};
        api->vkCmdSetScissor(commands, 0, 1, &scissor);
        break;
    }
    case mrhiCommandBlendConstant:
    {
        mrhiColor color;
        memcpy(&color, &command[1], sizeof(color));
        const float constants[4] = {color.red, color.green, color.blue, color.alpha};
        api->vkCmdSetBlendConstants(commands, constants);
        break;
    }
    default:
        MRHI_ASSERT(command->type == mrhiCommandStencilReference);
        api->vkCmdSetStencilReference(commands, VK_STENCIL_FACE_FRONT_AND_BACK, command->a);
        break;
    }
}

static void BindBuffer(const mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    VkBuffer buffer = mrhiVulkanFrameBuffer(recording, (uint32_t)command->b);
    VkCommandBuffer commands = recording->slot->commands;
    if (command->type == mrhiCommandIndexBuffer)
    {
        VkIndexType type =
            command->a == mrhi_indexUint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
        recording->frames->api->vkCmdBindIndexBuffer(commands, buffer, command->c, type);
        return;
    }
    const VkDeviceSize offset = command->c;
    const VkDeviceSize size = command->d;
    recording->frames->api->vkCmdBindVertexBuffers2(commands, command->a, 1, &buffer, &offset,
                                                    &size, nullptr);
}

// A counted multi-draw from its count; or, without one, every record, in
// one call where multiDrawIndirect is enabled, else in one call a record.
static void Counted(const mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    const mrhiVulkanDevice* api = recording->frames->api;
    bool indexed = command->type == mrhiCommandDrawIndexedIndirectCount;
    VkBuffer records = mrhiVulkanFrameBuffer(recording, command->a);
    uint32_t count = (uint32_t)command->b;
    uint32_t most = (uint32_t)(command->b >> 32);
    uint32_t stride = indexed ? 20 : 16;
    if (count != 0)
    {
        PFN_vkCmdDrawIndirectCount draw =
            indexed ? api->vkCmdDrawIndexedIndirectCount : api->vkCmdDrawIndirectCount;
        draw(recording->slot->commands, records, command->c,
             mrhiVulkanFrameBuffer(recording, count), command->d, most, stride);
        return;
    }
    PFN_vkCmdDrawIndirect draw = indexed ? api->vkCmdDrawIndexedIndirect : api->vkCmdDrawIndirect;
    bool once = recording->frames->multiDraw;
    for (uint32_t i = 0; i < (once ? 1 : most); ++i)
    {
        draw(recording->slot->commands, records, command->c + (VkDeviceSize)i * stride,
             once ? most : 1, stride);
    }
}

static void Draw(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    const mrhiVulkanDevice* api = recording->frames->api;
    VkCommandBuffer commands = recording->slot->commands;
    switch (command->type)
    {
    case mrhiCommandDraw:
        api->vkCmdDraw(commands, command->a, (uint32_t)command->b, (uint32_t)command->c,
                       (uint32_t)command->d);
        break;
    case mrhiCommandDrawIndexed:
        api->vkCmdDrawIndexed(commands, command->a, (uint32_t)command->b, (uint32_t)command->c,
                              (int32_t)(uint32_t)(command->c >> 32), (uint32_t)command->d);
        break;
    case mrhiCommandDispatch:
        OrderDispatch(recording);
        api->vkCmdDispatch(commands, command->a, (uint32_t)command->b, (uint32_t)command->c);
        break;
    case mrhiCommandDrawIndirect:
        api->vkCmdDrawIndirect(commands, mrhiVulkanFrameBuffer(recording, command->a), command->c,
                               1, 0);
        break;
    case mrhiCommandDrawIndexedIndirect:
        api->vkCmdDrawIndexedIndirect(commands, mrhiVulkanFrameBuffer(recording, command->a),
                                      command->c, 1, 0);
        break;
    case mrhiCommandDrawIndirectCount:
    case mrhiCommandDrawIndexedIndirectCount:
        Counted(recording, command);
        break;
    default:
        MRHI_ASSERT(command->type == mrhiCommandDispatchIndirect);
        GuardedDispatch(recording, command);
        break;
    }
}

static void RecordCommand(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    switch (command->type)
    {
    case mrhiCommandGraphicsPipeline:
    case mrhiCommandComputePipeline:
        SetPipeline(recording, command);
        break;
    case mrhiCommandRootBlock:
    case mrhiCommandViewport:
    case mrhiCommandScissor:
    case mrhiCommandBlendConstant:
    case mrhiCommandStencilReference:
        SetState(recording, command);
        break;
    case mrhiCommandBindings:
        mrhiVulkanBindTable(recording, command);
        break;
    case mrhiCommandVertexBuffer:
    case mrhiCommandIndexBuffer:
        BindBuffer(recording, command);
        break;
    case mrhiCommandDraw:
    case mrhiCommandDrawIndexed:
    case mrhiCommandDispatch:
    case mrhiCommandDrawIndirect:
    case mrhiCommandDrawIndexedIndirect:
    case mrhiCommandDispatchIndirect:
    case mrhiCommandDrawIndirectCount:
    case mrhiCommandDrawIndexedIndirectCount:
        Draw(recording, command);
        break;
    case mrhiCommandCopyBuffer:
    case mrhiCommandWriteBuffer:
    case mrhiCommandReadBuffer:
        CopyBuffers(recording, command);
        break;
    case mrhiCommandCopyBufferToTexture:
    case mrhiCommandCopyTextureToBuffer:
    case mrhiCommandWriteTexture:
    case mrhiCommandReadTexture:
        CopyWithTexture(recording, command);
        break;
    case mrhiCommandCopyTexture:
        CopyTextures(recording, command);
        break;
    case mrhiCommandClearBuffer:
        recording->frames->api->vkCmdFillBuffer(recording->slot->commands,
                                                mrhiVulkanFrameBuffer(recording, command->a),
                                                command->c, command->d, 0);
        break;
    case mrhiCommandClearTexture:
        ClearTexture(recording, command);
        break;
    case mrhiCommandBeginOcclusionQuery:
    case mrhiCommandEndOcclusionQuery:
    case mrhiCommandBeginStatisticsQuery:
    case mrhiCommandEndStatisticsQuery:
    case mrhiCommandResolveQueries:
        mrhiVulkanQuery(recording, command);
        break;
    case mrhiCommandPushDebugGroup:
        mrhiVulkanBeginLabel(recording->frames->api, recording->slot->commands,
                             (const char*)&command[1], (size_t)command->b);
        break;
    case mrhiCommandPopDebugGroup:
        mrhiVulkanEndLabel(recording->frames->api, recording->slot->commands);
        break;
    case mrhiCommandDebugMarker:
        mrhiVulkanInsertLabel(recording->frames->api, recording->slot->commands,
                              (const char*)&command[1], (size_t)command->b);
        break;
    default:
        MRHI_ASSERT(false);
        break;
    }
}

// Places a native pass: ends the part recorded so far, queues it and
// the program's command buffer in the pass's batch, and begins the next
// part with a barrier that orders every later command after the
// program's and makes its writes visible.
static void RunNative(mrhiVulkanRecording* recording)
{
    mrhiVulkanFrames* frames = recording->frames;
    mrhiVulkanSlot* slot = recording->slot;
    if (!mrhiVulkanNextPart(recording, recording->pass->nativeCommands))
    {
        recording->status = mrhi_errorCapacity;
        recording->budget = mrhi_diagnosticSubmitCommandLists;
        return;
    }
    const VkMemoryBarrier2 after = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = s_native.stages,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask = s_native.stages,
        .dstAccessMask = s_native.access,
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &after,
    };
    frames->api->vkCmdPipelineBarrier2(slot->commands, &dependency);
}

// Records a kept pass in its lane's batch: its barriers, then the
// program's command buffer for a native pass, or its label, timestamps
// and commands.
static void RecordPass(mrhiVulkanRecording* recording, size_t* barrier)
{
    mrhiVulkanFrames* frames = recording->frames;
    const mrhiDriverFrame* frame = recording->frame;
    mrhiVulkanEnterPass(recording);
    if (recording->result != VK_SUCCESS)
    {
        return;
    }
    if (recording->pass->native)
    {
        Barriers(recording, barrier, recording->pass->id);
        RunNative(recording);
        mrhiVulkanLeavePass(recording);
        return;
    }
    VkCommandBuffer commands = recording->slot->commands;
    bool labelled = recording->pass->labelLength > 0;
    if (labelled)
    {
        mrhiVulkanBeginLabel(frames->api, commands, recording->pass->label,
                             recording->pass->labelLength);
    }
    Barriers(recording, barrier, recording->pass->id);
    mrhiVulkanPassTimestamp(recording, false);
    mrhiVulkanBeginPass(recording);
    for (uint32_t chunk = recording->pass->firstChunk; chunk != 0;
         chunk = frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            RecordCommand(recording, &at->commands[i]);
        }
    }
    mrhiVulkanEndPass(recording);
    mrhiVulkanPassTimestamp(recording, true);
    if (labelled)
    {
        mrhiVulkanEndLabel(frames->api, commands);
    }
    mrhiVulkanLeavePass(recording);
}

mrhiResult mrhiVulkanRecord(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot,
                            const mrhiDriverFrame* frame, VkResult* resultOut,
                            mrhiDiagnosticCode* budgetOut)
{
    mrhiVulkanRecording recording = {
        .frames = frames,
        .slot = slot,
        .frame = frame,
        .recorded = ++frames->recorded,
        .status = mrhi_success,
        .result = VK_SUCCESS,
    };
    mrhiVulkanBeginLanes(&recording);
    size_t barrier = 0;
    for (uint32_t p = 0;
         p < frame->passCount && recording.status == mrhi_success && recording.result == VK_SUCCESS;
         ++p)
    {
        recording.pass = &frame->passes[p];
        RecordPass(&recording, &barrier);
    }
    if (recording.status == mrhi_success && recording.result == VK_SUCCESS)
    {
        mrhiVulkanEndLanes(&recording);
    }
    if (recording.status == mrhi_success && recording.result == VK_SUCCESS)
    {
        Barriers(&recording, &barrier, (mrhiPassId){0});
        ReleaseReadbacks(&recording);
        mrhiVulkanCloseLanes(&recording);
        // The barriers run in pass order, so a recorded frame took them all.
        MRHI_ASSERT(barrier == frame->barrierCount);
    }
    *resultOut = recording.result;
    *budgetOut = recording.budget;
    return recording.status;
}
