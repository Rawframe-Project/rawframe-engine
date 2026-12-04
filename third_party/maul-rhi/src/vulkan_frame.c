// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device's frames (vulkan_frame.h). Frames run in submission
// order on one queue, each as its batches (vulkan_lanes.h), its last
// signalling the timeline semaphore with its serial, so a poll reads one
// counter to know every frame finished, and a slot is reused only once
// the core has been told its frame finished.

#include "vulkan_frame.h"

#include "invariant.h"
#include "vulkan_resource.h"

#include "generated/vulkan_guard.h"

#include <string.h>

// Makes a buffer in mapped host-visible memory with the required
// flags, preferring the preferred ones: the result, and the flags it
// got.
static VkResult MakeMapped(mrhiVulkanFrames* frames, VkDeviceSize size, VkBufferUsageFlags usage,
                           VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred,
                           VkBuffer* bufferOut, VkDeviceMemory* memoryOut, uint8_t** bytesOut,
                           VkMemoryPropertyFlags* flagsOut)
{
    const VkBufferCreateInfo info = mrhiVulkanBufferInfo(size, usage, frames->sharing);
    VkResult result = frames->api->vkCreateBuffer(frames->device, &info, nullptr, bufferOut);
    if (result != VK_SUCCESS)
    {
        return result;
    }
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    const VkBufferMemoryRequirementsInfo2 query = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, .buffer = *bufferOut};
    frames->api->vkGetBufferMemoryRequirements2(frames->device, &query, &needs);
    uint32_t type = mrhiVulkanMemoryType(frames->memory, needs.memoryRequirements.memoryTypeBits,
                                         required, preferred, 0);
    if (type == UINT32_MAX)
    {
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    *flagsOut = frames->memory->memoryTypes[type].propertyFlags;
    const VkMemoryAllocateInfo allocate = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = needs.memoryRequirements.size,
        .memoryTypeIndex = type,
    };
    result = frames->api->vkAllocateMemory(frames->device, &allocate, nullptr, memoryOut);
    if (result == VK_SUCCESS)
    {
        result = frames->api->vkBindBufferMemory(frames->device, *bufferOut, *memoryOut, 0);
    }
    void* mapped = nullptr;
    if (result == VK_SUCCESS)
    {
        result = frames->api->vkMapMemory(frames->device, *memoryOut, 0, VK_WHOLE_SIZE, 0, &mapped);
    }
    *bytesOut = mapped;
    return result;
}

// Makes a slot's guard buffer in device memory, which the guard kernel
// reaches by its address.
static VkResult MakeGuards(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot)
{
    const VkBufferCreateInfo info = mrhiVulkanBufferInfo(
        frames->guardBytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
            VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        frames->sharing);
    VkResult result = frames->api->vkCreateBuffer(frames->device, &info, nullptr, &slot->guards);
    if (result != VK_SUCCESS)
    {
        return result;
    }
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    const VkBufferMemoryRequirementsInfo2 query = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, .buffer = slot->guards};
    frames->api->vkGetBufferMemoryRequirements2(frames->device, &query, &needs);
    uint32_t type = mrhiVulkanMemoryType(frames->memory, needs.memoryRequirements.memoryTypeBits, 0,
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (type == UINT32_MAX)
    {
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    const VkMemoryAllocateFlagsInfo flags = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
        .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
    };
    const VkMemoryAllocateInfo allocate = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &flags,
        .allocationSize = needs.memoryRequirements.size,
        .memoryTypeIndex = type,
    };
    result = frames->api->vkAllocateMemory(frames->device, &allocate, nullptr, &slot->guardMemory);
    if (result == VK_SUCCESS)
    {
        result =
            frames->api->vkBindBufferMemory(frames->device, slot->guards, slot->guardMemory, 0);
    }
    if (result == VK_SUCCESS)
    {
        const VkBufferDeviceAddressInfo address = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = slot->guards};
        slot->guardAddress = frames->api->vkGetBufferDeviceAddress(frames->device, &address);
    }
    return result;
}

