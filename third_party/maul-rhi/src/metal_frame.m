// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's frames. A frame is recorded at submission into
// command buffers on the device's lanes (metal_lanes.h): its uploads are copied into the
// slot's shared staging buffer, and its readbacks land in the slot's
// shared mirror of the readback ring, copied into the ring once the
// frame has finished. Declared resources are made for the frame in
// private memory, each its own object, and released as soon as the
// command buffers are committed, since they hold them until they finish.
// The query sets a frame resolves are cleared to 0 before its passes, so
// a query it never writes resolves to 0. The last command buffer's
// completion hands the frame's shared textures over and signals a
// semaphore, which waits take with their deadline; polls read the
// command buffers' status, and report a frame only once that completion
// has settled it, so that the core sees a hand-over by then.

#include "metal_frame.h"

#include "invariant.h"
#include "metal_encode.h"
#include "metal_guard.h"
#include "metal_lanes.h"
#include "metal_pipeline.h"
#include "metal_resource.h"
#include "metal_shared.h"
#include "metal_surface.h"

#include <sched.h>
#include <string.h>

// Clamps counted multi-draws' records: each thread copies a record of
// `words` words, setting the instance count of a record at or past the
// count to zero.
static const char s_clampSource[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct Shape { uint most; uint words; };\n"
    "kernel void clampRecords(device const uint* records [[buffer(0)]],\n"
    "                         device const uint* count [[buffer(1)]],\n"
    "                         device uint* clamped [[buffer(2)]],\n"
    "                         constant Shape& shape [[buffer(3)]],\n"
    "                         uint record [[thread_position_in_grid]])\n"
    "{\n"
    "    if (record >= shape.most) { return; }\n"
    "    uint at = record * shape.words;\n"
    "    for (uint word = 0; word < shape.words; ++word) {\n"
    "        clamped[at + word] = records[at + word];\n"
    "    }\n"
    "    if (record >= min(count[0], shape.most)) { clamped[at + 1] = 0; }\n"
    "}\n";

// Guards an indirect dispatch's counts as WebGPU's
// dispatchWorkgroupsIndirect does: one thread copies the three counts,
// or zeros when one passes `most`, the device's workgroupsPerDimension,
// or when the entry reads a flattened index (`indices`: 1 for
// workgroup_index, 2 for global_invocation_index) that the workgroups,
// or the workgroups times `invocations`, pass 32 bits for. The twin of
// src/d3d12_guard.hlsl and src/vulkan_guard.comp.
static const char s_guardSource[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct Guard { uint most; uint indices; uint invocations; };\n"
    "static bool times(uint a, uint b, thread uint& product)\n"
    "{\n"
    "    product = a * b;\n"
    "    return a == 0 || b <= 0xFFFFFFFFu / a;\n"
    "}\n"
    "kernel void guardDispatch(device const uint* counts [[buffer(0)]],\n"
    "                          device uint* guarded [[buffer(1)]],\n"
    "                          constant Guard& shape [[buffer(2)]])\n"
    "{\n"
    "    uint x = counts[0], y = counts[1], z = counts[2];\n"
    "    bool fits = x <= shape.most && y <= shape.most && z <= shape.most;\n"
    "    uint workgroups = 0, total = 0, threads = 0;\n"
    "    bool grouped = times(x, y, workgroups) && times(workgroups, z, total);\n"
    "    bool spread = grouped && times(total, shape.invocations, threads);\n"
    "    fits = fits && ((shape.indices & 1u) == 0 || grouped) &&\n"
    "           ((shape.indices & 2u) == 0 || spread);\n"
    "    guarded[0] = fits ? x : 0;\n"
    "    guarded[1] = fits ? y : 0;\n"
    "    guarded[2] = fits ? z : 0;\n"
    "}\n";

// Makes one of the library's kernels from its source and function name:
// nil when Metal does not.
static id<MTLComputePipelineState> MakeKernel(id<MTLDevice> device, const char* text,
                                              NSString* name)
{
    NSError* error = nil;
    NSString* source = [NSString stringWithUTF8String:text];
    id<MTLLibrary> library = [device newLibraryWithSource:source
                                                  options:mrhiMetalCompileOptions()
                                                    error:&error];
    id<MTLFunction> function = [library newFunctionWithName:name];
    id<MTLComputePipelineState> state =
        function == nil ? nil : [device newComputePipelineStateWithFunction:function error:&error];
    [function release];
    [library release];
    return state;
}

mrhiResult mrhiMetalOpenFrames(mrhiMetalFrames* frames)
{
    @autoreleasepool
    {
        MTLDepthStencilDescriptor* descriptor =
            [[[MTLDepthStencilDescriptor alloc] init] autorelease];
        frames->noDepth = [frames->device newDepthStencilStateWithDescriptor:descriptor];
        frames->clamp =
            frames->counted ? MakeKernel(frames->device, s_clampSource, @"clampRecords") : nil;
        frames->guard = MakeKernel(frames->device, s_guardSource, @"guardDispatch");
        frames->zeros = [frames->device newBufferWithLength:MRHI_METAL_ZERO_BYTES
                                                    options:MTLResourceStorageModeShared];
        if (frames->zeros != nil)
        {
            memset(frames->zeros.contents, 0, MRHI_METAL_ZERO_BYTES);
        }
    }
    return frames->noDepth != nil && frames->zeros != nil && frames->guard != nil &&
                   (frames->clamp != nil || !frames->counted)
               ? mrhi_success
               : mrhi_errorPlatform;
}

// Releases the command buffers a slot's frame committed and the
// timelines it handed over.
static void Release(mrhiMetalSlot* slot)
{
    mrhiMetalCommits* commits = &slot->commits;
    for (uint32_t i = 0; i < commits->count; ++i)
    {
        [commits->buffers[i] release];
        commits->buffers[i] = nil;
    }
    commits->count = 0;
    for (uint32_t i = 0; i < commits->handOverCount; ++i)
    {
        CFRelease(commits->handOvers[i].timeline);
    }
    commits->handOverCount = 0;
}

// Waits until the last completion has settled a frame whose command
// buffers have all completed: it runs just after.
static void Settle(const mrhiMetalCommits* commits)
{
    while (!atomic_load_explicit(&commits->settled, memory_order_acquire))
    {
        sched_yield();
    }
}

// The slot's state: the first command buffer that failed, else whether
// all have completed.
static MTLCommandBufferStatus StatusOf(const mrhiMetalSlot* slot, uint32_t* failedOut)
{
    MTLCommandBufferStatus status = MTLCommandBufferStatusCompleted;
    for (uint32_t i = 0; i < slot->commits.count; ++i)
    {
        MTLCommandBufferStatus one = slot->commits.buffers[i].status;
        if (one == MTLCommandBufferStatusError)
        {
            *failedOut = i;
            return one;
        }
        status = one != MTLCommandBufferStatusCompleted ? one : status;
    }
    return status;
}

static void Finish(mrhiMetalSlot* slot)
{
    if (slot->high > slot->low)
    {
        memcpy(slot->ring + slot->low, (const uint8_t*)slot->readback.contents + slot->low,
               (size_t)(slot->high - slot->low));
    }
    Release(slot);
    dispatch_release(slot->commits.done);
    slot->commits.done = nullptr;
    slot->tag = 0;
}

void mrhiMetalCloseFrames(mrhiMetalFrames* frames)
{
    for (uint64_t serial = frames->reported; serial < frames->submitted; ++serial)
    {
        mrhiMetalSlot* slot = &frames->slots[serial % MRHI_METAL_FRAMES];
        for (uint32_t i = 0; i < slot->commits.count; ++i)
        {
            [slot->commits.buffers[i] waitUntilCompleted];
        }
        Settle(&slot->commits);
        Release(slot);
        dispatch_release(slot->commits.done);
    }
    for (int i = 0; i < MRHI_METAL_FRAMES; ++i)
    {
        [frames->slots[i].staging release];
        [frames->slots[i].readback release];
        [frames->slots[i].clamped release];
    }
    [frames->clamp release];
    [frames->guard release];
    [frames->noDepth release];
    [frames->zeros release];
}

// Grows a slot's shared buffer to hold bytes: false when Metal makes
// none.
static bool Reserve(id<MTLDevice> device, id<MTLBuffer>* buffer, uint64_t bytes)
{
    if (bytes == 0 || (*buffer != nil && (*buffer).length >= bytes))
    {
        return true;
    }
    [*buffer release];
    *buffer = [device newBufferWithLength:(NSUInteger)bytes options:MTLResourceStorageModeShared];
    return *buffer != nil;
}

// Makes a declared resource for the frame, retained: nil when Metal
// makes nothing.
static id MakeTransient(id<MTLDevice> device, const mrhiDriverResource* resource)
{
    uint64_t handle = 0;
    if (resource->kind == mrhiDriverTransientBuffer)
    {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = resource->size;
        def.usage = resource->usage;
        (void)mrhiMetalCreateBuffer(device, &def, &handle);
    }
    else
    {
        mrhiTextureDef def = *resource->texture;
        def.usage = resource->usage;
        (void)mrhiMetalCreateTexture(device, &def, &handle);
    }
    return handle != 0 ? mrhiMetalObject(handle) : nil;
}

// Releases the frame's declared resources, from the first up to end.
static void ReleaseTransients(mrhiMetalFrames* frames, const mrhiDriverFrame* frame, uint32_t end)
{
    for (uint32_t i = 0; i < end; ++i)
    {
        mrhiDriverResourceKind kind = frame->resources[i].kind;
        if (kind == mrhiDriverTransientBuffer || kind == mrhiDriverTransientTexture)
        {
            [frames->objects[i] release];
        }
    }
}

// Releases the frame's images once its command buffer, which presents
// them, holds them.
static void ReleaseImages(const mrhiDriverFrame* frame)
{
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        if (frame->resources[i].kind == mrhiDriverSurfaceImage)
        {
            mrhiMetalReleaseImage(frame->resources[i].image);
        }
    }
}

// Names the frame's objects by slot: device objects as they are,
// declared ones made; false when Metal makes one not, with those made
// released.
static bool TakeObjects(mrhiMetalFrames* frames, const mrhiDriverFrame* frame)
{
    MRHI_ASSERT(frame->resourceCount <= frames->objectLimit);
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        bool transient = resource->kind == mrhiDriverTransientBuffer ||
                         resource->kind == mrhiDriverTransientTexture;
        if (resource->kind == mrhiDriverSurfaceImage)
        {
            frames->objects[i] = mrhiMetalImageTexture(resource->image);
            continue;
        }
        frames->objects[i] = !resource->needed ? nil
                             : transient       ? MakeTransient(frames->device, resource)
                                               : mrhiMetalObject(resource->handle);
        if (transient && resource->needed && frames->objects[i] == nil)
        {
            ReleaseTransients(frames, frame, i);
            return false;
        }
    }
    return true;
}

