// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Passes on Vulkan (vulkan_pass.c) and the state of recording one
// submitted frame, which the recorder (vulkan_record.c) keeps.

#ifndef MAUL_RHI_SRC_VULKAN_PASS_H
#define MAUL_RHI_SRC_VULKAN_PASS_H

#include "command.h"
#include "vulkan_frame.h"

typedef struct mrhiVulkanRecording
{
    mrhiVulkanFrames* frames;
    mrhiVulkanSlot* slot;
    const mrhiDriverFrame* frame;
    // The frame's recording (mrhiVulkanFrames' recorded), and the
    // occlusion query open in the pass.
    uint64_t recorded;
    uint32_t openQuery;
    // The pass recording, the pipeline it set last, and its root block:
    // zeros where the pass wrote none, pushed whole with each pipeline,
    // since push constants hold nothing defined until pushed.
    const mrhiDriverPass* pass;
    const mrhiVulkanPipeline* pipeline;
    uint8_t root[MRHI_MAX_CONTAINER_ROOT_BLOCK_BYTES];
    // The descriptor set each table bound in the pass, with a bit for each
    // bound, which the kernel guarding an indirect dispatch disturbs and
    // the dispatch binds again, for the tables its pipeline reads. A set
    // bound for an earlier pipeline stays here, and may not fit the
    // empty layout the current one has for a table it lacks.
    VkDescriptorSet tables[MRHI_VULKAN_TABLES];
    uint32_t tablesBound;
    // Whether the pass has dispatched, so that its next dispatch waits for
    // what that one wrote.
    bool dispatched;
    // Whether the frame uses more than one lane, the lane recording, and
    // by class the last pass entered.
    bool several;
    uint32_t lane;
    uint32_t lastOf[MRHI_PASS_CLASSES];
    // By lane: whether the frame opened a batch on it, the value its last
    // closed batch signals, the batch it records into (an index plus one,
    // 0 for none), the command buffer it records into now, and the ones
    // that batch has ended so far.
    bool laneStarted[MRHI_VULKAN_LANES];
    uint64_t laneLast[MRHI_VULKAN_LANES];
    // By lane, the greatest value of each other lane that its batches of
    // the frame wait for. A submission's wait covers all submitted to its
    // queue after it too, so a pass that needs no greater one opens no
    // batch.
    uint64_t laneWaited[MRHI_VULKAN_LANES][MRHI_VULKAN_LANES];
    uint32_t laneBatch[MRHI_VULKAN_LANES];
    VkCommandBuffer laneCommands[MRHI_VULKAN_LANES];
    VkCommandBufferSubmitInfo laneSubmits[MRHI_VULKAN_LANES][MRHI_VULKAN_BATCH_SUBMITS];
    uint32_t laneSubmitCount[MRHI_VULKAN_LANES];
    // The first failure: views or descriptors the device could not make,
    // or a command buffer it could not begin or end; and with a capacity
    // status, the budget that ran out.
    mrhiResult status;
    mrhiDiagnosticCode budget;
    VkResult result;
} mrhiVulkanRecording;

// A frame resource's image with its number, and def, and whether a view of it may outlive
// the frame; and its buffer.
typedef struct mrhiVulkanFrameTexture
{
    VkImage image;
    uint64_t number;
    const mrhiTextureDef* def;
    bool lasting;
} mrhiVulkanFrameTexture;

mrhiVulkanFrameTexture mrhiVulkanFrameImage(const mrhiVulkanRecording* recording, uint32_t index1);
VkBuffer mrhiVulkanFrameBuffer(const mrhiVulkanRecording* recording, uint32_t index1);

// The Vulkan aspects of a contract aspect on a format.
VkImageAspectFlags mrhiVulkanAspect(mrhiTextureAspect aspect, mrhiFormat format);

// Begins a pass's rendering with its targets, setting the default
// viewport, scissor, blend constant and stencil reference; nothing for a
// pass without targets.
void mrhiVulkanBeginPass(mrhiVulkanRecording* recording);

// Ends a pass's rendering, if it began one.
void mrhiVulkanEndPass(mrhiVulkanRecording* recording);

// Writes a table's bindings into a new descriptor set of the pipeline's
// layout and binds it.
void mrhiVulkanBindTable(mrhiVulkanRecording* recording, const mrhiCommand* command);

// Sets a viewport with +Y up, as every driver has it: a negative height
// flips Vulkan's.
void mrhiVulkanSetViewport(const mrhiVulkanRecording* recording, float x, float y, float width,
                           float height, float minDepth, float maxDepth);

#endif // MAUL_RHI_SRC_VULKAN_PASS_H