// Makes the kernel guarding indirect dispatches: its module, a layout of
// its push constants alone (the counts' address, the limit, the
// flattened indices the entry reads and its workgroup's invocations),
// and its pipeline.
static VkResult MakeGuard(mrhiVulkanFrames* frames)
{
    // The SPIR-V's words, which a module takes as such.
    uint32_t code[sizeof(mrhiVulkanGuardSpirv) / sizeof(uint32_t)];
    memcpy(code, mrhiVulkanGuardSpirv, sizeof(code));
    const VkShaderModuleCreateInfo module = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(code),
        .pCode = code,
    };
    VkResult result =
        frames->api->vkCreateShaderModule(frames->device, &module, nullptr, &frames->guardModule);
    const VkPushConstantRange range = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .size = sizeof(VkDeviceAddress) + 3 * sizeof(uint32_t),
    };
    const VkPipelineLayoutCreateInfo layout = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    };
    if (result == VK_SUCCESS)
    {
        result = frames->api->vkCreatePipelineLayout(frames->device, &layout, nullptr,
                                                     &frames->guardLayout);
    }
    const VkComputePipelineCreateInfo pipeline = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage =
            {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = frames->guardModule,
                .pName = "main",
            },
        .layout = frames->guardLayout,
    };
    if (result == VK_SUCCESS)
    {
        result = frames->api->vkCreateComputePipelines(frames->device, VK_NULL_HANDLE, 1, &pipeline,
                                                       nullptr, &frames->guard);
    }
    return result;
}

// Makes a slot's command pool on each of the lanes' families, with its
// command buffers.
static VkResult MakePools(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot)
{
    VkResult result = VK_SUCCESS;
    for (uint32_t p = 0; p < frames->poolCount && result == VK_SUCCESS; ++p)
    {
        const VkCommandPoolCreateInfo pool = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
            .queueFamilyIndex = frames->poolFamilies[p],
        };
        result = frames->api->vkCreateCommandPool(frames->device, &pool, nullptr,
                                                  &slot->commandPools[p]);
        const VkCommandBufferAllocateInfo buffer = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = slot->commandPools[p],
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = frames->partLimit,
        };
        if (result == VK_SUCCESS)
        {
            result = frames->api->vkAllocateCommandBuffers(frames->device, &buffer, slot->parts[p]);
        }
    }
    slot->commands = slot->parts[0][0];
    return result;
}

static VkResult MakeSlot(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot,
                         const mrhiDeviceBudgets* limits)
{
    VkResult result = MakePools(frames, slot);
    if (result == VK_SUCCESS)
    {
        result = MakeGuards(frames, slot);
    }
    if (result != VK_SUCCESS || limits->frameUploadBytes == 0)
    {
        return result;
    }
    VkMemoryPropertyFlags flags = 0;
    return MakeMapped(frames, limits->frameUploadBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0,
                      &slot->staging, &slot->stagingMemory, &slot->stagingBytes, &flags);
}

void mrhiVulkanFramesLanes(mrhiVulkanFrames* frames, const uint32_t families[MRHI_PASS_CLASSES])
{
    bool compute = families[mrhi_passAsyncCompute] != UINT32_MAX;
    bool transfer = families[mrhi_passTransfer] != UINT32_MAX;
    // A class without a queue of its own runs on the graphics lane, a
    // transfer pass on the compute lane where that is a queue of its own;
    // a split build gives each class its lane anyway, on the graphics
    // queue.
    frames->classLanes[mrhi_passGraphics] = 0;
    frames->classLanes[mrhi_passAsyncCompute] = compute || MRHI_VULKAN_SPLIT ? 1 : 0;
    frames->classLanes[mrhi_passTransfer] = transfer || MRHI_VULKAN_SPLIT ? 2 : compute ? 1 : 0;
    frames->laned = false;
    frames->poolCount = 0;
    for (uint32_t l = 0; l < MRHI_VULKAN_LANES; ++l)
    {
        uint32_t family = families[l] != UINT32_MAX ? families[l] : families[mrhi_passGraphics];
        frames->takes[l] = l == mrhi_passTransfer && transfer      ? mrhiVulkanTakesTransfer
                           : l == mrhi_passAsyncCompute && compute ? mrhiVulkanTakesCompute
                                                                   : mrhiVulkanTakesGraphics;
        frames->laned = frames->laned || frames->classLanes[l] != 0;
        // The lanes on one family share a pool.
        uint32_t pool = 0;
        while (pool < frames->poolCount && frames->poolFamilies[pool] != family)
        {
            ++pool;
        }
        if (pool == frames->poolCount)
        {
            frames->poolFamilies[frames->poolCount++] = family;
        }
        frames->lanePools[l] = pool;
    }
}

