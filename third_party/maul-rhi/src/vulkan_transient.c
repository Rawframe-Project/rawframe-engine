// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan frame slot's transients (vulkan_transient.h). A program's
// frames are much alike, and binding a depth image to its memory and
// destroying it can cost the CPU a quarter of a millisecond each. So a
// slot keeps the transients of its frames, and a frame that places one
// made the same at the same offset takes it. They lie in the slot's
// blocks, so keeping them holds no more memory; a target kept on chip
// keeps memory of its own, which is allocated lazily.
//
// Nothing else is noted between two uses. The plan begins an image's
// first use in the undefined layout in every frame, whatever its memory
// held, and a slot's frame has finished, as the host has seen, before the
// next one takes from it. Within a frame the plan marks the barriers of
// those that share memory.

#include "vulkan_transient.h"

#include "host_clock.h"
#include "invariant.h"
#include "vulkan_memory.h"

static void Destroy(const mrhiVulkanMaker* maker, mrhiVulkanTransient* transient)
{
    mrhiVulkanDropViews(maker->views, transient->number, true);
    maker->api->vkDestroyImage(maker->device, transient->image, nullptr);
    maker->api->vkDestroyBuffer(maker->device, transient->buffer, nullptr);
    maker->api->vkFreeMemory(maker->device, transient->own, nullptr);
    transient->image = VK_NULL_HANDLE;
    transient->buffer = VK_NULL_HANDLE;
    transient->own = VK_NULL_HANDLE;
}

MRHI_NODISCARD static bool IsMade(const mrhiVulkanTransient* transient)
{
    return transient->image != VK_NULL_HANDLE || transient->buffer != VK_NULL_HANDLE;
}

// Frees the blocks of a set of bits, with those kept in them destroyed.
static void FreeBlocks(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker, uint32_t blocks)
{
    for (uint32_t i = 0; i < set->keptCount && blocks != 0; ++i)
    {
        mrhiVulkanTransient* kept = &set->kept[i];
        if (IsMade(kept) && kept->shape.block != MRHI_NO_BLOCK &&
            (blocks >> kept->shape.block & 1) != 0)
        {
            Destroy(maker, kept);
        }
    }
    for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
    {
        if ((blocks >> i & 1) != 0)
        {
            maker->api->vkFreeMemory(maker->device, set->memory[i], nullptr);
            set->memory[i] = VK_NULL_HANDLE;
        }
    }
}

// Destroys what is kept and frees every block.
static void Empty(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker)
{
    for (uint32_t i = 0; i < set->keptCount; ++i)
    {
        if (IsMade(&set->kept[i]))
        {
            Destroy(maker, &set->kept[i]);
        }
    }
    set->keptCount = 0;
    set->next = 0;
    FreeBlocks(set, maker, UINT32_MAX);
    set->blocks = (mrhiFrameBlocks){0};
}

static mrhiVulkanShape ShapeOf(const mrhiFrameBlocks* blocks, const mrhiDriverResource* resource)
{
    bool placed = resource->memoryBytes > 0;
    return (mrhiVulkanShape){
        .made = mrhiShapeOfTransient(resource),
        .offset = placed ? resource->memoryOffset : 0,
        .block = placed ? mrhiFindBlock(blocks, resource->memoryOffset, resource->memoryBytes)
                        : MRHI_NO_BLOCK,
    };
}

MRHI_NODISCARD static bool IsSame(const mrhiVulkanShape* a, const mrhiVulkanShape* b)
{
    return a->offset == b->offset && (a->block == MRHI_NO_BLOCK) == (b->block == MRHI_NO_BLOCK) &&
           mrhiIsSameShape(&a->made, &b->made);
}

// Takes a kept transient of the shape, looking from where the last one
// was found on: whether there was one.
MRHI_NODISCARD static bool TakeKept(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker,
                                    const mrhiVulkanShape* shape, mrhiVulkanTransient* transientOut)
{
    for (uint32_t step = 0; step < set->keptCount; ++step)
    {
        uint32_t at = set->next + step;
        at = at < set->keptCount ? at : at - set->keptCount;
        mrhiVulkanTransient* kept = &set->kept[at];
        if (IsMade(kept) && IsSame(&kept->shape, shape))
        {
            if (shape->block != MRHI_NO_BLOCK && !mrhiStaysInBlock(&set->blocks, kept->shape.block))
            {
                Destroy(maker, kept);
                continue;
            }
            *transientOut = *kept;
            kept->image = VK_NULL_HANDLE;
            kept->buffer = VK_NULL_HANDLE;
            kept->own = VK_NULL_HANDLE;
            set->next = at + 1 < set->keptCount ? at + 1 : 0;
            return true;
        }
    }
    return false;
}

