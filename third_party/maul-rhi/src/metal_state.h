// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The state of a Metal frame's encoding: its command buffer and current
// encoder, the frame's objects by slot, the staging and readback
// buffers copies name as object 0, and what the pass has set, applied
// before each draw or dispatch. Included by the driver's Objective-C
// files only.

#ifndef MAUL_RHI_SRC_METAL_STATE_H
#define MAUL_RHI_SRC_METAL_STATE_H

#include "driver.h"
#include "metal_pipeline.h"

#import <Metal/Metal.h>

// The binding tables a pipeline declares.
#define MRHI_METAL_TABLES 4
// Metal's buffer indices, each with its size for SPIRV-Cross's buffer
// sizes.
#define MRHI_METAL_BUFFERS 31
// The debug groups a pass holds open at once.
#define MRHI_METAL_LABELS 32
// The root block's bytes at most.
#define MRHI_METAL_ROOT_BYTES 256
// The views a multiview pass amplifies to at most.
#define MRHI_METAL_VIEWS 32
// The bytes of the device's zeros, which copies into new textures read:
// a row of the widest texture Metal takes, 16384 texels, of the largest
// texel, 16 bytes.
#define MRHI_METAL_ZERO_BYTES 262144u

// A table's binding as bound: its slot, kind, Metal object (a buffer, a
// texture or its view, or a sampler state), and a buffer's offset and
// size.
typedef struct mrhiMetalBound
{
    uint32_t slot;
    uint8_t kind;
    id object;
    uint64_t offset;
    uint64_t size;
} mrhiMetalBound;

// A vertex buffer a pass set: nil for none.
typedef struct mrhiMetalVertices
{
    id<MTLBuffer> buffer;
    uint64_t offset;
} mrhiMetalVertices;

typedef struct mrhiMetalEncoder
{
    const mrhiDriverFrame* frame;
    const mrhiDriverPass* pass;
    // The frame's objects by slot less one; nil for one no pass uses.
    id* objects;
    id<MTLBuffer> staging;
    id<MTLBuffer> readback;
    id<MTLBuffer> zeros;
    // The kernel clamping counted multi-draws' records, the buffer they
    // are clamped into, and where the next counted draw's records lie in
    // it.
    id<MTLComputePipelineState> clamp;
    id<MTLBuffer> clamped;
    uint64_t clampedAt;
    // Whether the open compute encoder has dispatched, so that a later
    // dispatch may have to wait for what that one wrote.
    bool dispatched;
    // The kernel guarding indirect dispatches' counts into the clamped
    // buffer, and the device's workgroupsPerDimension.
    id<MTLComputePipelineState> guard;
    uint32_t workgroupsPerDimension;
    // Where a heap's resource entries start (metal_resource.h).
    uint64_t heapResourcesAt;
    id<MTLCommandBuffer> commands;
    id<MTLDepthStencilState> noDepth;
    // The fence that keeps the frames' vertices in turn, whether a frame
    // before updated it, and the frame's last pass with targets, which does
    // for the next (NULL for none).
    id<MTLFence> turn;
    bool follows;
    const mrhiDriverPass* lastRender;
    id<MTLRenderCommandEncoder> render;
    id<MTLComputeCommandEncoder> compute;
    id<MTLBlitCommandEncoder> blit;
    const mrhiMetalPipeline* pipeline;
    uint8_t root[MRHI_METAL_ROOT_BYTES];
    bool dirty;
    // The vertex buffers the pass has set, and a bit for each that its
    // index holds. The vertex stage's other buffers share those indices, so
    // a pipeline may take the index of one it does not read.
    mrhiMetalVertices vertices[MRHI_METAL_BUFFERS];
    uint32_t verticesPlaced;
    mrhiMetalBound tables[MRHI_METAL_TABLES][MRHI_MAX_TABLE_BINDINGS];
    uint32_t tableCounts[MRHI_METAL_TABLES];
    uint32_t sizes[MRHI_METAL_BUFFERS];
    id<MTLBuffer> indexBuffer;
    uint64_t indexOffset;
    MTLIndexType indexType;
    NSString* labels[MRHI_METAL_LABELS];
    uint32_t labelCount;
    // The pass's timestamps: its set's counter sample buffer (nil for
    // none) and the samples it writes at its start and end
    // (MTLCounterDontSample for none); the encoders of its own it opens,
    // and how many it has opened; whether an encoder that did work has
    // written the start; and whether the open encoder carries the start
    // or the end sample, and has done work.
    id<MTLCounterSampleBuffer> stamps;
    NSUInteger stampBegin;
    NSUInteger stampEnd;
    uint32_t starts;
    uint32_t started;
    bool begun;
    bool carriesBegin;
    bool carriesEnd;
    bool worked;
    // The readback bytes the frame writes, from low to high.
    uint64_t low;
    uint64_t high;
} mrhiMetalEncoder;

#endif // MAUL_RHI_SRC_METAL_STATE_H