// Makes each lane's timeline semaphore, with more than one lane.
static VkResult MakeLanes(mrhiVulkanFrames* frames)
{
    const VkSemaphoreTypeCreateInfo timeline = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    const VkSemaphoreCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &timeline,
    };
    VkResult result = VK_SUCCESS;
    for (uint32_t l = 0; frames->laned && l < MRHI_VULKAN_LANES && result == VK_SUCCESS; ++l)
    {
        result = frames->api->vkCreateSemaphore(frames->device, &info, nullptr, &frames->lanes[l]);
    }
    return result;
}

mrhiResult mrhiVulkanFramesInit(mrhiVulkanFrames* frames, const mrhiDeviceBudgets* limits,
                                uint32_t widest)
{
    // Each indirect dispatch is a command record of the frame's.
    uint64_t dispatches = limits->frameCommandBytes / sizeof(mrhiCommand);
    frames->guardBytes = (dispatches > 0 ? dispatches : 1) * 3 * sizeof(uint32_t);
    VkResult result = MakeLanes(frames);
    if (result == VK_SUCCESS)
    {
        result = MakeGuard(frames);
    }
    for (uint32_t i = 0; i < frames->slotCount && result == VK_SUCCESS; ++i)
    {
        result = MakeSlot(frames, &frames->slots[i], limits);
    }
    if (result == VK_SUCCESS)
    {
        VkMemoryPropertyFlags flags = 0;
        uint8_t* zeros = nullptr;
        // A row of blocks of 16 bytes, the most a compressed block takes,
        // each at least 4 texels across.
        uint64_t row = ((uint64_t)widest + 3) / 4 * 16;
        frames->zeroBytes = row > MRHI_VULKAN_ZERO_BYTES ? row : MRHI_VULKAN_ZERO_BYTES;
        result =
            MakeMapped(frames, frames->zeroBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       0, &frames->zeros, &frames->zerosMemory, &zeros, &flags);
        if (zeros != nullptr)
        {
            memset(zeros, 0, frames->zeroBytes);
        }
    }
    if (result == VK_SUCCESS && limits->readbackBytes > 0)
    {
        VkMemoryPropertyFlags flags = 0;
        result =
            MakeMapped(frames, limits->readbackBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                       &frames->readback, &frames->readbackMemory, &frames->readbackBytes, &flags);
        frames->readbackSize = limits->readbackBytes;
        frames->readbackCoherent = (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
    }
    return result == VK_SUCCESS ? mrhi_success : mrhiVulkanStatus(result);
}

// Destroys a slot's transients and views, and resets its descriptor
// pools.
static void DropTransients(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot)
{
    for (uint32_t i = 0; i < slot->transients; ++i)
    {
        frames->api->vkDestroyImage(frames->device, slot->images[i], nullptr);
        frames->api->vkDestroyBuffer(frames->device, slot->buffers[i], nullptr);
        frames->api->vkFreeMemory(frames->device, slot->own[i], nullptr);
        slot->images[i] = VK_NULL_HANDLE;
        slot->buffers[i] = VK_NULL_HANDLE;
        slot->own[i] = VK_NULL_HANDLE;
    }
    slot->transients = 0;
    for (uint32_t i = 0; i < slot->viewCount; ++i)
    {
        frames->api->vkDestroyImageView(frames->device, slot->views[i], nullptr);
    }
    slot->viewCount = 0;
    slot->guardUsed = 0;
    for (uint32_t i = 0; i < slot->poolCount; ++i)
    {
        (void)frames->api->vkResetDescriptorPool(frames->device, slot->pools[i], 0);
    }
    slot->poolInUse = 0;
}

// Destroys a retired object for good.
static void Retire(mrhiVulkanFrames* frames, const mrhiVulkanRetire* retired)
{
    switch (retired->kind)
    {
    case mrhiVulkanRetiredBuffer:
        mrhiVulkanDestroyBuffer(frames->objects, retired->handle);
        break;
    case mrhiVulkanRetiredTexture:
        mrhiVulkanDestroyTexture(frames->objects, retired->handle);
        break;
    case mrhiVulkanRetiredView:
        mrhiVulkanDestroyView(frames->objects, retired->handle);
        break;
    case mrhiVulkanRetiredSampler:
        mrhiVulkanDestroySampler(frames->objects, retired->handle);
        break;
    case mrhiVulkanRetiredQuerySet:
        mrhiVulkanDestroyQuerySet(frames->objects, retired->handle);
        break;
    case mrhiVulkanRetiredHeap:
        mrhiVulkanDestroyHeap(frames->heaps, retired->handle);
        break;
    default:
        mrhiVulkanDestroyPipeline(frames->pipelines, retired->handle);
        break;
    }
}

// Retires the objects whose frame has finished: all of them with no
// frame left to wait for.
static void RetireUpTo(mrhiVulkanFrames* frames, uint64_t serial)
{
    while (frames->retireCount > 0 && frames->retire[frames->retireFirst].serial <= serial)
    {
        Retire(frames, &frames->retire[frames->retireFirst]);
        frames->retireFirst = (frames->retireFirst + 1) % frames->retireCapacity;
        --frames->retireCount;
    }
}

void mrhiVulkanRetireLater(mrhiVulkanFrames* frames, mrhiVulkanRetired kind, uint64_t handle)
{
    // Every handle waits at most once, so the queue never fills.
    MRHI_ASSERT(frames->retireCount < frames->retireCapacity);
    uint32_t at = (frames->retireFirst + frames->retireCount) % frames->retireCapacity;
    frames->retire[at] =
        (mrhiVulkanRetire){.serial = frames->submitted + 1, .handle = handle, .kind = kind};
    ++frames->retireCount;
}

void mrhiVulkanFramesDestroy(mrhiVulkanFrames* frames)
{
    RetireUpTo(frames, UINT64_MAX);
    for (uint32_t i = 0; i < frames->slotCount; ++i)
    {
        mrhiVulkanSlot* slot = &frames->slots[i];
        DropTransients(frames, slot);
        frames->api->vkFreeMemory(frames->device, slot->memory, nullptr);
        frames->api->vkDestroyBuffer(frames->device, slot->staging, nullptr);
        frames->api->vkFreeMemory(frames->device, slot->stagingMemory, nullptr);
        frames->api->vkDestroyBuffer(frames->device, slot->guards, nullptr);
        frames->api->vkFreeMemory(frames->device, slot->guardMemory, nullptr);
        for (uint32_t p = 0; p < frames->poolCount; ++p)
        {
            frames->api->vkDestroyCommandPool(frames->device, slot->commandPools[p], nullptr);
        }
        for (uint32_t p = 0; p < slot->poolCount; ++p)
        {
            frames->api->vkDestroyDescriptorPool(frames->device, slot->pools[p], nullptr);
        }
    }
    frames->api->vkDestroyBuffer(frames->device, frames->zeros, nullptr);
    frames->api->vkFreeMemory(frames->device, frames->zerosMemory, nullptr);
    frames->api->vkDestroyPipeline(frames->device, frames->guard, nullptr);
    frames->api->vkDestroyPipelineLayout(frames->device, frames->guardLayout, nullptr);
    frames->api->vkDestroyShaderModule(frames->device, frames->guardModule, nullptr);
    frames->api->vkDestroyBuffer(frames->device, frames->readback, nullptr);
    frames->api->vkFreeMemory(frames->device, frames->readbackMemory, nullptr);
    for (uint32_t l = 0; l < MRHI_VULKAN_LANES; ++l)
    {
        frames->api->vkDestroySemaphore(frames->device, frames->lanes[l], nullptr);
    }
}

// Makes a transient's object and reports its memory requirements.
static VkResult MakeTransient(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot, uint32_t index,
                              const mrhiDriverResource* resource, VkMemoryRequirements* needsOut)
{
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    VkResult result = VK_SUCCESS;
    if (resource->kind == mrhiDriverTransientBuffer)
    {
        const mrhiBufferDef def = {.size = resource->size, .usage = resource->usage};
        const VkBufferCreateInfo info = mrhiVulkanBufferOf(&def, frames->sharing);
        result = frames->api->vkCreateBuffer(frames->device, &info, nullptr, &slot->buffers[index]);
        const VkBufferMemoryRequirementsInfo2 query = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
            .buffer = slot->buffers[index]};
        if (result == VK_SUCCESS)
        {
            frames->api->vkGetBufferMemoryRequirements2(frames->device, &query, &needs);
        }
    }
    else
    {
        mrhiTextureDef def = *resource->texture;
        def.usage = resource->usage;
        mrhiVulkanImage image;
        mrhiVulkanImageOf(&def, frames->depthStencil, frames->sharing, &image);
        result =
            frames->api->vkCreateImage(frames->device, &image.info, nullptr, &slot->images[index]);
        const VkImageMemoryRequirementsInfo2 query = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
            .image = slot->images[index]};
        if (result == VK_SUCCESS)
        {
            frames->api->vkGetImageMemoryRequirements2(frames->device, &query, &needs);
        }
    }
    *needsOut = needs.memoryRequirements;
    return result;
}