static VkResult Bind(const mrhiVulkanMaker* maker, mrhiVulkanTransient* transient,
                     VkDeviceMemory memory, VkDeviceSize offset)
{
    VkResult result =
        transient->buffer != VK_NULL_HANDLE
            ? maker->api->vkBindBufferMemory(maker->device, transient->buffer, memory, offset)
            : maker->api->vkBindImageMemory(maker->device, transient->image, memory, offset);
    transient->bound = result == VK_SUCCESS;
    return result;
}

// Gives a target the core placed nowhere memory of its own, lazily
// allocated as a tile GPU keeps it on chip.
static VkResult OnChip(const mrhiVulkanMaker* maker, mrhiVulkanTransient* transient,
                       VkDeviceSize size)
{
    uint32_t type = mrhiVulkanMemoryType(maker->memory, transient->types,
                                         VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT, 0, 0);
    const VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = size,
        .memoryTypeIndex = type,
    };
    VkResult result = type == UINT32_MAX ? VK_ERROR_FEATURE_NOT_PRESENT
                                         : maker->api->vkAllocateMemory(maker->device, &info,
                                                                        nullptr, &transient->own);
    return result == VK_SUCCESS ? Bind(maker, transient, transient->own, 0) : result;
}

// Makes a transient's object, with its memory when it is kept on chip,
// and notes the memory types it takes.
static VkResult Make(const mrhiVulkanMaker* maker, const mrhiDriverResource* resource,
                     mrhiVulkanTransient* transient)
{
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    VkResult result = VK_SUCCESS;
    if (resource->kind == mrhiDriverTransientBuffer)
    {
        const mrhiBufferDef def = {.size = resource->size, .usage = resource->usage};
        const VkBufferCreateInfo info = mrhiVulkanBufferOf(&def, maker->sharing);
        result = maker->api->vkCreateBuffer(maker->device, &info, nullptr, &transient->buffer);
        const VkBufferMemoryRequirementsInfo2 query = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
            .buffer = transient->buffer};
        if (result == VK_SUCCESS)
        {
            maker->api->vkGetBufferMemoryRequirements2(maker->device, &query, &needs);
        }
    }
    else
    {
        mrhiTextureDef def = *resource->texture;
        def.usage = resource->usage;
        mrhiVulkanImage image;
        mrhiVulkanImageOf(&def, maker->depthStencil, maker->sharing, &image);
        result = maker->api->vkCreateImage(maker->device, &image.info, nullptr, &transient->image);
        transient->number = mrhiVulkanNumberImages(maker->views, 1);
        const VkImageMemoryRequirementsInfo2 query = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = transient->image};
        if (result == VK_SUCCESS)
        {
            maker->api->vkGetImageMemoryRequirements2(maker->device, &query, &needs);
        }
    }
    transient->types = needs.memoryRequirements.memoryTypeBits;
    return result == VK_SUCCESS && transient->shape.block == MRHI_NO_BLOCK
               ? OnChip(maker, transient, needs.memoryRequirements.size)
               : result;
}

// Gives each of the frame's transients its object, and the memory types
// all the placed ones take.
static VkResult TakeEach(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker,
                         const mrhiDriverFrame* frame, uint32_t* typesOut)
{
    MRHI_ASSERT(set->usedCount == 0 && frame->resourceCount <= set->limit);
    *typesOut = UINT32_MAX;
    VkResult result = VK_SUCCESS;
    set->usedCount = frame->resourceCount;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        mrhiVulkanTransient* transient = &set->used[i];
        *transient = (mrhiVulkanTransient){0};
        bool wanted = resource->needed && (resource->kind == mrhiDriverTransientTexture ||
                                           resource->kind == mrhiDriverTransientBuffer);
        if (!wanted || result != VK_SUCCESS)
        {
            continue;
        }
        const mrhiVulkanShape shape = ShapeOf(&set->blocks, resource);
        if (!TakeKept(set, maker, &shape, transient))
        {
            transient->shape = shape;
            result = Make(maker, resource, transient);
        }
        *typesOut &= shape.block != MRHI_NO_BLOCK ? transient->types : UINT32_MAX;
    }
    return result;
}

// Makes a block's memory of the set's type, or as much of it as its frame
// needs.
static VkResult MakeBlock(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker,
                          const mrhiBlockChange* change)
{
    mrhiFrameBlock* block = &set->blocks.at[change->made];
    VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = block->bytes,
        .memoryTypeIndex = set->memoryType,
    };
    VkDeviceMemory* memory = &set->memory[change->made];
    VkResult result = maker->api->vkAllocateMemory(maker->device, &info, nullptr, memory);
    if (result != VK_SUCCESS)
    {
        block->bytes = change->leastBytes;
        info.allocationSize = change->leastBytes;
        result = maker->api->vkAllocateMemory(maker->device, &info, nullptr, memory);
    }
    return result;
}

