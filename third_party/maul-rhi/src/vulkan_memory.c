// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device's memory for its objects (vulkan_memory.h):
// device-local pools of 64 MiB blocks, or an eighth of the heap if
// smaller.

#include "vulkan_memory.h"

#include "block_plan.h"
#include "invariant.h"
#include "vulkan_refusal.h"

// The most bytes a block takes.
#define BLOCK_BYTES (UINT64_C(64) << 20)

void mrhiVulkanMemoryCounts(mrhiLayout* layout, uint64_t objects, uint32_t* blocksOut,
                            uint32_t* nodesOut)
{
    // A block but one empty one a pool and the kept ones holds an
    // allocation; a block's free range and each allocation's used and split
    // ranges take a node each.
    *blocksOut =
        mrhiLayoutPlus32(layout, objects, 2 * VK_MAX_MEMORY_TYPES + MRHI_VULKAN_KEPT_BLOCKS);
    *nodesOut = mrhiLayoutPlus32(layout, mrhiLayoutTimes32(layout, 3, objects), *blocksOut);
}

void mrhiVulkanMemoryInit(mrhiVulkanMemory* memory, const mrhiVulkanDevice* api, VkDevice device,
                          const VkPhysicalDeviceMemoryProperties* properties, mrhiVulkanPool* pools,
                          mrhiVulkanBlock* blocks, uint32_t blockCapacity, mrhiTlsfNode* nodes,
                          uint32_t nodeCapacity)
{
    *memory = (mrhiVulkanMemory){
        .api = api,
        .device = device,
        .properties = *properties,
        .pools = pools,
        .blocks = blocks,
        .blockCapacity = blockCapacity,
    };
    for (uint32_t i = 0; i < 2 * VK_MAX_MEMORY_TYPES; ++i)
    {
        pools[i].blocks = 0;
        pools[i].empty = 0;
        pools[i].keptBlocks = 0;
        pools[i].usedBytes = 0;
        mrhiTlsfInit(&pools[i].ranges);
    }
    for (uint32_t i = 0; i < blockCapacity; ++i)
    {
        blocks[i] = (mrhiVulkanBlock){0};
    }
    mrhiTlsfNodesInit(&memory->nodes, nodes, nodeCapacity);
}

uint32_t mrhiVulkanMemoryType(const VkPhysicalDeviceMemoryProperties* properties, uint32_t allowed,
                              VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred,
                              VkMemoryPropertyFlags avoided)
{
    uint32_t fallback = UINT32_MAX;
    for (uint32_t i = 0; i < properties->memoryTypeCount; ++i)
    {
        VkMemoryPropertyFlags flags = properties->memoryTypes[i].propertyFlags;
        if ((allowed & (1u << i)) == 0 || (flags & required) != required)
        {
            continue;
        }
        if ((flags & preferred) == preferred && (flags & avoided) == 0)
        {
            return i;
        }
        fallback = fallback == UINT32_MAX ? i : fallback;
    }
    return fallback;
}

static VkDeviceSize BlockBytes(const mrhiVulkanMemory* memory, uint32_t type)
{
    const VkPhysicalDeviceMemoryProperties* properties = &memory->properties;
    VkDeviceSize eighth = properties->memoryHeaps[properties->memoryTypes[type].heapIndex].size / 8;
    return eighth < BLOCK_BYTES ? eighth : BLOCK_BYTES;
}

// What the system lets the process use of a heap, and what it uses: zeros
// where it does not tell.
static void ReadBudget(const mrhiVulkanMemory* memory, uint32_t heap, VkDeviceSize* budgetOut,
                       VkDeviceSize* usedOut)
{
    *budgetOut = 0;
    *usedOut = 0;
    if (memory->readBudget == nullptr)
    {
        return;
    }
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, .pNext = &budget};
    memory->readBudget(memory->physical, &properties);
    *budgetOut = budget.heapBudget[heap];
    *usedOut = budget.heapUsage[heap];
}