static VkResult Bind(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot, uint32_t index,
                     VkDeviceMemory memory, VkDeviceSize offset)
{
    return slot->buffers[index] != VK_NULL_HANDLE
               ? frames->api->vkBindBufferMemory(frames->device, slot->buffers[index], memory,
                                                 offset)
               : frames->api->vkBindImageMemory(frames->device, slot->images[index], memory,
                                                offset);
}

// Gives a target the core placed nowhere memory of its own, lazily
// allocated as a tile GPU keeps it on chip.
static VkResult OnChip(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot, uint32_t index,
                       const VkMemoryRequirements* needs)
{
    uint32_t type = mrhiVulkanMemoryType(frames->memory, needs->memoryTypeBits,
                                         VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT, 0, 0);
    const VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = needs->size,
        .memoryTypeIndex = type,
    };
    VkResult result =
        type == UINT32_MAX
            ? VK_ERROR_FEATURE_NOT_PRESENT
            : frames->api->vkAllocateMemory(frames->device, &info, nullptr, &slot->own[index]);
    return result == VK_SUCCESS ? Bind(frames, slot, index, slot->own[index], 0) : result;
}

// Makes the slot's block hold a frame's placed transients: kept when
// its type suits them all and it is large enough.
static VkResult Reserve(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot, uint32_t types,
                        VkDeviceSize bytes)
{
    uint32_t type = mrhiVulkanMemoryType(frames->memory, types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                         0, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    if (type == UINT32_MAX)
    {
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    if (slot->memory != VK_NULL_HANDLE && slot->memoryType == type && slot->memoryBytes >= bytes)
    {
        return VK_SUCCESS;
    }
    frames->api->vkFreeMemory(frames->device, slot->memory, nullptr);
    slot->memory = VK_NULL_HANDLE;
    slot->memoryBytes = 0;
    const VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = bytes,
        .memoryTypeIndex = type,
    };
    VkResult result = frames->api->vkAllocateMemory(frames->device, &info, nullptr, &slot->memory);
    if (result == VK_SUCCESS)
    {
        slot->memoryBytes = bytes;
        slot->memoryType = type;
    }
    return result;
}

// Makes a frame's transients in the slot and binds them where the core
// placed them.
static VkResult MakeTransients(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot,
                               const mrhiDriverFrame* frame)
{
    slot->transients = frame->resourceCount;
    uint32_t types = UINT32_MAX;
    VkResult result = VK_SUCCESS;
    for (uint32_t i = 0; i < frame->resourceCount && result == VK_SUCCESS; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        bool transient = resource->kind == mrhiDriverTransientTexture ||
                         resource->kind == mrhiDriverTransientBuffer;
        if (!transient || !resource->needed)
        {
            continue;
        }
        VkMemoryRequirements needs;
        result = MakeTransient(frames, slot, i, resource, &needs);
        if (result == VK_SUCCESS && resource->memoryBytes == 0)
        {
            result = OnChip(frames, slot, i, &needs);
        }
        types &= resource->memoryBytes > 0 ? needs.memoryTypeBits : UINT32_MAX;
    }
    if (result != VK_SUCCESS || frame->memoryBytes == 0)
    {
        return result;
    }
    result = Reserve(frames, slot, types, frame->memoryBytes);
    for (uint32_t i = 0; i < frame->resourceCount && result == VK_SUCCESS; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        bool placed = (slot->buffers[i] != VK_NULL_HANDLE || slot->images[i] != VK_NULL_HANDLE) &&
                      resource->memoryBytes > 0;
        result = placed ? Bind(frames, slot, i, slot->memory, resource->memoryOffset) : result;
    }
    return result;
}

// A timeline semaphore's value, waited for or signalled at any stage.
static VkSemaphoreSubmitInfo Value(VkSemaphore semaphore, uint64_t value)
{
    return (VkSemaphoreSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = semaphore,
        .value = value,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
}

// A batch's submission, its lanes' waits and signal in the slot's room
// for its semaphores.
static VkSubmitInfo2 SubmitOf(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot, uint32_t index)
{
    const mrhiVulkanBatch* batch = &slot->batches[index];
    VkSemaphoreSubmitInfo* waits = &slot->semaphores[(size_t)index * (MRHI_VULKAN_LANES + 1)];
    uint32_t waitCount = 0;
    for (uint32_t l = 0; l < MRHI_VULKAN_LANES; ++l)
    {
        if (batch->waits[l] != 0)
        {
            waits[waitCount++] = Value(frames->lanes[l], batch->waits[l]);
        }
    }
    VkSemaphoreSubmitInfo* signal = waits + MRHI_VULKAN_LANES;
    *signal = Value(frames->lanes[batch->lane], batch->signal);
    return (VkSubmitInfo2){
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = waitCount,
        .pWaitSemaphoreInfos = waits,
        .commandBufferInfoCount = batch->submitCount,
        .pCommandBufferInfos = &slot->submits[batch->firstSubmit],
        .signalSemaphoreInfoCount = batch->signal != 0 ? 1 : 0,
        .pSignalSemaphoreInfos = signal,
    };
}

// The value a submission signals on a semaphore, 0 for none.
[[maybe_unused]] static uint64_t SignalOn(const VkSubmitInfo2* info, VkSemaphore semaphore)
{
    for (uint32_t i = 0; i < info->signalSemaphoreInfoCount; ++i)
    {
        if (info->pSignalSemaphoreInfos[i].semaphore == semaphore)
        {
            return info->pSignalSemaphoreInfos[i].value;
        }
    }
    return 0;
}

// Whether a submission waits on a semaphore for a value at least the one
// given.
MRHI_NODISCARD [[maybe_unused]] static bool WaitsOn(const VkSubmitInfo2* info,
                                                    VkSemaphore semaphore, uint64_t value)
{
    for (uint32_t i = 0; i < info->waitSemaphoreInfoCount; ++i)
    {
        const VkSemaphoreSubmitInfo* wait = &info->pWaitSemaphoreInfos[i];
        if (wait->semaphore == semaphore && wait->value >= value)
        {
            return true;
        }
    }
    return false;
}

// Whether the submissions hold every edge of the frame view between
// lanes: a pass that follows a pass of another lane, by its waitFor or as
// the pass of its class before it, is in a batch that waits for the value
// the followed pass's batch, submitted before it, signals. Worked out
// again from the passes' waitFor, their lanes and the submissions
// themselves, apart from the batches' own waits; only an assertion calls
// it.
MRHI_NODISCARD [[maybe_unused]] static bool HoldsFollows(const mrhiVulkanFrames* frames,
                                                         const mrhiVulkanSlot* slot,
                                                         const mrhiDriverFrame* frame)
{
    uint32_t lastOf[MRHI_PASS_CLASSES] = {0};
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        uint32_t held = frames->passBatches[pass->id.index1];
        for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
        {
            uint32_t followed =
                c < MRHI_PASS_CLASSES ? pass->waitFor[c].index1 : lastOf[pass->passClass];
            if (followed == 0 || frames->passLanes[followed] == frames->passLanes[pass->id.index1])
            {
                continue;
            }
            VkSemaphore lane = frames->lanes[frames->passLanes[followed]];
            uint32_t earlier = frames->passBatches[followed];
            uint64_t value = earlier == 0 ? 0 : SignalOn(&slot->infos[earlier - 1], lane);
            if (earlier >= held || value == 0 || !WaitsOn(&slot->infos[held - 1], lane, value))
            {
                return false;
            }
        }
        lastOf[pass->passClass] = pass->id.index1;
    }
    return true;
}

// Submits the batches in order, each run of batches on one queue in one
// call. Should a call fail after others were accepted, waits for the
// queues that took them before answering, so that the frame's objects
// may go: those batches wait only for batches submitted before them, so
// they finish.
static VkResult SubmitRuns(mrhiVulkanFrames* frames, const mrhiVulkanSlot* slot)
{
    VkResult result = VK_SUCCESS;
    bool took[MRHI_VULKAN_LANES] = {false};
    uint32_t first = 0;
    while (first < slot->batchCount && result == VK_SUCCESS)
    {
        VkQueue queue = frames->queues[slot->batches[first].lane];
        uint32_t end = first + 1;
        while (end < slot->batchCount && frames->queues[slot->batches[end].lane] == queue)
        {
            ++end;
        }
        result =
            frames->api->vkQueueSubmit2(queue, end - first, &slot->infos[first], VK_NULL_HANDLE);
        uint32_t lane = slot->batches[first].lane;
        took[lane] = took[lane] || result == VK_SUCCESS;
        first = end;
    }
    for (uint32_t l = 0; result != VK_SUCCESS && l < MRHI_VULKAN_LANES; ++l)
    {
        if (took[l])
        {
            (void)frames->api->vkQueueWaitIdle(frames->queues[l]);
        }
    }
    return result;
}

// Puts a frame's shared textures' turns after the first waits and
// signals given: the values their timelines reached when the core
// imported them, and those a hand-over signals. Their counts.
static void ShareTurns(const mrhiVulkanFrames* frames, const mrhiDriverFrame* frame, uint32_t first,
                       uint32_t* waitsOut, uint32_t* signalsOut)
{
    mrhiVulkanSwapchains* swapchains = frames->swapchains;
    uint32_t waits = 0;
    uint32_t signals = 0;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (resource->sharedWait == 0 && resource->sharedSignal == 0)
        {
            continue;
        }
        VkSemaphore timeline = frames->objects->textures[resource->handle - 1].timeline;
        MRHI_ASSERT(resource->kind == mrhiDriverDeviceTexture && timeline != VK_NULL_HANDLE);
        if (resource->sharedWait != 0)
        {
            swapchains->waits[first + waits++] = Value(timeline, resource->sharedWait);
        }
        if (resource->sharedSignal != 0)
        {
            swapchains->signals[first + signals++] = Value(timeline, resource->sharedSignal);
        }
    }
    *waitsOut = waits;
    *signalsOut = signals;
}

