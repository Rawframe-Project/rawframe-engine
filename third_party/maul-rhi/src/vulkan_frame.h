// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device's frames: a slot per frame in flight with its command
// buffers and the batches it submits them in, its transients' memory and
// objects, its mapped staging and the readbacks it fills; the timeline
// semaphore whose value counts the frames finished, and one per lane for
// the batches; and the queue of destroyed objects, retired once the next
// frame submitted after their destruction finishes.

#ifndef MAUL_RHI_SRC_VULKAN_FRAME_H
#define MAUL_RHI_SRC_VULKAN_FRAME_H

#include "vulkan_heap.h"
#include "vulkan_pipeline.h"
#include "vulkan_resource.h"
#include "vulkan_swapchain.h"
#include "vulkan_transient.h"
#include "vulkan_view.h"

#include "maul-rhi/device.h"

// The bytes of the device's zeros at least, which a texture's clear
// copies where no clear takes its format, a band of blocks at a time.
#define MRHI_VULKAN_ZERO_BYTES 65536

// The descriptor pools a frame slot has at most, and each pool's sets
// and descriptors of every type.
#define MRHI_VULKAN_POOLS            64
#define MRHI_VULKAN_POOL_SETS        256
#define MRHI_VULKAN_POOL_DESCRIPTORS 1024

// The lanes a frame's passes are recorded in, one per pass class, each
// on a queue: the graphics lane on the graphics queue, and the async
// compute and transfer lanes on the queues of a compute family and a
// transfer family where the device has them (vulkan_lanes.h). A lane's
// passes run as submissions of their own, which wait on the passes they
// follow through the lanes' timeline semaphores. The test-only
// MAUL_RHI_VULKAN_SPLIT_LANES gives every class its lane, on the one
// queue where the device has no other.
#define MRHI_VULKAN_LANES MRHI_PASS_CLASSES
#ifdef MAUL_RHI_VULKAN_SPLIT_LANES
#define MRHI_VULKAN_SPLIT true
#else
#define MRHI_VULKAN_SPLIT false
#endif

// What a lane's queue records: copies, compute work too, or everything.
typedef enum mrhiVulkanTakes
{
    mrhiVulkanTakesTransfer,
    mrhiVulkanTakesCompute,
    mrhiVulkanTakesGraphics,
} mrhiVulkanTakes;

// The command buffers one batch submits at most: its parts with the
// native passes' between them.
#define MRHI_VULKAN_BATCH_SUBMITS (1 + 2 * MRHI_MAX_NATIVE_PASSES)

// One submission of a frame: a lane's command buffers, a range of its
// slot's submits; by lane, the timeline value it waits for (0 for none,
// always for its own); and the value of its lane's timeline it signals,
// 0 for none.
typedef struct mrhiVulkanBatch
{
    uint32_t lane;
    uint32_t firstSubmit;
    uint32_t submitCount;
    uint64_t waits[MRHI_VULKAN_LANES];
    uint64_t signal;
} mrhiVulkanBatch;

// What a destroyed object waiting to retire is.
typedef enum mrhiVulkanRetired
{
    mrhiVulkanRetiredBuffer,
    mrhiVulkanRetiredTexture,
    mrhiVulkanRetiredView,
    mrhiVulkanRetiredSampler,
    mrhiVulkanRetiredQuerySet,
    mrhiVulkanRetiredPipeline,
    mrhiVulkanRetiredHeap,
} mrhiVulkanRetired;

typedef struct mrhiVulkanRetire
{
    // The frame whose end retires it: the frames submitted when it was
    // destroyed, plus one.
    uint64_t serial;
    uint64_t handle;
    mrhiVulkanRetired kind;
} mrhiVulkanRetire;

// A range of the readback ring a frame fills.
typedef struct mrhiVulkanRange
{
    uint64_t offset;
    uint64_t size;
} mrhiVulkanRange;

