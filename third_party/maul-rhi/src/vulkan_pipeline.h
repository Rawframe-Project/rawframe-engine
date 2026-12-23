// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device's shaders and pipelines: shader modules from the
// container's SPIR-V, pipeline layouts from the reflection (a
// descriptor set per binding table, the device's heap layout after them
// for containers reading heaps, the root block as push constants),
// pipelines made at the call and answered at the next poll, and the
// device's pipeline cache.

#ifndef MAUL_RHI_SRC_VULKAN_PIPELINE_H
#define MAUL_RHI_SRC_VULKAN_PIPELINE_H

#include "allocator.h"
#include "driver.h"
#include "vulkan_object.h"

// The binding tables a pipeline layout has at most; a heap's set follows
// them, at set MRHI_VULKAN_TABLES.
#define MRHI_VULKAN_TABLES 4

// The constants one pipeline sets at most, a container's record bound.
#define MRHI_VULKAN_CONSTANTS 4096

// The bytes a constant takes to translate: its entry and its value, which
// lie apart in a room of them.
typedef struct mrhiVulkanConstant
{
    VkSpecializationMapEntry entry;
    uint32_t value;
} mrhiVulkanConstant;

typedef struct mrhiVulkanPipeline
{
    VkPipeline pipeline;
    VkPipelineLayout layout;
    // Its container's: pipelines of one have the same layouts.
    uint8_t digest[MRHI_DIGEST_BYTES];
    // The tables' set layouts, which it owns, and the device's heap
    // layout after them when it reads heaps.
    VkDescriptorSetLayout sets[MRHI_VULKAN_TABLES + 1];
    uint32_t setCount;
    // A bit for each table its container binds, which the core has the
    // pass set before each dispatch; the other sets below setCount are
    // empty layouts standing for tables it lacks.
    uint32_t tablesRead;
    bool heap;
    // The stages its push constants reach and the root block's bytes; 0
    // without a root block.
    VkShaderStageFlags rootStages;
    uint32_t rootBytes;
    VkPipelineBindPoint bindPoint;
    // Which flattened index its compute entry reads (1 for WGSL's
    // workgroup_index, 2 for global_invocation_index) and its workgroup's
    // invocations, which the guard of an indirect dispatch takes: such a
    // dispatch does nothing past 2^32 - 1 workgroups, or invocations.
    uint32_t flatIndices;
    uint32_t invocations;
    // Its own room to translate its constants where the program has it
    // built, as the device's serves one pipeline at a time.
    mrhiVulkanConstant* constants;
    uint32_t constantCount;
} mrhiVulkanPipeline;

typedef struct mrhiVulkanPipelines
{
    const mrhiAllocator* allocator;
    const mrhiVulkanDevice* api;
    VkDevice device;
    VkFormat depthStencil;
    // The device's heap layout, VK_NULL_HANDLE without bindless sampling.
    VkDescriptorSetLayout heapLayout;
    VkPipelineCache cache;
    // What a cache blob must name to be this device's.
    VkPhysicalDeviceProperties properties;
    VkShaderModule* shaders;
    mrhiVulkanSlots shaderSlots;
    mrhiVulkanPipeline* pipelines;
    mrhiVulkanSlots pipelineSlots;
    // Answers for the next poll, with the pipelines they answer.
    mrhiDriverEvent* pending;
    uint64_t* pendingHandles;
    uint32_t pendingCount;
    // Room for the constants of the pipeline a creation compiles.
    mrhiVulkanConstant* constants;
} mrhiVulkanPipelines;

// Makes the device's empty pipeline cache: mrhi_success, or the error.
mrhiResult mrhiVulkanPipelinesInit(mrhiVulkanPipelines* pipelines);

// Destroys every pipeline and shader left, and the cache.
void mrhiVulkanPipelinesDestroy(mrhiVulkanPipelines* pipelines);

mrhiResult mrhiVulkanCreateShader(mrhiVulkanPipelines* pipelines, const mrhiShaderDef* def,
                                  const mrhiContainer* container, uint64_t* handleOut);
void mrhiVulkanDestroyShader(mrhiVulkanPipelines* pipelines, uint64_t handle);