// Submits a recorded frame's batches to their lanes' queues. The first,
// on the graphics queue, waits for its surface images' acquires, its
// shared textures' turns, and the frame that used its slot before it:
// the host saw that frame finish before reusing the slot's memory, and
// the turns begin before the core imports them, so those waits cost the
// GPU nothing, but they put the reuse and the other device's work in the
// queue's own order, where synchronization validation sees them. The
// last, on the graphics queue too, signals the frame's serial, its
// images' presents and its hand-overs, all at once, so that the core
// sees a hand-over by the time it sees the frame finish. Each also waits
// for and signals its lanes' values.
static VkResult SubmitBatches(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot,
                              const mrhiDriverFrame* frame)
{
    mrhiVulkanSwapchains* swapchains = frames->swapchains;
    uint32_t images = mrhiVulkanPresentSemaphores(swapchains, frame, frames->submitted + 1);
    uint32_t turns = 0;
    uint32_t handOvers = 0;
    ShareTurns(frames, frame, images + 1, &turns, &handOvers);
    bool reused = frames->submitted >= frames->slotCount;
    swapchains->waits[0] =
        Value(frames->timeline, reused ? frames->submitted + 1 - frames->slotCount : 0);
    swapchains->signals[0] = Value(frames->timeline, frames->submitted + 1);
    for (uint32_t i = 0; i < slot->batchCount; ++i)
    {
        slot->infos[i] = SubmitOf(frames, slot, i);
    }
    // The first batch waits for no lane: with one lane it is the frame's
    // one batch, with more the query resets every lane waits for. The last,
    // on the first lane, signals nothing a later batch waits for.
    VkSubmitInfo2* first = &slot->infos[0];
    VkSubmitInfo2* last = &slot->infos[slot->batchCount - 1];
    MRHI_ASSERT(first->waitSemaphoreInfoCount == 0);
    first->waitSemaphoreInfoCount = images + turns + (reused ? 1 : 0);
    first->pWaitSemaphoreInfos = reused ? swapchains->waits : swapchains->waits + 1;
    last->signalSemaphoreInfoCount = images + 1 + handOvers;
    last->pSignalSemaphoreInfos = swapchains->signals;
    MRHI_ASSERT(HoldsFollows(frames, slot, frame));
    return SubmitRuns(frames, slot);
}

