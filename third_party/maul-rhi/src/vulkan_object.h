// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device's objects: buffers, textures, views, samplers and
// query sets in tables sized from the device's budgets, each handle its
// slot's index plus one.

#ifndef MAUL_RHI_SRC_VULKAN_OBJECT_H
#define MAUL_RHI_SRC_VULKAN_OBJECT_H

#include "vulkan_memory.h"
#include "vulkan_resource.h"
#include "vulkan_view.h"

#include "maul-rhi/resources.h"

// Free slots of a table, linked by index plus one.
typedef struct mrhiVulkanSlots
{
    uint32_t* next;
    uint32_t head;
    uint32_t capacity;
} mrhiVulkanSlots;

typedef struct mrhiVulkanBuffer
{
    VkBuffer buffer;
    mrhiVulkanAllocation allocation;
} mrhiVulkanBuffer;

typedef struct mrhiVulkanTexture
{
    VkImage image;
    // Its number among the images views are taken of (vulkan_view.h).
    uint64_t number;
    // The usage it was made with.
    VkImageUsageFlags usage;
    mrhiVulkanAllocation allocation;
    // A shared texture's timeline (vulkan_shared.h), VK_NULL_HANDLE for
    // another texture.
    VkSemaphore timeline;
    // Made elsewhere and adopted: neither it nor its memory is the
    // library's to destroy.
    bool adopted;
    // Destroyed by the program, while an open frame may still use it: an
    // adopted image may then be gone once that frame has finished.
    bool ended;
} mrhiVulkanTexture;

// The most queries a set has, and the words of a set's bits.
#define MRHI_VULKAN_SET_QUERIES 4096
#define MRHI_VULKAN_SET_WORDS   (MRHI_VULKAN_SET_QUERIES / 64)

// A query set: its pool, its queries and their kind, the recording that
// reset it last, and the queries that recording has written so far.
typedef struct mrhiVulkanQuerySet
{
    VkQueryPool pool;
    uint32_t count;
    mrhiQueryKind kind;
    uint64_t resetRecorded;
    uint64_t written[MRHI_VULKAN_SET_WORDS];
} mrhiVulkanQuerySet;

// A view the program made, and the format it is of.
typedef struct mrhiVulkanObjectView
{
    VkImageView view;
    mrhiFormat format;
} mrhiVulkanObjectView;

typedef struct mrhiVulkanObjects
{
    const mrhiVulkanDevice* api;
    VkDevice device;
    mrhiVulkanMemory* memory;
    VkFormat depthStencil;
    // The families buffers and images are shared by.
    const mrhiVulkanSharing* sharing;
    float maxAnisotropy;
    mrhiVulkanBuffer* buffers;
    mrhiVulkanSlots bufferSlots;
    mrhiVulkanTexture* textures;
    mrhiVulkanSlots textureSlots;
    mrhiVulkanObjectView* views;
    // The views frames take, dropped with their texture.
    mrhiVulkanViews* frameViews;
    mrhiVulkanSlots viewSlots;
    VkSampler* samplers;
    mrhiVulkanSlots samplerSlots;
    mrhiVulkanQuerySet* querySets;
    mrhiVulkanSlots querySetSlots;
    // How many of the query sets hold pipeline statistics.
    uint32_t statisticsSets;
} mrhiVulkanObjects;

// The layout a texture of a format is only sampled in: for one with depth
// or stencil the layout of a read-only target, both planes alike, so that a
// pass may test a part of it and sample any, through a table or a heap.
VkImageLayout mrhiVulkanSampledLayout(mrhiFormat format);

// Sets up a table's free slots over an array of capacity entries.
void mrhiVulkanSlotsInit(mrhiVulkanSlots* slots, uint32_t* next, uint32_t capacity);

// A free slot's handle, or 0 for none; and a slot given back.
uint32_t mrhiVulkanTakeSlot(mrhiVulkanSlots* slots);
void mrhiVulkanGiveSlot(mrhiVulkanSlots* slots, uint64_t handle);

// Notes what blocks kept ahead need: the memory types of a buffer and of a
// texture that is sampled and copied to, and whether the adapter tells its
// memory's budget, for which it need not be enabled on the device.
void mrhiVulkanReadKept(const mrhiVulkanObjects* objects, const mrhiVulkan* vulkan,
                        const mrhiAllocator* allocator, VkPhysicalDevice physical);

// Makes an object from a def the core has checked: its handle, never
// zero; mrhi_errorCapacity when memory or the table runs out, or
// mrhi_errorPlatform.
mrhiResult mrhiVulkanCreateBuffer(mrhiVulkanObjects* objects, const mrhiBufferDef* def,
                                  uint64_t* handleOut);
mrhiResult mrhiVulkanCreateTexture(mrhiVulkanObjects* objects, const mrhiTextureDef* def,
                                   uint64_t* handleOut);
mrhiResult mrhiVulkanCreateView(mrhiVulkanObjects* objects, uint64_t texture,
                                const mrhiViewDef* def, uint64_t* handleOut);
mrhiResult mrhiVulkanCreateSampler(mrhiVulkanObjects* objects, const mrhiSamplerDef* def,
                                   uint64_t* handleOut);
mrhiResult mrhiVulkanCreateQuerySet(mrhiVulkanObjects* objects, const mrhiQuerySetDef* def,
                                    uint64_t* handleOut);

// Destroys an object at once, with its memory and a shared texture's
// timeline.
void mrhiVulkanDestroyBuffer(mrhiVulkanObjects* objects, uint64_t handle);
void mrhiVulkanDestroyTexture(mrhiVulkanObjects* objects, uint64_t handle);
void mrhiVulkanDestroyView(mrhiVulkanObjects* objects, uint64_t handle);
void mrhiVulkanDestroySampler(mrhiVulkanObjects* objects, uint64_t handle);
void mrhiVulkanDestroyQuerySet(mrhiVulkanObjects* objects, uint64_t handle);

#endif // MAUL_RHI_SRC_VULKAN_OBJECT_H