typedef struct mrhiVulkanSlot
{
    // A command pool on each family the lanes use (mrhiVulkanFrames'
    // poolFamilies), with its command buffers and those the frame used.
    VkCommandPool commandPools[MRHI_VULKAN_LANES];
    VkCommandBuffer* parts[MRHI_VULKAN_LANES];
    uint32_t partsUsed[MRHI_VULKAN_LANES];
    // The command buffer the frame records into now, one of its parts: a
    // batch's first, then after each native pass the next.
    VkCommandBuffer commands;
    // The command buffers the frame submits, each batch's together: its
    // parts with the native passes' between them.
    VkCommandBufferSubmitInfo* submits;
    uint32_t submitCount;
    // The frame's batches, in the order they are submitted, and room for
    // their submissions and semaphores.
    mrhiVulkanBatch* batches;
    uint32_t batchCount;
    VkSubmitInfo2* infos;
    VkSemaphoreSubmitInfo* semaphores;
    // The core's tag while its frame runs; 0 when idle.
    uint64_t tag;
    // The frame's serial, the timeline value its end signals.
    uint64_t serial;
    mrhiVulkanTransients transients;
    // The uploads of the core's region of the slot's number, which another
    // slot's frame may read.
    VkDeviceMemory stagingMemory;
    VkBuffer staging;
    uint8_t* stagingBytes;
    // The core's ring and the ranges of it the frame fills.
    uint8_t* ring;
    mrhiVulkanRange* readbacks;
    uint32_t readbackCount;
    // The views the frame took that the device had no room to keep.
    VkImageView* views;
    uint32_t viewCount;
    // Descriptor pools, made as the frames need them and reset with the
    // slot, and the one sets are taken from.
    VkDescriptorPool pools[MRHI_VULKAN_POOLS];
    uint32_t poolCount;
    uint32_t poolInUse;
    // The buffer each indirect dispatch's counts are copied into and
    // guarded in, its memory and address, and the bytes the frame used.
    VkBuffer guards;
    VkDeviceMemory guardMemory;
    VkDeviceAddress guardAddress;
    VkDeviceSize guardUsed;
} mrhiVulkanSlot;

typedef struct mrhiVulkanFrames
{
    const mrhiVulkanDevice* api;
    VkDevice device;
    VkSemaphore timeline;
    // By lane: its queue, what the queue records, and the slots' command
    // pool it takes; the lanes on one family share a pool. The pools'
    // families, the lane each pass class runs on, and whether the frames
    // may use more than one lane.
    VkQueue queues[MRHI_VULKAN_LANES];
    mrhiVulkanTakes takes[MRHI_VULKAN_LANES];
    uint32_t lanePools[MRHI_VULKAN_LANES];
    uint32_t poolFamilies[MRHI_VULKAN_LANES];
    uint32_t poolCount;
    uint32_t classLanes[MRHI_PASS_CLASSES];
    bool laned;
    // The families buffers and images are shared by.
    const mrhiVulkanSharing* sharing;
    // Each lane's timeline semaphore, made only when the frames may use
    // more than one lane, and the last value given each.
    VkSemaphore lanes[MRHI_VULKAN_LANES];
    uint64_t laneValues[MRHI_VULKAN_LANES];
    VkFormat depthStencil;
    const VkPhysicalDeviceMemoryProperties* memory;
    mrhiVulkanObjects* objects;
    mrhiVulkanPipelines* pipelines;
    mrhiVulkanHeaps* heaps;
    mrhiVulkanSwapchains* swapchains;
    mrhiVulkanViews* views;
    mrhiVulkanSlot* slots;
    uint32_t slotCount;
    // The command buffers each slot's pool has, and the batches a slot
    // has.
    uint32_t partLimit;
    uint32_t batchLimit;
    // While a frame records, by frame pass index: whether a pass of
    // another lane follows it, the batch it is in (an index plus one), and
    // its lane.
    bool* followed;
    uint32_t* passBatches;
    uint32_t* passLanes;
    uint32_t readbackLimit;
    uint32_t viewLimit;
    // Frames submitted, and frames reported finished.
    uint64_t submitted;
    // Frames recorded, failed ones included: a query set is reset once in
    // each recording, and a failed one is not submitted, so the next frame,
    // under the same serial, resets it again.
    uint64_t recorded;
    uint64_t finished;
    VkDeviceMemory zerosMemory;
    VkBuffer zeros;
    // Their bytes: MRHI_VULKAN_ZERO_BYTES, or a row of blocks of the
    // widest texture the device takes where that is more. As many set
    // bytes follow on a device that fills transients.
    uint64_t zeroBytes;
    VkDeviceMemory readbackMemory;
    VkBuffer readback;
    uint8_t* readbackBytes;
    VkDeviceSize readbackSize;
    bool readbackCoherent;
    VkDeviceSize atom;
    // Whether the device enabled multiDrawIndirect, with the counted
    // multi-draw, so that a multi-draw without a count is one call.
    bool multiDraw;
    // The kernel guarding indirect dispatches' counts
    // (src/vulkan_guard.comp), its layout and module; the device's
    // workgroupsPerDimension it holds them to; and the bytes of each
    // slot's guard buffer, 12 for each indirect dispatch a frame's
    // commands can hold.
    VkShaderModule guardModule;
    VkPipelineLayout guardLayout;
    VkPipeline guard;
    uint32_t workgroupsPerDimension;
    VkDeviceSize guardBytes;
    mrhiVulkanRetire* retire;
    uint32_t retireFirst;
    uint32_t retireCount;
    uint32_t retireCapacity;
    bool lost;
} mrhiVulkanFrames;

