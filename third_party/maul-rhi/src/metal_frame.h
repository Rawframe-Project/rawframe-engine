// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's frames: each submitted frame recorded into command
// buffers on the device's lanes and committed, then polled for
// completion in order.
// Included by the driver's Objective-C files only.

#ifndef MAUL_RHI_SRC_METAL_FRAME_H
#define MAUL_RHI_SRC_METAL_FRAME_H

#include "metal_lanes.h"
#include "metal_state.h"
#include "metal_transient.h"

#include "maul-rhi/frame.h"

// A running frame: its tag, and the command buffers it committed with its
// set of transients; its readback buffer, kept for the frames that use the
// slot after it; and the core's readback ring, with the range the frame
// writes. The staging is that of the core's region of the slot's number,
// which another slot's frame may use.
typedef struct mrhiMetalSlot
{
    uint64_t tag;
    mrhiMetalCommits commits;
    id<MTLBuffer> staging;
    id<MTLBuffer> readback;
    // The records counted multi-draws draw from, clamped.
    id<MTLBuffer> clamped;
    uint8_t* ring;
    uint64_t low;
    uint64_t high;
} mrhiMetalSlot;

typedef struct mrhiMetalFrames
{
    id<MTLDevice> device;
    mrhiMetalLanes lanes;
    // The depth and stencil state of a pipeline without one.
    id<MTLDepthStencilState> noDepth;
    // The fence that keeps the frames' vertices in turn (metal_state.h),
    // and whether a frame has updated it.
    id<MTLFence> turn;
    bool turned;
    // The zeros copies into new textures read, with as many set bytes
    // after them on a device that fills transients.
    id<MTLBuffer> zeros;
    bool fills;
    // The bytes of a region of uploads, and the regions.
    uint64_t uploadBytes;
    uint32_t uploadRegions;
    // Whether the device draws counted multi-draws, and the kernel that
    // clamps their records, made when it does.
    bool counted;
    id<MTLComputePipelineState> clamp;
    // The kernel guarding indirect dispatches' counts, and the device's
    // workgroupsPerDimension it holds them to.
    id<MTLComputePipelineState> guard;
    uint32_t workgroupsPerDimension;
    // Where a heap's resource entries start, past room for the device's
    // sampler entries (metal_resource.h).
    uint64_t heapResourcesAt;
    mrhiMetalSlot slots[MRHI_METAL_FRAMES];
    mrhiMetalTransients sets[MRHI_METAL_FRAMES];
    uint64_t submitted;
    uint64_t reported;
    // Room for a frame's objects, as many as a frame has resources.
    id* objects;
    uint32_t objectLimit;
    mrhiMetalEncoder* encoder;
    bool lost;
    mrhiDeviceLossReason reason;
    char message[MRHI_LOSS_MESSAGE_BYTES];
    uint32_t messageLength;
} mrhiMetalFrames;

// Starts the frames of a device: success, or mrhi_errorPlatform when
// Metal makes no depth and stencil state.
mrhiResult mrhiMetalOpenFrames(mrhiMetalFrames* frames, mrhiDeviceRefusal* refusal);

// Waits for every running frame and releases what the frames keep.
void mrhiMetalCloseFrames(mrhiMetalFrames* frames);

// Records and commits a frame: success, or mrhi_errorMemory when Metal
// makes no buffer or transient the frame needs.
mrhiResult mrhiMetalSubmitFrame(mrhiMetalFrames* frames, const mrhiDriverFrame* frame,
                                uint64_t tag);

// Moves finished frames into events in order, their readbacks copied
// into the ring first; a failed command buffer is the device's loss.
size_t mrhiMetalPollFrames(mrhiMetalFrames* frames, mrhiDriverEvent* events, size_t capacity);

// Waits up to timeoutNs for a frame; true when it has finished.
MRHI_NODISCARD bool mrhiMetalWaitFrame(mrhiMetalFrames* frames, uint64_t tag, uint64_t timeoutNs);

#endif // MAUL_RHI_SRC_METAL_FRAME_H