// Clears a query set, opening the blit encoder that clears the frame's
// sets on the first.
static void ClearSet(id<MTLCommandBuffer> commands, id<MTLBlitCommandEncoder>* blit, uint64_t set)
{
    if (*blit == nil)
    {
        *blit = [commands blitCommandEncoder];
    }
    id<MTLBuffer> results = mrhiMetalObject(set);
    [*blit fillBuffer:results range:NSMakeRange(0, results.length) value:0];
}

// Clears every query set the frame resolves: a query the frame has not
// written reads 0, and a set's results are seen only through a resolve.
static void ClearQueries(id<MTLCommandBuffer> commands, const mrhiDriverFrame* frame)
{
    id<MTLBlitCommandEncoder> blit = nil;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        for (uint32_t chunk = pass->firstChunk; chunk != 0; chunk = frame->chunks[chunk - 1].next)
        {
            const mrhiCommandChunk* at = &frame->chunks[chunk - 1];
            for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
            {
                // A timestamp set's queries the frame did not write
                // resolve as zeros (metal_copy.m).
                if (at->commands[i].type == mrhiCommandResolveQueries &&
                    !mrhiMetalIsTimestamps(at->commands[i].b))
                {
                    ClearSet(commands, &blit, at->commands[i].b);
                }
            }
        }
    }
    [blit endEncoding];
}

