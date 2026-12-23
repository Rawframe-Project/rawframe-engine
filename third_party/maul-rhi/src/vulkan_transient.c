// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan frame slot's transients (vulkan_transient.h). A program's
// frames are much alike, and binding a depth image to its memory and
// destroying it can cost the CPU a quarter of a millisecond each. So a
// slot keeps the transients of its frames, and a frame that places one
// made the same at the same offset takes it. They lie in the slot's
// block, so keeping them holds no more memory; a target kept on chip
// keeps memory of its own, which is allocated lazily.
//
// Nothing else is noted between two uses. The plan begins an image's
// first use in the undefined layout in every frame, whatever its memory
// held, and a slot's frame has finished, as the host has seen, before the
// next one takes from it. Within a frame the plan marks the barriers of
// those that share memory.

#include "vulkan_transient.h"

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

// Destroys what is kept and frees the block it lies in.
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
    maker->api->vkFreeMemory(maker->device, set->memory, nullptr);
    set->memory = VK_NULL_HANDLE;
    set->memoryBytes = 0;
}

static mrhiVulkanShape ShapeOf(const mrhiDriverResource* resource)
{
    return (mrhiVulkanShape){
        .made = mrhiShapeOfTransient(resource),
        .offset = resource->memoryBytes > 0 ? resource->memoryOffset : 0,
        .placed = resource->memoryBytes > 0,
    };
}

MRHI_NODISCARD static bool IsSame(const mrhiVulkanShape* a, const mrhiVulkanShape* b)
{
    return a->offset == b->offset && a->placed == b->placed && mrhiIsSameShape(&a->made, &b->made);
}

// Takes a kept transient of the shape, looking from where the last one
// was found on: whether there was one.
MRHI_NODISCARD static bool TakeKept(mrhiVulkanTransients* set, const mrhiVulkanShape* shape,
                                    mrhiVulkanTransient* transientOut)
{
    for (uint32_t step = 0; step < set->keptCount; ++step)
    {
        uint32_t at = set->next + step;
        at = at < set->keptCount ? at : at - set->keptCount;
        mrhiVulkanTransient* kept = &set->kept[at];
        if (IsMade(kept) && IsSame(&kept->shape, shape))
        {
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
    return result == VK_SUCCESS && !transient->shape.placed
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
        const mrhiVulkanShape shape = ShapeOf(resource);
        if (!TakeKept(set, &shape, transient))
        {
            transient->shape = shape;
            result = Make(maker, resource, transient);
        }
        *typesOut &= shape.placed ? transient->types : UINT32_MAX;
    }
    return result;
}

VkResult mrhiVulkanTakeTransients(mrhiVulkanTransients* set, const mrhiVulkanMaker* maker,
                                  const mrhiDriverFrame* frame)
{
    if (frame->memoryBytes > set->memoryBytes)
    {
        Empty(set, maker);
    }
    uint32_t types = 0;
    VkResult result = TakeEach(set, maker, frame, &types);
    if (result != VK_SUCCESS || frame->memoryBytes == 0)
    {
        return result;
    }
    uint32_t type = mrhiVulkanMemoryType(maker->memory, types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                         0, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    if (type == UINT32_MAX)
    {
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    if (set->memory != VK_NULL_HANDLE && set->memoryType != type)
    {
        // The frame asks for a block of another type, and those taken are
        // bound to this one for good.
        mrhiVulkanDropTransients(set, maker);
        Empty(set, maker);
        result = TakeEach(set, maker, frame, &types);
    }
    if (result == VK_SUCCESS && set->memory == VK_NULL_HANDLE)
    {
        const VkMemoryAllocateInfo info = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = frame->memoryBytes,
            .memoryTypeIndex = type,
        };
        result = maker->api->vkAllocateMemory(maker->device, &info, nullptr, &set->memory);
        set->memoryBytes = result == VK_SUCCESS ? frame->memoryBytes : 0;
        set->memoryType = type;
    }
    for (uint32_t i = 0; i < set->usedCount && result == VK_SUCCESS; ++i)
    {
        mrhiVulkanTransient* transient = &set->used[i];
        result = IsMade(transient) && !transient->bound
                     ? Bind(maker, transient, set->memory, transient->shape.offset)
                     : result;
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
    // Those the frame left, as far as it leaves room for them, and then
    // its own.
    uint32_t count = 0;
    for (uint32_t i = 0; i < set->keptCount; ++i)
    {
        mrhiVulkanTransient* kept = &set->kept[i];
        if (!IsMade(kept))
        {
            continue;
        }
        if (++kept->idle >= MRHI_VULKAN_IDLE_FRAMES || count + keeping >= set->limit)
        {
            Destroy(maker, kept);
            continue;
        }
        set->kept[count++] = *kept;
    }
    set->next = keeping > 0 ? count : 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        if (IsMade(&set->used[i]))
        {
            set->used[i].idle = 0;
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