// Makes a compute pipeline at once, answered at the next poll.
mrhiResult mrhiVulkanCreateCompute(mrhiVulkanPipelines* pipelines,
                                   const mrhiDriverComputePipeline* pipeline, uint64_t tag,
                                   uint64_t* handleOut);

// Makes a graphics pipeline at once, answered at the next poll
// (vulkan_graphics.c).
mrhiResult mrhiVulkanCreateGraphics(mrhiVulkanPipelines* pipelines,
                                    const mrhiDriverGraphicsPipeline* pipeline, uint64_t tag,
                                    uint64_t* handleOut);

// Compiles a pipeline whose creation left that to the program, on any
// thread: success, or the status Vulkan's error stands for.
mrhiResult mrhiVulkanBuild(mrhiVulkanPipelines* pipelines, uint64_t handle,
                           const mrhiDriverComputePipeline* compute,
                           const mrhiDriverGraphicsPipeline* graphics);

// Drops a pipeline's answer if it is still pending.
void mrhiVulkanForgetPipeline(mrhiVulkanPipelines* pipelines, uint64_t handle);

// Destroys a pipeline, dropping its answer if it is still pending.
void mrhiVulkanDestroyPipeline(mrhiVulkanPipelines* pipelines, uint64_t handle);

// Moves up to capacity answers into events.
size_t mrhiVulkanPollPipelines(mrhiVulkanPipelines* pipelines, mrhiDriverEvent* events,
                               size_t capacity);

// Takes a cache blob whose header names this device: false otherwise.
MRHI_NODISCARD bool mrhiVulkanImportCache(mrhiVulkanPipelines* pipelines, const void* bytes,
                                          size_t size);

// Writes the cache's blob when capacity allows; its size either way.
size_t mrhiVulkanExportCache(mrhiVulkanPipelines* pipelines, void* bytes, size_t capacity);

// Shared with vulkan_graphics.c: makes a pipeline's set layouts and
// layout from the reflection, its push constants reaching rootStages.
mrhiResult mrhiVulkanMakeLayout(mrhiVulkanPipelines* pipelines, const mrhiReflection* reflection,
                                VkShaderStageFlags rootStages, mrhiVulkanPipeline* pipelineOut);

// Destroys what mrhiVulkanMakeLayout made.
void mrhiVulkanDropLayout(mrhiVulkanPipelines* pipelines, mrhiVulkanPipeline* pipeline);

// Fills a specialization from the program's constants, typed by the
// reflection, in room for as many.
void mrhiVulkanSpecialize(mrhiVulkanConstant* room, const mrhiReflection* reflection,
                          const mrhiConstantValue* values, uint32_t count,
                          VkSpecializationInfo* infoOut);

// Copies an entry point's name, NUL-terminated, into room of
// MRHI_VULKAN_NAME bytes.
#define MRHI_VULKAN_NAME 257
void mrhiVulkanEntryName(const mrhiReflection* reflection, uint32_t entry, char* nameOut);

// Takes a pipeline slot: the handle, or 0 for none free. A slot whose
// layout failed is given back.
uint32_t mrhiVulkanTakePipeline(mrhiVulkanPipelines* pipelines);
void mrhiVulkanGivePipeline(mrhiVulkanPipelines* pipelines, uint32_t handle);

// Gives a pipeline the program has built its own room for constants:
// success, or mrhi_errorCapacity.
mrhiResult mrhiVulkanKeepRoom(mrhiVulkanPipelines* pipelines, uint32_t constantCount,
                              mrhiVulkanPipeline* made);

// Has Vulkan make a graphics pipeline, as mrhiVulkanBuild does.
mrhiResult mrhiVulkanCompileGraphics(const mrhiVulkanPipelines* pipelines, mrhiVulkanPipeline* made,
                                     const mrhiDriverGraphicsPipeline* pipeline,
                                     mrhiVulkanConstant* room);

// Finishes a laid-out pipeline's creation: its answer queued, or none for
// one the program has built, or all of it given back with the status.
mrhiResult mrhiVulkanFinish(mrhiVulkanPipelines* pipelines, uint32_t handle, mrhiResult status,
                            bool byProgram, uint64_t tag, uint64_t* handleOut);

// The status a failed Vulkan call stands for.
mrhiResult mrhiVulkanStatus(VkResult result);

#endif // MAUL_RHI_SRC_VULKAN_PIPELINE_H