// Adds a block to a pool: mrhi_errorMemory when there is none.
static mrhiResult AddBlock(mrhiVulkanMemory* memory, uint32_t pool, uint32_t type,
                           VkDeviceSize bytes)
{
    uint32_t slot = 0;
    while (slot < memory->blockCapacity && memory->blocks[slot].memory != VK_NULL_HANDLE)
    {
        ++slot;
    }
    MRHI_ASSERT(slot < memory->blockCapacity);
    const VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = bytes,
        .memoryTypeIndex = type,
    };
    VkDeviceMemory block = VK_NULL_HANDLE;
    VkResult result = memory->api->vkAllocateMemory(memory->device, &info, nullptr, &block);
    if (result != VK_SUCCESS)
    {
        return mrhiVulkanStatus(result);
    }
    // The node store is sized for every block the table holds.
    if (mrhiTlsfAddBlock(&memory->pools[pool].ranges, &memory->nodes, slot, bytes) == 0)
    {
        memory->api->vkFreeMemory(memory->device, block, nullptr);
        return mrhi_errorCapacity;
    }
    memory->blocks[slot] = (mrhiVulkanBlock){.memory = block, .pool = pool};
    ++memory->pools[pool].blocks;
    ++memory->pools[pool].empty;
    return mrhi_success;
}

// Takes a range of a pool, adding a block when none fits.
static mrhiResult Suballocate(mrhiVulkanMemory* memory, uint32_t pool, uint32_t type,
                              const VkMemoryRequirements* needs,
                              mrhiVulkanAllocation* allocationOut)
{
    mrhiTlsf* ranges = &memory->pools[pool].ranges;
    uint32_t block = 0;
    VkDeviceSize offset = 0;
    uint32_t node =
        mrhiTlsfAllocate(ranges, &memory->nodes, needs->size, needs->alignment, &block, &offset);
    if (node == 0)
    {
        mrhiResult status = AddBlock(memory, pool, type, BlockBytes(memory, type));
        if (status != mrhi_success)
        {
            return status;
        }
        node = mrhiTlsfAllocate(ranges, &memory->nodes, needs->size, needs->alignment, &block,
                                &offset);
        MRHI_ASSERT(node != 0);
    }
    memory->pools[pool].empty -= memory->blocks[block].objects == 0 ? 1 : 0;
    ++memory->blocks[block].objects;
    memory->pools[pool].usedBytes += memory->nodes.nodes[node - 1].size;
    *allocationOut = (mrhiVulkanAllocation){
        .memory = memory->blocks[block].memory,
        .offset = offset,
        .node = node,
        .pool = pool,
    };
    return mrhi_success;
}

// Gives a buffer or image memory of its own.
static mrhiResult Dedicate(mrhiVulkanMemory* memory, VkBuffer buffer, VkImage image, uint32_t type,
                           VkDeviceSize bytes, mrhiVulkanAllocation* allocationOut)
{
    const VkMemoryDedicatedAllocateInfo dedicated = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .image = image,
        .buffer = buffer,
    };
    const VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &dedicated,
        .allocationSize = bytes,
        .memoryTypeIndex = type,
    };
    *allocationOut = (mrhiVulkanAllocation){0};
    VkResult result =
        memory->api->vkAllocateMemory(memory->device, &info, nullptr, &allocationOut->memory);
    return result == VK_SUCCESS ? mrhi_success : mrhiVulkanStatus(result);
}