// Records a frame into its slot's batches and submits them, the last
// signalling its serial.
static VkResult Run(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot, const mrhiDriverFrame* frame,
                    mrhiResult* statusOut, mrhiDiagnosticCode* budgetOut)
{
    VkResult result = VK_SUCCESS;
    for (uint32_t p = 0; p < frames->poolCount; ++p)
    {
        VkResult reset = frames->api->vkResetCommandPool(frames->device, slot->commandPools[p], 0);
        result = result == VK_SUCCESS ? reset : result;
        slot->partsUsed[p] = 0;
    }
    slot->submitCount = 0;
    slot->batchCount = 0;
    *statusOut = mrhi_success;
    if (result == VK_SUCCESS)
    {
        *statusOut = mrhiVulkanRecord(frames, slot, frame, &result, budgetOut);
    }
    else
    {
        // The slot's command buffers could not be reset.
        *budgetOut = mrhi_diagnosticSubmitCommandLists;
    }
    if (result != VK_SUCCESS || *statusOut != mrhi_success)
    {
        return result;
    }
    return SubmitBatches(frames, slot, frame);
}

mrhiResult mrhiVulkanSubmit(mrhiVulkanFrames* frames, const mrhiDriverFrame* frame, uint64_t tag,
                            mrhiDiagnosticCode* budgetOut)
{
    if (frames->lost)
    {
        return mrhi_errorDeviceLost;
    }
    mrhiVulkanSlot* slot = &frames->slots[frames->submitted % frames->slotCount];
    MRHI_ASSERT(slot->tag == 0 && tag != 0);
    VkResult result = MakeTransients(frames, slot, frame);
    if (result == VK_SUCCESS && frame->stagingBytes > 0)
    {
        memcpy(slot->stagingBytes, frame->staging, frame->stagingBytes);
    }
    mrhiResult status = mrhi_success;
    mrhiDiagnosticCode budget = 0;
    if (result == VK_SUCCESS)
    {
        result = Run(frames, slot, frame, &status, &budget);
    }
    if (result != VK_SUCCESS || status != mrhi_success)
    {
        DropTransients(frames, slot);
        slot->readbackCount = 0;
        frames->lost = result == VK_ERROR_DEVICE_LOST;
        // A recording names what ran out; Vulkan itself runs out of
        // memory.
        status = status != mrhi_success ? status : mrhiVulkanStatus(result);
        if (status == mrhi_errorCapacity)
        {
            *budgetOut = budget != 0 ? budget : mrhi_diagnosticSubmitMemory;
        }
        return status;
    }
    ++frames->submitted;
    slot->serial = frames->submitted;
    slot->tag = tag;
    slot->ring = frame->readbackRing;
    // A present's own results reach the program at the next acquire;
    // only a lost device ends the frame here.
    frames->lost = !mrhiVulkanPresent(frames->swapchains);
    return mrhi_success;
}