// Whether a pass resolves a timestamp set.
static bool ResolvesTimestamps(const mrhiDriverFrame* frame, const mrhiDriverPass* pass)
{
    for (uint32_t chunk = pass->firstChunk; chunk != 0; chunk = frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            if (at->commands[i].type == mrhiCommandResolveQueries &&
                mrhiMetalIsTimestamps(at->commands[i].b))
            {
                return true;
            }
        }
    }
    return false;
}

// Encodes the frame's passes into command buffers on its lanes and
// commits them, the last completion signalling the slot's semaphore.
static void Record(mrhiMetalFrames* frames, mrhiMetalSlot* slot, const mrhiDriverFrame* frame)
{
    mrhiMetalCommits* commits = &slot->commits;
    commits->done = dispatch_semaphore_create(0);
    commits->count = 0;
    // One more than the buffers committed, so that the frame is not done
    // before its last buffer is committed.
    atomic_store_explicit(&commits->running, 1, memory_order_relaxed);
    atomic_store_explicit(&commits->settled, false, memory_order_relaxed);
    commits->handOverCount = 0;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (resource->sharedSignal != 0)
        {
            IOSurfaceRef timeline = mrhiMetalTimelineOf(resource->handle);
            MRHI_ASSERT(resource->kind == mrhiDriverDeviceTexture && timeline != nullptr);
            CFRetain(timeline);
            commits->handOvers[commits->handOverCount++] =
                (mrhiMetalHandOver){.timeline = timeline, .from = resource->sharedSignal - 1};
        }
    }
    id<MTLCommandBuffer> commands = mrhiMetalBeginLanes(&frames->lanes, frame, commits);
    mrhiMetalEncoder* encoder = frames->encoder;
    *encoder = (mrhiMetalEncoder){
        .frame = frame,
        .objects = frames->objects,
        .staging = slot->staging,
        .readback = slot->readback,
        .zeros = frames->zeros,
        .clamp = frames->clamp,
        .clamped = slot->clamped,
        .guard = frames->guard,
        .workgroupsPerDimension = frames->workgroupsPerDimension,
        .heapResourcesAt = frames->heapResourcesAt,
        .commands = commands,
        .noDepth = frames->noDepth,
        .low = UINT64_MAX,
    };
    ClearQueries(commands, frame);
    bool presents = false;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        if (pass->native)
        {
            mrhiMetalNativePass(&frames->lanes, pass);
            continue;
        }
        encoder->commands =
            mrhiMetalEnterPass(&frames->lanes, pass, ResolvesTimestamps(frame, pass));
        mrhiMetalEncodePass(encoder, pass);
        mrhiMetalLeavePass(&frames->lanes, pass);
    }
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        presents = presents || frame->resources[i].kind == mrhiDriverSurfaceImage;
    }
    // Every image the frame acquired is presented after its work, used or
    // not, as the core expects; passes touching one run on the graphics
    // lane.
    commands = mrhiMetalEndLanes(&frames->lanes, presents);
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        if (frame->resources[i].kind == mrhiDriverSurfaceImage)
        {
            mrhiMetalPresent(commands, frame->resources[i].image);
        }
    }
    mrhiMetalFinishLanes(&frames->lanes);
    mrhiMetalCompleted(commits);
    slot->ring = frame->readbackRing;
    slot->low = encoder->low;
    slot->high = encoder->high;
}