mrhiResult mrhiVulkanPlace(mrhiVulkanMemory* memory, VkBuffer buffer, VkImage image,
                           mrhiVulkanAllocation* allocationOut)
{
    VkMemoryDedicatedRequirements alone = {.sType =
                                               VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,
                                   .pNext = &alone};
    if (buffer != VK_NULL_HANDLE)
    {
        const VkBufferMemoryRequirementsInfo2 info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, .buffer = buffer};
        memory->api->vkGetBufferMemoryRequirements2(memory->device, &info, &needs);
    }
    else
    {
        const VkImageMemoryRequirementsInfo2 info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = image};
        memory->api->vkGetImageMemoryRequirements2(memory->device, &info, &needs);
    }
    const VkMemoryRequirements* size = &needs.memoryRequirements;
    // No bytes, or an alignment not a power of two, would place it over
    // another: the implementation has failed.
    if (size->size == 0 || size->alignment == 0 || (size->alignment & (size->alignment - 1)) != 0)
    {
        return mrhi_errorPlatform;
    }
    uint32_t type = mrhiVulkanMemoryType(&memory->properties, size->memoryTypeBits,
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    if (type == UINT32_MAX)
    {
        return mrhi_errorPlatform;
    }
    uint32_t pool = 2 * type + (buffer != VK_NULL_HANDLE ? mrhiVulkanBuffers : mrhiVulkanTextures);
    bool apart = alone.prefersDedicatedAllocation || alone.requiresDedicatedAllocation ||
                 size->size > BlockBytes(memory, type) / 2;
    mrhiResult status =
        apart ? mrhi_errorMemory : Suballocate(memory, pool, type, size, allocationOut);
    // Where the system refuses a block, its own bytes may still fit.
    if (status == mrhi_errorMemory)
    {
        status = Dedicate(memory, buffer, image, type, size->size, allocationOut);
    }
    if (status != mrhi_success)
    {
        return status;
    }
    allocationOut->pool = pool;
    VkResult result =
        buffer != VK_NULL_HANDLE
            ? memory->api->vkBindBufferMemory(memory->device, buffer, allocationOut->memory,
                                              allocationOut->offset)
            : memory->api->vkBindImageMemory(memory->device, image, allocationOut->memory,
                                             allocationOut->offset);
    if (result != VK_SUCCESS)
    {
        mrhiVulkanRelease(memory, allocationOut);
        return mrhiVulkanStatus(result);
    }
    return mrhi_success;
}

// Frees an empty block by its free node.
static void FreeBlock(mrhiVulkanMemory* memory, mrhiVulkanPool* pool, uint32_t node)
{
    mrhiVulkanBlock* block = &memory->blocks[memory->nodes.nodes[node - 1].block];
    mrhiTlsfRemoveBlock(&pool->ranges, &memory->nodes, node);
    memory->api->vkFreeMemory(memory->device, block->memory, nullptr);
    *block = (mrhiVulkanBlock){0};
    --pool->blocks;
}

void mrhiVulkanRelease(mrhiVulkanMemory* memory, const mrhiVulkanAllocation* allocation)
{
    if (allocation->node == 0)
    {
        memory->api->vkFreeMemory(memory->device, allocation->memory, nullptr);
        return;
    }
    mrhiVulkanPool* pool = &memory->pools[allocation->pool];
    pool->usedBytes -= memory->nodes.nodes[allocation->node - 1].size;
    uint32_t node = mrhiTlsfFree(&pool->ranges, &memory->nodes, allocation->node);
    if (--memory->blocks[memory->nodes.nodes[node - 1].block].objects > 0)
    {
        return;
    }
    MRHI_ASSERT(mrhiTlsfIsBlockEmpty(&memory->nodes, node));
    if (pool->empty > 0 && pool->blocks > pool->keptBlocks)
    {
        FreeBlock(memory, pool, node);
        return;
    }
    ++pool->empty;
}

// Frees as many of a pool's empty blocks.
static void GiveBlocks(mrhiVulkanMemory* memory, mrhiVulkanPool* pool, VkDeviceSize size,
                       uint32_t count)
{
    MRHI_ASSERT(count <= pool->empty);
    for (; count > 0; --count)
    {
        // Only an empty block has a range as long as itself.
        uint32_t block = 0;
        uint64_t offset = 0;
        uint32_t whole = mrhiTlsfAllocate(&pool->ranges, &memory->nodes, size, 1, &block, &offset);
        MRHI_ASSERT(whole != 0);
        FreeBlock(memory, pool, mrhiTlsfFree(&pool->ranges, &memory->nodes, whole));
        --pool->empty;
    }
}

