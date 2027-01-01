// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device's memory for its objects: pools per memory type and
// kind (buffers apart from textures, so that bufferImageGranularity
// never applies) suballocated with TLSF from blocks, and dedicated
// allocations for what the driver wants alone or is over half a block.
// Its bookkeeping lies in arrays the device sizes from its limits when
// it is made.

#ifndef MAUL_RHI_SRC_VULKAN_MEMORY_H
#define MAUL_RHI_SRC_VULKAN_MEMORY_H

#include "allocator.h"
#include "tlsf.h"
#include "vulkan_api.h"

#include "maul-rhi/device.h"

// The most blocks a program can have kept ahead: 32 GiB of 64 MiB each.
#define MRHI_VULKAN_KEPT_BLOCKS 512

// What a pool holds.
typedef enum mrhiVulkanKind
{
    mrhiVulkanBuffers = 0,
    mrhiVulkanTextures = 1,
} mrhiVulkanKind;

// A pool: its free ranges, its blocks, how many of them hold nothing, how
// many it keeps even so, and the bytes its objects take.
typedef struct mrhiVulkanPool
{
    mrhiTlsf ranges;
    uint32_t blocks;
    uint32_t empty;
    uint32_t keptBlocks;
    VkDeviceSize usedBytes;
} mrhiVulkanPool;

// A block of device memory, or an unused entry (memory VK_NULL_HANDLE).
typedef struct mrhiVulkanBlock
{
    VkDeviceMemory memory;
    uint32_t pool;
    // How many objects lie in it.
    uint32_t objects;
} mrhiVulkanBlock;

// Where an object's memory lies; node 0 marks a dedicated allocation.
typedef struct mrhiVulkanAllocation
{
    VkDeviceMemory memory;
    VkDeviceSize offset;
    uint32_t node;
    uint32_t pool;
} mrhiVulkanAllocation;

typedef struct mrhiVulkanMemory
{
    const mrhiVulkanDevice* api;
    VkDevice device;
    // What reads the memory's budget, VK_NULL_HANDLE where the adapter
    // does not tell it.
    PFN_vkGetPhysicalDeviceMemoryProperties2 readBudget;
    VkPhysicalDevice physical;
    VkPhysicalDeviceMemoryProperties properties;
    // By kind, the types a plain buffer and a sampled texture may take,
    // which the blocks kept ahead are of.
    uint32_t keptTypes[2];
    // Two per memory type, by mrhiVulkanKind.
    mrhiVulkanPool* pools;
    mrhiVulkanBlock* blocks;
    uint32_t blockCapacity;
    mrhiTlsfNodes nodes;
} mrhiVulkanMemory;

// The bookkeeping a device with room for objects buffers and textures
// needs: blocks, and TLSF nodes, counted in 32 bits; counts past them
// mark the layout as overflowing.
void mrhiVulkanMemoryCounts(mrhiLayout* layout, uint64_t objects, uint32_t* blocksOut,
                            uint32_t* nodesOut);

// Sets up a device's memory over its arrays: pools for 2 *
// VK_MAX_MEMORY_TYPES, blocks and nodes as mrhiVulkanMemoryCounts says.
void mrhiVulkanMemoryInit(mrhiVulkanMemory* memory, const mrhiVulkanDevice* api, VkDevice device,
                          const VkPhysicalDeviceMemoryProperties* properties, mrhiVulkanPool* pools,
                          mrhiVulkanBlock* blocks, uint32_t blockCapacity, mrhiTlsfNode* nodes,
                          uint32_t nodeCapacity);

// The memory type an allocation takes: the first of the allowed types
// with the required flags that has the preferred ones and lacks the
// avoided ones, else the first with the required flags; UINT32_MAX for
// none.
uint32_t mrhiVulkanMemoryType(const VkPhysicalDeviceMemoryProperties* properties, uint32_t allowed,
                              VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred,
                              VkMemoryPropertyFlags avoided);

// Places a buffer or an image (the other VK_NULL_HANDLE) in
// device-local memory and binds it: mrhi_success, mrhi_errorMemory when
// there is none, or mrhi_errorPlatform.
mrhiResult mrhiVulkanPlace(mrhiVulkanMemory* memory, VkBuffer buffer, VkImage image,
                           mrhiVulkanAllocation* allocationOut);

// Gives an allocation back, freeing a block it leaves empty if another of
// its pool is empty already: one empty block stays, so that a program on
// the edge of a block does not make one again and again, and so do those
// kept ahead.
void mrhiVulkanRelease(mrhiVulkanMemory* memory, const mrhiVulkanAllocation* allocation);

// Has the blocks for buffers and for textures, by mrhiVulkanKind, hold at
// least some bytes from now on, of the memory type such an object takes,
// as mrhiPlanBlocks settles it. mrhi_errorMemory where the memory or its
// budget ends, mrhi_errorCapacity where the bookkeeping does, or
// mrhi_errorPlatform; what was made stays.
mrhiResult mrhiVulkanKeepBlocks(mrhiVulkanMemory* memory, const uint64_t bytes[2]);

// Fills in the budget, its use and the pools' bytes.
void mrhiVulkanReportMemory(const mrhiVulkanMemory* memory, mrhiDeviceMemory* memoryOut);

// Frees every block; the objects in them are gone.
void mrhiVulkanMemoryDestroy(mrhiVulkanMemory* memory);

#endif // MAUL_RHI_SRC_VULKAN_MEMORY_H