mrhiResult mrhiMetalSubmitFrame(mrhiMetalFrames* frames, const mrhiDriverFrame* frame, uint64_t tag)
{
    mrhiMetalSlot* slot = &frames->slots[frames->submitted % MRHI_METAL_FRAMES];
    MRHI_ASSERT(frames->submitted - frames->reported < MRHI_METAL_FRAMES && slot->tag == 0);
    bool made = false;
    @autoreleasepool
    {
        made = Reserve(frames->device, &slot->staging, frame->stagingBytes) &&
               Reserve(frames->device, &slot->readback, frame->readbackBytes) &&
               Reserve(frames->device, &slot->clamped, mrhiMetalClampedBytes(frame)) &&
               TakeObjects(frames, frame);
        if (made)
        {
            if (frame->stagingBytes > 0)
            {
                memcpy(slot->staging.contents, frame->staging, (size_t)frame->stagingBytes);
            }
            Record(frames, slot, frame);
            ReleaseTransients(frames, frame, frame->resourceCount);
            ReleaseImages(frame);
        }
    }
    if (!made)
    {
        return mrhi_errorCapacity;
    }
    slot->tag = tag;
    ++frames->submitted;
    return mrhi_success;
}

// Keeps the failed command buffer's error as the loss's message.
static void Lose(mrhiMetalFrames* frames, const mrhiMetalSlot* slot, uint32_t failed)
{
    frames->lost = true;
    @autoreleasepool
    {
        const char* text = slot->commits.buffers[failed].error.localizedDescription.UTF8String;
        size_t length = text != nullptr ? strlen(text) : 0;
        length = length < MRHI_LOSS_MESSAGE_BYTES ? length : MRHI_LOSS_MESSAGE_BYTES;
        while (length > 0 && length < strlen(text) && ((unsigned char)text[length] & 0xC0) == 0x80)
        {
            --length;
        }
        if (length > 0)
        {
            memcpy(frames->message, text, length);
        }
        frames->messageLength = (uint32_t)length;
    }
}