mrhiResult mrhiVulkanKeepBlocks(mrhiVulkanMemory* memory, const uint64_t bytes[MRHI_BLOCK_KINDS])
{
    uint32_t types[MRHI_BLOCK_KINDS];
    uint32_t heaps[MRHI_BLOCK_KINDS];
    VkDeviceSize sizes[MRHI_BLOCK_KINDS];
    int64_t room[MRHI_BLOCK_KINDS];
    mrhiBlockCount counts[MRHI_BLOCK_KINDS];
    for (uint32_t i = 0; i < MRHI_BLOCK_KINDS; ++i)
    {
        types[i] = mrhiVulkanMemoryType(&memory->properties, memory->keptTypes[i],
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        if (types[i] == UINT32_MAX)
        {
            return mrhi_errorPlatform;
        }
        heaps[i] = memory->properties.memoryTypes[types[i]].heapIndex;
        sizes[i] = BlockBytes(memory, types[i]);
        VkDeviceSize budget = 0;
        VkDeviceSize used = 0;
        ReadBudget(memory, heaps[i], &budget, &used);
        room[i] = mrhiBlockRoom(budget, used, sizes[i]);
        const mrhiVulkanPool* pool = &memory->pools[2 * types[i] + i];
        counts[i] = (mrhiBlockCount){
            .held = pool->blocks,
            .used = pool->blocks - pool->empty,
            .kept = pool->keptBlocks,
            .asked = mrhiBlocksOf(bytes[i], sizes[i]),
        };
    }
    mrhiBlockStep steps[MRHI_BLOCK_KINDS];
    mrhiPlanBlocks(counts, MRHI_VULKAN_KEPT_BLOCKS, room, heaps[0] != heaps[1], steps);
    for (uint32_t i = 0; i < MRHI_BLOCK_KINDS; ++i)
    {
        GiveBlocks(memory, &memory->pools[2 * types[i] + i], sizes[i], steps[i].give);
    }
    bool full = mrhiBlocksPast(counts, MRHI_VULKAN_KEPT_BLOCKS);
    bool all = true;
    mrhiResult status = mrhi_success;
    for (uint32_t i = 0; i < MRHI_BLOCK_KINDS; ++i)
    {
        uint32_t from = 2 * types[i] + i;
        uint32_t missing = steps[i].make;
        while (missing > 0 && status == mrhi_success)
        {
            status = AddBlock(memory, from, types[i], sizes[i]);
            missing -= status == mrhi_success ? 1 : 0;
        }
        memory->pools[from].keptBlocks = steps[i].keep - missing;
        all = all && memory->pools[from].keptBlocks == counts[i].asked;
    }
    return status != mrhi_success ? status
           : all                  ? mrhi_success
           : full                 ? mrhi_errorCapacity
                                  : mrhi_errorMemory;
}

void mrhiVulkanReportMemory(const mrhiVulkanMemory* memory, mrhiDeviceMemory* memoryOut)
{
    uint32_t type = mrhiVulkanMemoryType(&memory->properties, memory->keptTypes[mrhiVulkanTextures],
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    if (type != UINT32_MAX)
    {
        ReadBudget(memory, memory->properties.memoryTypes[type].heapIndex, &memoryOut->budgetBytes,
                   &memoryOut->usedBytes);
    }
    for (uint32_t i = 0; i < memory->properties.memoryTypeCount; ++i)
    {
        const mrhiVulkanPool* buffers = &memory->pools[2 * i + mrhiVulkanBuffers];
        const mrhiVulkanPool* textures = &memory->pools[2 * i + mrhiVulkanTextures];
        VkDeviceSize size = BlockBytes(memory, i);
        memoryOut->bufferBlockBytes += buffers->blocks * size;
        memoryOut->bufferUsedBytes += buffers->usedBytes;
        memoryOut->textureBlockBytes += textures->blocks * size;
        memoryOut->textureUsedBytes += textures->usedBytes;
    }
}

void mrhiVulkanMemoryDestroy(mrhiVulkanMemory* memory)
{
    for (uint32_t i = 0; i < memory->blockCapacity; ++i)
    {
        if (memory->blocks[i].memory != VK_NULL_HANDLE)
        {
            memory->api->vkFreeMemory(memory->device, memory->blocks[i].memory, nullptr);
            memory->blocks[i] = (mrhiVulkanBlock){0};
        }
    }
}