// Sets the lanes up on a device's queue families, by pass class: the
// graphics family, then the family of the class's own queue, UINT32_MAX
// for none (mrhiVulkanQueueFamilies). Lane l runs on the device's queue
// of family l, or the graphics family's where there is none; the queues
// are set apart.
void mrhiVulkanFramesLanes(mrhiVulkanFrames* frames, const uint32_t families[MRHI_PASS_CLASSES]);

// Makes each slot's command pools on the lanes' families, its buffer,
// staging and guard buffer, the readback buffer, the zeros, and the
// kernel guarding indirect dispatches, for a device with these limits
// whose textures are at most `widest` texels across, with as many set
// bytes after the zeros when it fills transients: mrhi_success, or the
// error.
mrhiResult mrhiVulkanFramesInit(mrhiVulkanFrames* frames, const mrhiDeviceBudgets* limits,
                                uint32_t widest, bool fills, mrhiDeviceRefusal* refusal);

// Destroys everything the frames hold, the retiring objects included,
// on an idle device.
void mrhiVulkanFramesDestroy(mrhiVulkanFrames* frames);

// Records and submits a frame, then presents its surface images:
// mrhi_success, mrhi_errorCapacity or mrhi_errorMemory with what ran out in
// budgetOut, mrhi_errorPlatform, or mrhi_errorDeviceLost.
mrhiResult mrhiVulkanSubmit(mrhiVulkanFrames* frames, const mrhiDriverFrame* frame, uint64_t tag,
                            mrhiDiagnosticCode* budgetOut);

// Moves up to capacity finished frames into events, in order, their
// readbacks filled and their objects and the objects they retire gone;
// or reports the device's loss with tag 0.
size_t mrhiVulkanPollFrames(mrhiVulkanFrames* frames, mrhiDriverEvent* events, size_t capacity);

// Waits up to timeoutNs for a running frame: whether it finished.
MRHI_NODISCARD bool mrhiVulkanWaitFrame(mrhiVulkanFrames* frames, uint64_t tag, uint64_t timeoutNs);

// Destroys an object once the next frame submitted finishes.
void mrhiVulkanRetireLater(mrhiVulkanFrames* frames, mrhiVulkanRetired kind, uint64_t handle);

// Records a frame's work into its slot's batches (vulkan_record.c):
// mrhi_success, mrhi_errorCapacity when descriptor sets run out, or
// what Vulkan says where it makes no view, with the budget in budgetOut; resultOut is the device's
// failure to begin or end a command buffer, VK_SUCCESS without one.
mrhiResult mrhiVulkanRecord(mrhiVulkanFrames* frames, mrhiVulkanSlot* slot,
                            const mrhiDriverFrame* frame, VkResult* resultOut,
                            mrhiDiagnosticCode* budgetOut);

#endif // MAUL_RHI_SRC_VULKAN_FRAME_H