size_t mrhiMetalPollFrames(mrhiMetalFrames* frames, mrhiDriverEvent* events, size_t capacity)
{
    size_t moved = 0;
    while (moved < capacity && !frames->lost && frames->reported < frames->submitted)
    {
        mrhiMetalSlot* slot = &frames->slots[frames->reported % MRHI_METAL_FRAMES];
        uint32_t failed = 0;
        MTLCommandBufferStatus status = StatusOf(slot, &failed);
        if (status == MTLCommandBufferStatusError)
        {
            Lose(frames, slot, failed);
            events[moved++] = (mrhiDriverEvent){.tag = 0, .outcome = mrhi_errorDeviceLost};
            break;
        }
        if (status != MTLCommandBufferStatusCompleted ||
            !atomic_load_explicit(&slot->commits.settled, memory_order_acquire))
        {
            break;
        }
        events[moved++] = (mrhiDriverEvent){.tag = slot->tag, .outcome = mrhi_success};
        Finish(slot);
        ++frames->reported;
    }
    return moved;
}

bool mrhiMetalWaitFrame(mrhiMetalFrames* frames, uint64_t tag, uint64_t timeoutNs)
{
    for (uint64_t serial = frames->reported; serial < frames->submitted; ++serial)
    {
        mrhiMetalSlot* slot = &frames->slots[serial % MRHI_METAL_FRAMES];
        if (slot->tag != tag)
        {
            continue;
        }
        dispatch_time_t deadline = timeoutNs >= (uint64_t)INT64_MAX
                                       ? DISPATCH_TIME_FOREVER
                                       : dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeoutNs);
        if (dispatch_semaphore_wait(slot->commits.done, deadline) != 0)
        {
            return false;
        }
        // Signalled again, so that later waits for the frame pass; and
        // settled, which the completion marks just after the signal, so
        // that the poll that follows reports the frame.
        dispatch_semaphore_signal(slot->commits.done);
        Settle(&slot->commits);
        return true;
    }
    return true;
}