// Gives the frame's transients their objects and the placed ones their
// blocks, whose type each has to take. On a failure a block named to be
// made is not there.
static VkResult Fit(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker,
                    const mrhiDriverFrame* frame)
{
    const mrhiBlockChange change = mrhiFitBlocks(&set->blocks, frame, set->nowNs);
    FreeBlocks(set, maker, change.released);
    bool held = false;
    for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
    {
        held = held || set->memory[i] != VK_NULL_HANDLE;
    }
    uint32_t types = 0;
    VkResult result = TakeEach(set, maker, frame, &types);
    if (result == VK_SUCCESS && frame->memoryBytes > 0)
    {
        // The blocks' own type while the frame takes it, though it may not be
        // the first it would have, as one of another type makes all anew.
        bool same = held && (types >> set->memoryType & 1) != 0;
        uint32_t type =
            same ? set->memoryType
                 : mrhiVulkanMemoryType(maker->memory, types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                        0, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        bool other = type == UINT32_MAX || (held && !same);
        result = other ? VK_ERROR_FEATURE_NOT_PRESENT : VK_SUCCESS;
        set->memoryType = other ? set->memoryType : type;
    }
    if (change.made != MRHI_NO_BLOCK)
    {
        result = result == VK_SUCCESS ? MakeBlock(set, maker, &change) : result;
        if (result != VK_SUCCESS)
        {
            set->blocks.at[change.made] = (mrhiFrameBlock){0};
        }
    }
    return result;
}

VkResult mrhiVulkanTakeTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker,
                                  const mrhiDriverFrame* frame)
{
    set->nowNs = mrhiHostNs();
    VkResult result = Fit(set, maker, frame);
    if (result != VK_SUCCESS)
    {
        // There is no memory for a further block, or the frame asks for one
        // of another type, and those taken are bound to these for good: all
        // go for one block.
        mrhiVulkanDropTransients(set, maker);
        Empty(set, maker);
        result = Fit(set, maker, frame);
    }
    for (uint32_t i = 0; i < set->usedCount && result == VK_SUCCESS; ++i)
    {
        mrhiVulkanTransient* transient = &set->used[i];
        const uint32_t block = transient->shape.block;
        if (IsMade(transient) && !transient->bound)
        {
            MRHI_ASSERT(block != MRHI_NO_BLOCK);
            result = Bind(maker, transient, set->memory[block],
                          transient->shape.offset - set->blocks.at[block].base);
        }
    }
    return result;
}

bool mrhiVulkanAliases(mrhiVulkanTransients* set, const mrhiBarrier* barrier)
{
    MRHI_ASSERT(barrier->resource.index1 != 0 && barrier->resource.index1 <= set->usedCount);
    mrhiVulkanTransient* transient = &set->used[barrier->resource.index1 - 1];
    transient->aliased = transient->aliased || barrier->aliasing;
    return transient->aliased && barrier->before == mrhi_stateUndefined;
}

void mrhiVulkanKeepTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker)
{
    uint32_t keeping = 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        keeping += IsMade(&set->used[i]) ? 1 : 0;
    }
    uint32_t left = 0;
    for (uint32_t i = 0; i < set->keptCount; ++i)
    {
        left += IsMade(&set->kept[i]) ? 1 : 0;
    }
    // Those the frame left, the one used last longest ago going first where
    // it leaves no room for all, and then its own.
    uint32_t over = left + keeping > set->limit ? left + keeping - set->limit : 0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < set->keptCount; ++i)
    {
        mrhiVulkanTransient* kept = &set->kept[i];
        if (!IsMade(kept))
        {
            continue;
        }
        if (over > 0 || mrhiHasRested(kept->usedNs, set->nowNs))
        {
            over -= over > 0 ? 1 : 0;
            Destroy(maker, kept);
            continue;
        }
        if (count != i)
        {
            set->kept[count] = *kept;
        }
        ++count;
    }
    set->next = keeping > 0 ? count : 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        if (IsMade(&set->used[i]))
        {
            set->used[i].usedNs = set->nowNs;
            set->used[i].aliased = false;
            set->kept[count++] = set->used[i];
        }
    }
    MRHI_ASSERT(count <= set->limit);
    set->keptCount = count;
    set->usedCount = 0;
}

void mrhiVulkanDropTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker)
{
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        if (IsMade(&set->used[i]))
        {
            Destroy(maker, &set->used[i]);
        }
    }
    set->usedCount = 0;
}

void mrhiVulkanCloseTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker)
{
    mrhiVulkanDropTransients(set, maker);
    Empty(set, maker);
}