// Copies a finished frame's readbacks into the core's ring.
static void FillReadbacks(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot)
{
    for (uint32_t i = 0; i < slot->readbackCount; ++i)
    {
        const mrhiVulkanRange* range = &slot->readbacks[i];
        if (!frames->readbackCoherent)
        {
            VkDeviceSize first = range->offset & ~(frames->atom - 1);
            VkDeviceSize end =
                (range->offset + range->size + frames->atom - 1) & ~(frames->atom - 1);
            const VkMappedMemoryRange mapped = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = frames->readbackMemory,
                .offset = first,
                .size = end < frames->readbackSize ? end - first : VK_WHOLE_SIZE,
            };
            (void)frames->api->vkInvalidateMappedMemoryRanges(frames->device, 1, &mapped);
        }
        memcpy(slot->ring + range->offset, frames->readbackBytes + range->offset, range->size);
    }
    slot->readbackCount = 0;
}

size_t mrhiVulkanPollFrames(mrhiVulkanFrames* frames, mrhiDriverEvent* events, size_t capacity)
{
    if (frames->lost || capacity == 0)
    {
        return 0;
    }
    uint64_t done = 0;
    VkResult result =
        frames->api->vkGetSemaphoreCounterValue(frames->device, frames->timeline, &done);
    if (result != VK_SUCCESS)
    {
        frames->lost = true;
        events[0] = (mrhiDriverEvent){.tag = 0, .outcome = mrhi_errorDeviceLost};
        return 1;
    }
    size_t moved = 0;
    while (moved < capacity && frames->finished < frames->submitted && frames->finished < done)
    {
        mrhiVulkanSlot* slot = &frames->slots[frames->finished % frames->slotCount];
        FillReadbacks(frames, slot);
        DropTransients(frames, slot);
        RetireUpTo(frames, slot->serial);
        events[moved++] = (mrhiDriverEvent){.tag = slot->tag, .outcome = mrhi_success};
        slot->tag = 0;
        ++frames->finished;
    }
    return moved;
}

bool mrhiVulkanWaitFrame(mrhiVulkanFrames* frames, uint64_t tag, uint64_t timeoutNs)
{
    for (uint32_t i = 0; i < frames->slotCount; ++i)
    {
        if (frames->slots[i].tag == tag)
        {
            const VkSemaphoreWaitInfo wait = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
                .semaphoreCount = 1,
                .pSemaphores = &frames->timeline,
                .pValues = &frames->slots[i].serial,
            };
            return frames->api->vkWaitSemaphores(frames->device, &wait, timeoutNs) == VK_SUCCESS;
        }
    }
    MRHI_ASSERT(false);
    return false;
}
