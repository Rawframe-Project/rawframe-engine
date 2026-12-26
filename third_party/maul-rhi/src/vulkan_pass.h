// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Passes on Vulkan (vulkan_pass.c) and the state of recording one
// submitted frame, which the recorder (vulkan_record.c) keeps.

#ifndef MAUL_RHI_SRC_VULKAN_PASS_H
#define MAUL_RHI_SRC_VULKAN_PASS_H

#include "command.h"
#include "vulkan_frame.h"
#include "vulkan_writes.h"

// What a binding's descriptor is written from.
typedef union mrhiVulkanInfo
{
    VkDescriptorBufferInfo buffer;
    VkDescriptorImageInfo image;
} mrhiVulkanInfo;

// The last table a frame set at a place: its command (NULL for none), whose
// bindings the infos are of, one each, and the set written from them, of a
// pipeline's set layout.
typedef struct mrhiVulkanTable
{
    const mrhiCommand* command;
    VkDescriptorSetLayout layout;
    VkDescriptorSet set;
    mrhiVulkanInfo infos[MRHI_MAX_TABLE_BINDINGS];
} mrhiVulkanTable;

// A vertex buffer a pass set: the frame's resource, a slot plus one, 0 for
// none, and its range; and the size bound, unless it is to be bound anew.
typedef struct mrhiVulkanVertices
{
    uint32_t object;
    bool bound;
    VkDeviceSize offset;
    VkDeviceSize size;
    VkDeviceSize given;
} mrhiVulkanVertices;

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
    // The vertex buffers the pass has set, in vertexSlots slots from the
    // first, bound at the next draw since the size to give depends on the
    // pipeline's strides (vertex_range.h).
    mrhiVulkanVertices vertices[MRHI_VULKAN_VERTEX_BUFFERS];
    uint32_t vertexSlots;
    bool verticesChanged;
    // The descriptor set each table bound in the pass, with a bit for each
    // bound. A set bound for an earlier pipeline stays here, and may not
    // fit the empty layout the current one has for a table it lacks.
    // Each is kept with the pipeline it was bound for.
    VkDescriptorSet tables[MRHI_VULKAN_TABLES];
    const mrhiVulkanPipeline* tableOwners[MRHI_VULKAN_TABLES];
    uint32_t tablesBound;
    // The frame's last table at each place, kept over its passes.
    mrhiVulkanTable lastTables[MRHI_VULKAN_TABLES];
    // Whether the pass has dispatched, so that a later dispatch may have to
    // wait for what that one wrote.
    bool dispatched;
    // What the pass's copies have written, which later ones may have to
    // follow.
    mrhiVulkanWrites writes;
    // Where in the slot's guard buffer the counts of the pass's next
    // indirect dispatch lie (vulkan_guard.c).
    VkDeviceSize guardedAt;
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

// A frame resource's image with its number, its def, the usage it was
// made with and whether a view of it may outlive the frame; and its
// buffer.
typedef struct mrhiVulkanFrameTexture
{
    VkImage image;
    uint64_t number;
    const mrhiTextureDef* def;
    VkImageUsageFlags usage;
    bool lasting;
} mrhiVulkanFrameTexture;

mrhiVulkanFrameTexture mrhiVulkanFrameImage(const mrhiVulkanRecording* recording, uint32_t index1);
VkBuffer mrhiVulkanFrameBuffer(const mrhiVulkanRecording* recording, uint32_t index1);

// Orders a transfer command's write after those of the pass it meets:
// bytes of a buffer, or any box of a frame resource.
void mrhiVulkanOrderWrite(mrhiVulkanRecording* recording, const mrhiVulkanWrite* write);
void mrhiVulkanOrderBytes(mrhiVulkanRecording* recording, uint32_t object, uint64_t offset,
                          uint64_t bytes);

// The stages of vkCmdCopyQueryPoolResults. Vulkan counts it to the copy stage
// alone, but AMD's driver on Windows copies in a compute shader and has only
// the compute stage wait for it: behind the copy stage, or all of the transfer
// stages, a copy or a dispatch reads what was in the buffer before. So an AMD
// card has the compute stage too. On any other a barrier behind a resolve
// would wait for the compute work before it for nothing.
VkPipelineStageFlags2 mrhiVulkanResolveStages(const mrhiVulkanRecording* recording);

// The Vulkan aspects of a contract aspect on a format.
VkImageAspectFlags mrhiVulkanAspect(mrhiTextureAspect aspect, mrhiFormat format);

// Begins a pass's rendering with its targets, setting the default
// viewport, scissor, blend constant and stencil reference; nothing for a
// pass without targets.
void mrhiVulkanBeginPass(mrhiVulkanRecording* recording);

// Ends a pass's rendering, if it began one.
void mrhiVulkanEndPass(mrhiVulkanRecording* recording);

// Binds the recording's pipeline, with its root block and the pass's heap;
// and sets another, with the tables the pass has set for its container.
void mrhiVulkanBindPipeline(mrhiVulkanRecording* recording);
void mrhiVulkanSetPipeline(mrhiVulkanRecording* recording, const mrhiCommand* command);

// Writes a table's bindings into a new descriptor set of the pipeline's
// layout and binds it.
void mrhiVulkanBindTable(mrhiVulkanRecording* recording, const mrhiCommand* command);

// Sets a viewport with +Y up, as every driver has it: a negative height
// flips Vulkan's.
void mrhiVulkanSetViewport(const mrhiVulkanRecording* recording, float x, float y, float width,
                           float height, float minDepth, float maxDepth);

#endif // MAUL_RHI_SRC_VULKAN_PASS_H
