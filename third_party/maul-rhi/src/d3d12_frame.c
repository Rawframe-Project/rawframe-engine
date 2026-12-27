// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 device's frames (d3d12_frame.h). A frame's passes run on its
// lanes' queues (d3d12_lanes.h), and its end runs on the direct queue
// after every lane's work and signals the fence with its serial, so a
// poll reads one counter to know every frame finished, and a slot is
// reused only once the core has been told its frame finished. A frame is
// recorded whole before any of it runs, so one that fails runs nothing. A frame's
// transients are taken at its submit and kept when it finishes
// (d3d12_transient.h): placed where the core put them in the slot's heap,
// which grows as frames need, or committed on their own, and released at
// its end, where the heap's tier cannot mix buffers and textures, or
// D3D12 makes no heap.

#include "d3d12_frame.h"

#include "allocator.h"
#include "d3d12_barrier.h"
#include "d3d12_lanes.h"
#include "d3d12_record.h"
#include "d3d12_refusal.h"
#include "invariant.h"

#include "generated/d3d12_expand.h"
#include "generated/d3d12_guard.h"

#include <stdalign.h>
#include <string.h>

// Makes a buffer in an upload or readback heap, in the state that heap
// keeps, and maps it: nullptr when D3D12 makes none.
static ID3D12Resource* MakeMapped(ID3D12Device* device, D3D12_HEAP_TYPE type, uint64_t size,
                                  uint8_t** bytesOut, mrhiDeviceRefusal* refusal)
{
    const D3D12_HEAP_PROPERTIES heap = {.Type = type};
    const D3D12_RESOURCE_DESC desc = {
        .Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
        .Width = size,
        .Height = 1,
        .DepthOrArraySize = 1,
        .MipLevels = 1,
        .SampleDesc = {.Count = 1},
        .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
    };
    D3D12_RESOURCE_STATES state = type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ
                                                                 : D3D12_RESOURCE_STATE_COPY_DEST;
    ID3D12Resource* resource = nullptr;
    if (!mrhiD3d12Took(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE,
                                                            &desc, state, nullptr,
                                                            &IID_ID3D12Resource, (void**)&resource),
                       refusal, mrhi_refusedMemory, size))
    {
        return nullptr;
    }
    // The host never reads an upload buffer, and reads the readback
    // buffer whole.
    const D3D12_RANGE none = {0, 0};
    void* mapped = nullptr;
    if (!mrhiD3d12Took(ID3D12Resource_Map(
                           resource, 0, type == D3D12_HEAP_TYPE_UPLOAD ? &none : nullptr, &mapped),
                       refusal, mrhi_refusedMemory, size))
    {
        ID3D12Resource_Release(resource);
        return nullptr;
    }
    *bytesOut = mapped;
    return resource;
}

static ID3D12DescriptorHeap* MakeHeap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
                                      uint32_t count, bool visible, mrhiDeviceRefusal* refusal)
{
    const D3D12_DESCRIPTOR_HEAP_DESC desc = {
        .Type = type,
        .NumDescriptors = count,
        .Flags =
            visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE,
    };
    ID3D12DescriptorHeap* heap = nullptr;
    return mrhiD3d12Took(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap,
                                                           (void**)&heap),
                         refusal, mrhi_refusedDescriptors, count)
               ? heap
               : nullptr;
}

// The descriptors a shader-visible heap of total leaves its ring past
// count regions of each: 0 when they fill it.
static uint32_t RingRoom(uint32_t total, uint32_t count, uint32_t each)
{
    uint64_t regions = (uint64_t)count * each;
    return regions < total ? total - (uint32_t)regions : 0;
}

bool mrhiD3d12HeapsFit(uint32_t count, uint32_t entries, uint32_t samplers)
{
    return RingRoom(D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1, count, entries) >=
               MRHI_D3D12_RING_FLOOR &&
           RingRoom(D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE, count, samplers) >=
               MRHI_D3D12_RING_FLOOR;
}

// The lists a lane of a slot takes: one a batch, and each native pass
// one more on the direct lane, besides its own.
static uint32_t ListLimit(uint32_t batchLimit, mrhiD3d12Lane lane)
{
    return batchLimit + (lane == mrhiD3d12LaneDirect ? MRHI_MAX_NATIVE_PASSES : 0);
}

// The records a frame's commands take, each of which is one binding at
// most.
static uint32_t RecordsOf(const mrhiDeviceBudgets* limits)
{
    uint32_t records = limits->frameCommandBytes / (uint32_t)sizeof(mrhiCommand);
    return records > 0 ? records : 1;
}

// The sampler descriptors a slot's ring takes, past count heaps of samplers
// each.
static uint32_t SamplerLimit(const mrhiDeviceBudgets* limits, uint32_t count, uint32_t samplers)
{
    uint32_t records = RecordsOf(limits);
    uint32_t room = RingRoom(D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE, count, samplers);
    return records < room ? records : room;
}

mrhiD3d12FrameRoom mrhiD3d12PlanFrames(mrhiLayout* layout, const mrhiDeviceBudgets* limits,
                                       uint32_t slots)
{
    mrhiD3d12FrameRoom room = {0};
    // The counts the frames keep in 32 bits, which a budget that would
    // pass them refuses here. A frame runs a batch a pass at most, beside
    // its last; a slot's lists are its lanes' ListLimit, its runs those
    // and one more each native pass. The targets are a multiple of 8, so
    // their heap's one more descriptor fits too.
    room.batchLimit = mrhiLayoutPlus32(layout, limits->framePasses, 2);
    uint32_t lists =
        mrhiLayoutPlus32(layout, mrhiLayoutTimes32(layout, mrhiD3d12LaneCount, room.batchLimit),
                         MRHI_MAX_NATIVE_PASSES);
    room.runLimit = mrhiLayoutPlus32(layout, lists, MRHI_MAX_NATIVE_PASSES);
    room.targetLimit = mrhiLayoutTimes32(layout, limits->framePasses, MRHI_MAX_COLOR_TARGETS);
    room.clearLimit = mrhiLayoutPlus32(layout, limits->frameResources, MRHI_D3D12_CLEAR_VIEWS);
    room.slots = mrhiLayoutAdd(layout, slots, sizeof(mrhiD3d12Slot), alignof(mrhiD3d12Slot));
    room.lists =
        mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, slots, lists),
                      sizeof(ID3D12GraphicsCommandList*), alignof(ID3D12GraphicsCommandList*));
    room.runs = mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, slots, room.runLimit),
                              sizeof(ID3D12CommandList*), alignof(ID3D12CommandList*));
    room.batches = mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, slots, room.batchLimit),
                                 sizeof(mrhiD3d12Batch), alignof(mrhiD3d12Batch));
    size_t passes = mrhiLayoutPlus(layout, limits->framePasses, 1);
    room.passLanes = mrhiLayoutAdd(layout, passes, sizeof(mrhiD3d12Lane), alignof(mrhiD3d12Lane));
    room.passBatches = mrhiLayoutAdd(layout, passes, sizeof(uint32_t), alignof(uint32_t));
    room.followed = mrhiLayoutAdd(layout, passes, sizeof(bool), alignof(bool));
    room.table = mrhiLayoutAdd(layout, limits->frameResources, sizeof(mrhiD3d12Object),
                               alignof(mrhiD3d12Object));
    // Each slot's used and kept transients.
    room.transients = mrhiLayoutAdd(
        layout, mrhiLayoutTimes(layout, mrhiLayoutTimes(layout, slots, 2), limits->frameResources),
        sizeof(mrhiD3d12Transient), alignof(mrhiD3d12Transient));
    room.readbacks = mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, slots, limits->readbacks),
                                   sizeof(mrhiD3d12Range), alignof(mrhiD3d12Range));
    uint64_t retirees = (uint64_t)limits->buffers + limits->textures + limits->views +
                        limits->samplers + limits->querySets + limits->pipelines + limits->heaps;
    room.retireCapacity = retirees < UINT32_MAX ? (uint32_t)retirees : UINT32_MAX;
    room.retirees = mrhiLayoutAdd(layout, room.retireCapacity, sizeof(mrhiD3d12Retiree),
                                  alignof(mrhiD3d12Retiree));
    // For the largest ring, of a device without heaps.
    uint32_t samplers = SamplerLimit(limits, 0, 0);
    room.samplerNumbers = mrhiLayoutAdd(layout, samplers, sizeof(uint64_t), alignof(uint64_t));
    room.samplerPlaces = mrhiLayoutAdd(layout, mrhiD3d12SamplerPlaces(samplers),
                                       sizeof(mrhiD3d12SamplerRun), alignof(mrhiD3d12SamplerRun));
    return room;
}

void mrhiD3d12LayFrames(mrhiD3d12Frames* frames, unsigned char* block,
                        const mrhiD3d12FrameRoom* room, const mrhiDeviceBudgets* limits,
                        uint32_t slots)
{
    frames->slots = (mrhiD3d12Slot*)(block + room->slots);
    frames->slotCount = slots;
    frames->table = (mrhiD3d12Object*)(block + room->table);
    frames->resourceLimit = limits->frameResources;
    // Each pass takes a view of each color target and one of its depth
    // target at most.
    frames->targetLimit = room->targetLimit;
    frames->depthLimit = limits->framePasses;
    // Each binding of a table is a record of the frame's commands, and
    // takes one descriptor at most, as each clear does, the library's of
    // new buffers among them, and the first draw of the frame whose
    // arguments a kernel reads from a buffer; a slot's rings take what its
    // shader-visible heaps hold past the program's heaps at most.
    uint32_t records = RecordsOf(limits);
    frames->clearLimit = room->clearLimit;
    uint32_t views = RingRoom(D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1,
                              frames->heapCount, frames->heapEntries);
    uint64_t viewRecords = (uint64_t)records + limits->frameResources;
    frames->viewLimit = viewRecords < views ? (uint32_t)viewRecords : views;
    frames->samplerLimit = SamplerLimit(limits, frames->heapCount, frames->heapSamplers);
    frames->samplerRuns = (mrhiD3d12SamplerRuns){
        .numbers = (uint64_t*)(block + room->samplerNumbers),
        .places = (mrhiD3d12SamplerRun*)(block + room->samplerPlaces),
        .placeCount = mrhiD3d12SamplerPlaces(frames->samplerLimit),
        .capacity = frames->samplerLimit,
    };
    // Each indirect draw or dispatch is a record, larger than the
    // arguments it copies or guards; each counted draw expanded takes an
    // indexed draw's arguments and the vertex information. The buffer is
    // made at a slot's first indirect work.
    frames->scratchBytes = limits->frameCommandBytes +
                           (uint64_t)limits->frameIndirectDraws *
                               (sizeof(D3D12_DRAW_INDEXED_ARGUMENTS) + 2 * sizeof(uint32_t));
    frames->readbackLimit = limits->readbacks;
    frames->uploadBytes = limits->frameUploadBytes;
    // After the core's part, where each indirect draw a kernel expands has
    // its record: a draw is a record of the frame's commands.
    frames->placesAt = (frames->uploadBytes + 15) & ~UINT64_C(15);
    frames->placeLimit = records;
    frames->readbackSize = limits->readbackBytes;
    frames->retirees = (mrhiD3d12Retiree*)(block + room->retirees);
    frames->retireCapacity = room->retireCapacity;
    mrhiD3d12Lanes* lanes = &frames->lanes;
    lanes->device = frames->device;
    lanes->queues[mrhiD3d12LaneDirect] = frames->queue;
    lanes->recorder = &frames->recorder;
    lanes->batchLimit = room->batchLimit;
    lanes->runLimit = room->runLimit;
    lanes->passLanes = (mrhiD3d12Lane*)(block + room->passLanes);
    lanes->passBatches = (uint32_t*)(block + room->passBatches);
    lanes->followed = (bool*)(block + room->followed);
    mrhiD3d12Transient* transients = (mrhiD3d12Transient*)(block + room->transients);
    mrhiD3d12Range* readbacks = (mrhiD3d12Range*)(block + room->readbacks);
    ID3D12GraphicsCommandList** lists = (ID3D12GraphicsCommandList**)(block + room->lists);
    ID3D12CommandList** runs = (ID3D12CommandList**)(block + room->runs);
    mrhiD3d12Batch* batches = (mrhiD3d12Batch*)(block + room->batches);
    for (uint32_t i = 0; i < slots; ++i)
    {
        mrhiD3d12Slot* slot = &frames->slots[i];
        *slot = (mrhiD3d12Slot){
            .lanes = {.runs = runs + (size_t)i * lanes->runLimit,
                      .batches = batches + (size_t)i * lanes->batchLimit},
            .transients = {.used = transients + (size_t)i * 2 * limits->frameResources,
                           .kept = transients + ((size_t)i * 2 + 1) * limits->frameResources,
                           .limit = limits->frameResources},
            .readbacks = readbacks + (size_t)i * limits->readbacks,
        };
        // A list not made yet is null: the block comes from the
        // program's allocator as it is.
        for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
        {
            lanes->listLimit[lane] = ListLimit(room->batchLimit, (mrhiD3d12Lane)lane);
            slot->lanes.lists[lane] = lists;
            for (uint32_t list = 0; list < lanes->listLimit[lane]; ++list)
            {
                lists[list] = nullptr;
            }
            lists += lanes->listLimit[lane];
        }
    }
}

MRHI_NODISCARD static bool OpenSlot(mrhiD3d12Frames* frames, mrhiD3d12Slot* slot,
                                    mrhiDeviceRefusal* refusal)
{
    ID3D12Device* device = frames->device;
    for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
    {
        if (!mrhiD3d12Took(ID3D12Device_CreateCommandAllocator(
                               device, mrhiD3d12ListType((mrhiD3d12Lane)lane),
                               &IID_ID3D12CommandAllocator, (void**)&slot->lanes.allocators[lane]),
                           refusal, mrhi_refusedQueue, 0))
        {
            return false;
        }
    }
    // A frame of the direct lane's work alone takes these.
    ID3D12GraphicsCommandList** parts = slot->lanes.lists[mrhiD3d12LaneDirect];
    for (uint32_t i = 0; i < 1 + MRHI_MAX_NATIVE_PASSES; ++i)
    {
        if (!mrhiD3d12Took(
                ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                               slot->lanes.allocators[mrhiD3d12LaneDirect], nullptr,
                                               &IID_ID3D12GraphicsCommandList, (void**)&parts[i]),
                refusal, mrhi_refusedQueue, 0) ||
            !mrhiD3d12Took(ID3D12GraphicsCommandList_Close(parts[i]), refusal, mrhi_refusedQueue,
                           0))
        {
            return false;
        }
    }
    // One view past each ring, which every clear of a new texture takes.
    slot->targetHeap =
        MakeHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, frames->targetLimit + 1, false, refusal);
    slot->depthHeap =
        MakeHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, frames->depthLimit + 1, false, refusal);
    slot->viewHeap =
        MakeHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                 frames->heapCount * frames->heapEntries + frames->viewLimit, true, refusal);
    slot->samplerHeap =
        MakeHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
                 frames->heapCount * frames->heapSamplers + frames->samplerLimit, true, refusal);
    slot->clearHeap = MakeHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, frames->clearLimit,
                               false, refusal);
    slot->staging = MakeMapped(device, D3D12_HEAP_TYPE_UPLOAD,
                               frames->placesAt + frames->placeLimit * sizeof(uint32_t),
                               &slot->stagingBytes, refusal);
    return slot->targetHeap != nullptr && slot->depthHeap != nullptr && slot->viewHeap != nullptr &&
           slot->samplerHeap != nullptr && slot->clearHeap != nullptr && slot->staging != nullptr;
}

// The command signature of an indirect draw or dispatch reading its
// arguments alone: nullptr when D3D12 makes none.
static ID3D12CommandSignature* SignatureOf(ID3D12Device* device, mrhiD3d12Indirect kind,
                                           mrhiDeviceRefusal* refusal)
{
    static const D3D12_INDIRECT_ARGUMENT_TYPE types[] = {
        [mrhiD3d12IndirectDraw] = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW,
        [mrhiD3d12IndirectDrawIndexed] = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED,
        [mrhiD3d12IndirectDispatch] = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH,
    };
    static const UINT strides[] = {
        [mrhiD3d12IndirectDraw] = sizeof(D3D12_DRAW_ARGUMENTS),
        [mrhiD3d12IndirectDrawIndexed] = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS),
        [mrhiD3d12IndirectDispatch] = sizeof(D3D12_DISPATCH_ARGUMENTS),
    };
    const D3D12_INDIRECT_ARGUMENT_DESC argument = {.Type = types[kind]};
    const D3D12_COMMAND_SIGNATURE_DESC desc = {
        .ByteStride = strides[kind],
        .NumArgumentDescs = 1,
        .pArgumentDescs = &argument,
    };
    ID3D12CommandSignature* signature = nullptr;
    return mrhiD3d12Took(ID3D12Device_CreateCommandSignature(device, &desc, nullptr,
                                                             &IID_ID3D12CommandSignature,
                                                             (void**)&signature),
                         refusal, mrhi_refusedProgram, 0)
               ? signature
               : nullptr;
}

// Makes the command signatures and the zeros resolves and clears copy,
// which D3D12 zeroes as it commits them, with set bytes beside them on a
// device that fills transients. The library's kernels are made with
// the first pipeline that may need each (d3d12_device.c).
MRHI_NODISCARD static bool OpenShared(mrhiD3d12Frames* frames, mrhiDeviceRefusal* refusal)
{
    frames->guard =
        (mrhiD3d12Kernel){.dxil = mrhiD3d12GuardDxil, .bytes = sizeof(mrhiD3d12GuardDxil)};
    frames->expand =
        (mrhiD3d12Kernel){.dxil = mrhiD3d12ExpandDxil, .bytes = sizeof(mrhiD3d12ExpandDxil)};
    bool made = true;
    for (int i = 0; i < mrhiD3d12IndirectCount; ++i)
    {
        frames->signatures[i] = SignatureOf(frames->device, (mrhiD3d12Indirect)i, refusal);
        made = made && frames->signatures[i] != nullptr;
    }
    if (made)
    {
        const mrhiBufferDef def = {.size = MRHI_D3D12_ZERO_BYTES};
        frames->zeros = mrhiD3d12CommitBuffer(frames->objects, &def, refusal);
        made = frames->zeros != nullptr;
    }
    if (made && frames->fills)
    {
        uint8_t* bytes = nullptr;
        frames->ones = MakeMapped(frames->device, D3D12_HEAP_TYPE_UPLOAD, MRHI_D3D12_ZERO_BYTES,
                                  &bytes, refusal);
        made = frames->ones != nullptr;
        if (made)
        {
            memset(bytes, 0xFF, MRHI_D3D12_ZERO_BYTES);
        }
    }
    return made;
}

// Makes the compute and copy queues and each lane's fence, and compares
// the compute and direct queues' timestamp frequencies: whether D3D12
// made them all.
MRHI_NODISCARD static bool OpenLanes(mrhiD3d12Lanes* lanes, mrhiDeviceRefusal* refusal)
{
    bool made = true;
    for (int lane = 0; lane < mrhiD3d12LaneCount && made; ++lane)
    {
        if (lane != mrhiD3d12LaneDirect)
        {
            const D3D12_COMMAND_QUEUE_DESC desc = {.Type = mrhiD3d12ListType((mrhiD3d12Lane)lane)};
            made = mrhiD3d12Took(ID3D12Device_CreateCommandQueue(lanes->device, &desc,
                                                                 &IID_ID3D12CommandQueue,
                                                                 (void**)&lanes->queues[lane]),
                                 refusal, mrhi_refusedQueue, 0);
        }
        made = made && mrhiD3d12Took(
                           ID3D12Device_CreateFence(lanes->device, 0, D3D12_FENCE_FLAG_NONE,
                                                    &IID_ID3D12Fence, (void**)&lanes->fences[lane]),
                           refusal, mrhi_refusedQueue, 0);
    }
    UINT64 direct = 0;
    UINT64 compute = 0;
    lanes->computeTimes = made &&
                          SUCCEEDED(ID3D12CommandQueue_GetTimestampFrequency(
                              lanes->queues[mrhiD3d12LaneDirect], &direct)) &&
                          SUCCEEDED(ID3D12CommandQueue_GetTimestampFrequency(
                              lanes->queues[mrhiD3d12LaneCompute], &compute)) &&
                          direct == compute;
    return made;
}

mrhiResult mrhiD3d12OpenFrames(mrhiD3d12Frames* frames, mrhiDeviceRefusal* refusal)
{
    if (!mrhiD3d12Took(ID3D12Device_CreateFence(frames->device, 0, D3D12_FENCE_FLAG_NONE,
                                                &IID_ID3D12Fence, (void**)&frames->fence),
                       refusal, mrhi_refusedQueue, 0) ||
        !OpenLanes(&frames->lanes, refusal))
    {
        return mrhi_errorCapacity;
    }
    frames->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (frames->event == nullptr)
    {
        mrhiRefusePart(refusal, mrhi_refusedQueue, 0, HRESULT_FROM_WIN32(GetLastError()));
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {0};
    frames->placing =
        SUCCEEDED(ID3D12Device_CheckFeatureSupport(frames->device, D3D12_FEATURE_D3D12_OPTIONS,
                                                   &options, sizeof(options))) &&
        options.ResourceHeapTier >= D3D12_RESOURCE_HEAP_TIER_2;
    bool made = frames->event != nullptr && OpenShared(frames, refusal);
    for (uint32_t i = 0; i < frames->slotCount && made; ++i)
    {
        made = OpenSlot(frames, &frames->slots[i], refusal);
    }
    if (made && frames->readbackSize > 0)
    {
        frames->readback = MakeMapped(frames->device, D3D12_HEAP_TYPE_READBACK,
                                      frames->readbackSize, &frames->readbackBytes, refusal);
        made = frames->readback != nullptr;
    }
    return made ? mrhi_success : mrhi_errorCapacity;
}

static void Retire(mrhiD3d12Frames* frames, const mrhiD3d12Retiree* retiree)
{
    if (retiree->kind == mrhiD3d12KindPipeline)
    {
        mrhiD3d12ReleasePipeline(frames->pipelines, retiree->handle);
    }
    else
    {
        mrhiD3d12ReleaseObject(frames->objects, retiree->kind, retiree->handle);
    }
}

// Releases the objects whose frame has finished: all of them with no
// frame left to wait for.
static void RetireUpTo(mrhiD3d12Frames* frames, uint64_t serial)
{
    while (frames->retireCount > 0 && frames->retirees[frames->retireFirst].serial <= serial)
    {
        Retire(frames, &frames->retirees[frames->retireFirst]);
        frames->retireFirst = (frames->retireFirst + 1) % frames->retireCapacity;
        --frames->retireCount;
    }
}

void mrhiD3d12RetireLater(mrhiD3d12Frames* frames, mrhiD3d12Kind kind, uint64_t handle)
{
    // Every handle waits at most once, so the queue never fills.
    MRHI_ASSERT(frames->retireCount < frames->retireCapacity);
    uint32_t at = (frames->retireFirst + frames->retireCount) % frames->retireCapacity;
    frames->retirees[at] =
        (mrhiD3d12Retiree){.serial = frames->submitted + 1, .handle = handle, .kind = kind};
    ++frames->retireCount;
}

// Waits, without end, until a fence reaches a value or the device is
// removed, which takes it past every value. The event is the device's one,
// so a wait that ran out of time earlier may wake this one before its own
// value: the fence is asked again. A fence that takes no wait is one of a
// device that is gone.
static void WaitOn(mrhiD3d12Frames* frames, ID3D12Fence* fence, uint64_t value)
{
    while (ID3D12Fence_GetCompletedValue(fence) < value)
    {
        (void)ResetEvent(frames->event);
        if (FAILED(ID3D12Fence_SetEventOnCompletion(fence, value, frames->event)))
        {
            return;
        }
        (void)WaitForSingleObject(frames->event, INFINITE);
    }
}

static void WaitFor(mrhiD3d12Frames* frames, uint64_t serial)
{
    WaitOn(frames, frames->fence, serial);
}

// After a frame failed with some of its work queued, which no serial
// counts: waits for each queue to finish what it holds, so that the
// slot's lists, allocators and transients are not released under it.
// The lanes queued nothing past their first failed wait or signal, so
// every queued wait passes by itself; every queue is signalled before
// any is waited for. A queue that takes no signal, as on a removed
// device, is not waited for.
static void Drain(mrhiD3d12Frames* frames)
{
    mrhiD3d12Lanes* lanes = &frames->lanes;
    bool signalled[mrhiD3d12LaneCount] = {0};
    for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
    {
        signalled[lane] = SUCCEEDED(ID3D12CommandQueue_Signal(
            lanes->queues[lane], lanes->fences[lane], ++lanes->values[lane]));
    }
    for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
    {
        if (signalled[lane])
        {
            WaitOn(frames, lanes->fences[lane], lanes->values[lane]);
        }
    }
}

// Releases a COM object, if there is one.
static void Drop(void* object)
{
    if (object != nullptr)
    {
        IUnknown_Release((IUnknown*)object);
    }
}

void mrhiD3d12WaitIdle(mrhiD3d12Frames* frames)
{
    WaitFor(frames, frames->submitted);
}

void mrhiD3d12CloseFrames(mrhiD3d12Frames* frames)
{
    if (frames->fence != nullptr && frames->event != nullptr)
    {
        WaitFor(frames, frames->submitted);
    }
    RetireUpTo(frames, UINT64_MAX);
    for (uint32_t i = 0; i < frames->slotCount; ++i)
    {
        mrhiD3d12Slot* slot = &frames->slots[i];
        mrhiD3d12CloseTransients(&slot->transients);
        Drop(slot->scratch);
        Drop(slot->staging);
        Drop(slot->targetHeap);
        Drop(slot->depthHeap);
        Drop(slot->viewHeap);
        Drop(slot->samplerHeap);
        Drop(slot->clearHeap);
        for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
        {
            for (uint32_t list = 0; list < frames->lanes.listLimit[lane]; ++list)
            {
                Drop(slot->lanes.lists[lane][list]);
            }
            Drop(slot->lanes.allocators[lane]);
        }
    }
    for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
    {
        Drop(frames->lanes.fences[lane]);
        if (lane != mrhiD3d12LaneDirect)
        {
            Drop(frames->lanes.queues[lane]);
        }
    }
    for (int i = 0; i < mrhiD3d12IndirectCount; ++i)
    {
        Drop(frames->signatures[i]);
    }
    Drop(frames->expand.state);
    Drop(frames->expand.root);
    Drop(frames->guard.state);
    Drop(frames->guard.root);
    Drop(frames->zeros);
    Drop(frames->ones);
    Drop(frames->readback);
    if (frames->event != nullptr)
    {
        (void)CloseHandle(frames->event);
    }
    Drop(frames->fence);
}

// Fills the frame's table, its transients taken in the slot: whether
// D3D12 made them all.
MRHI_NODISCARD static bool TakeObjects(const mrhiD3d12Frames* frames, mrhiD3d12Slot* slot,
                                       const mrhiDriverFrame* frame)
{
    MRHI_ASSERT(frame->resourceCount <= frames->resourceLimit);
    bool found = true;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        mrhiD3d12Object* object = &frames->table[i];
        // Every lane's state is the common one, 0.
        *object = (mrhiD3d12Object){.initial = D3D12_RESOURCE_STATE_COMMON};
        if (!resource->needed)
        {
            continue;
        }
        switch (resource->kind)
        {
        case mrhiDriverTransientTexture:
        case mrhiDriverTransientBuffer:
            continue;
        case mrhiDriverDeviceTexture:
        {
            const mrhiD3d12Texture* texture = &frames->objects->textures[resource->handle - 1];
            object->resource = texture->resource;
            object->activate = texture->fresh;
            object->number = texture->number;
            object->texture = &texture->def;
            break;
        }
        case mrhiDriverDeviceBuffer:
        {
            const mrhiD3d12Buffer* buffer = &frames->objects->buffers[resource->handle - 1];
            object->resource = buffer->resource;
            object->number = buffer->number;
            object->activate = buffer->fresh;
            break;
        }
        default:
            MRHI_ASSERT(resource->kind == mrhiDriverSurfaceImage);
            object->resource =
                mrhiD3d12ImageOf(frames->swapchains, resource->handle, resource->image);
            object->texture = resource->texture;
            break;
        }
        found = found && object->resource != nullptr;
    }
    return found && mrhiD3d12TakeTransients(&slot->transients, frames->objects, frame,
                                            frames->placing, frames->table);
}

static mrhiD3d12Ring RingOf(ID3D12Device* device, ID3D12DescriptorHeap* heap,
                            D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t capacity)
{
    D3D12_CPU_DESCRIPTOR_HANDLE start;
    (void)ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap, &start);
    return (mrhiD3d12Ring){
        .start = start,
        .step = ID3D12Device_GetDescriptorHandleIncrementSize(device, type),
        .capacity = capacity,
    };
}

// A slot's shader-visible ring, after the regions of the program's
// heaps.
static mrhiD3d12GpuRing GpuRingOf(ID3D12Device* device, ID3D12DescriptorHeap* heap,
                                  D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t regions,
                                  uint32_t capacity)
{
    mrhiD3d12GpuRing ring = {
        .heap = heap,
        .step = ID3D12Device_GetDescriptorHandleIncrementSize(device, type),
        .capacity = capacity,
    };
    (void)ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap, &ring.cpu);
    (void)ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap, &ring.gpu);
    ring.cpu.ptr += (SIZE_T)ring.step * regions;
    ring.gpu.ptr += (UINT64)ring.step * regions;
    return ring;
}

// Places a native pass on the direct lane: its textures moved into
// their accesses' states, the part recorded so far closed and queued
// with the program's list, and the next part begun. Each list runs in
// its own ExecuteCommandLists, after which D3D12 has finished the
// earlier ones' work and buffers have decayed to the common state.
static void RunNative(mrhiD3d12Frames* frames, const mrhiDriverPass* pass)
{
    mrhiD3d12Recorder* recorder = &frames->recorder;
    mrhiD3d12QueuePlanned(recorder, pass->id);
    mrhiD3d12UseShared(recorder, pass);
    mrhiD3d12NextPart(&frames->lanes, pass->nativeCommands);
}

// Records a frame into its slot's lists: its passes, each on its lane
// after its barriers, then the barriers at its end. Answers success,
// mrhi_errorCapacity when a descriptor ring or the scratch buffer ran
// out or D3D12 made no list, or mrhi_errorDeviceLost when D3D12 fails a
// list.
static mrhiResult Record(mrhiD3d12Frames* frames, mrhiD3d12Slot* slot, const mrhiDriverFrame* frame)
{
    mrhiD3d12Recorder* recorder = &frames->recorder;
    *recorder = (mrhiD3d12Recorder){
        .device = frames->device,
        .objects = frames->objects,
        .pipelines = frames->pipelines,
        .frame = frame,
        .recording = ++frames->recordings,
        .table = frames->table,
        .staging = slot->staging,
        .readback = frames->readback,
        .targets = RingOf(frames->device, slot->targetHeap, D3D12_DESCRIPTOR_HEAP_TYPE_RTV,
                          frames->targetLimit),
        .depths = RingOf(frames->device, slot->depthHeap, D3D12_DESCRIPTOR_HEAP_TYPE_DSV,
                         frames->depthLimit),
        .views = GpuRingOf(frames->device, slot->viewHeap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                           frames->heapCount * frames->heapEntries, frames->viewLimit),
        .clears = RingOf(frames->device, slot->clearHeap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                         frames->clearLimit),
        .samplers = GpuRingOf(frames->device, slot->samplerHeap, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
                              frames->heapCount * frames->heapSamplers, frames->samplerLimit),
        .samplerRuns = &frames->samplerRuns,
        .heapEntries = frames->heapEntries,
        .heapSamplers = frames->heapSamplers,
        .readbacks = slot->readbacks,
        .readbackLimit = frames->readbackLimit,
        .signatures = frames->signatures,
        .zeros = frames->zeros,
        .ones = frames->ones,
        .scratch = &slot->scratch,
        .scratchBytes = frames->scratchBytes,
        .expand = &frames->expand,
        .guard = &frames->guard,
        .workgroupsPerDimension = frames->workgroupsPerDimension,
        .scratchState = D3D12_RESOURCE_STATE_COMMON,
        .places = (uint32_t*)(slot->stagingBytes + frames->placesAt),
        .placesAt = frames->placesAt,
        .placeLimit = frames->placeLimit,
        .status = mrhi_success,
    };
    mrhiD3d12BeginSamplers(&frames->samplerRuns);
    mrhiD3d12Lanes* lanes = &frames->lanes;
    mrhiD3d12BeginLanes(lanes, &slot->lanes, slot->viewHeap, slot->samplerHeap, frames->submitted);
    for (uint32_t i = 0; i < frame->passCount && recorder->status == mrhi_success; ++i)
    {
        const mrhiDriverPass* pass = &frame->passes[i];
        mrhiD3d12EnterPass(lanes, pass);
        if (recorder->status != mrhi_success)
        {
            break;
        }
        if (pass->native)
        {
            RunNative(frames, pass);
        }
        else
        {
            mrhiD3d12RecordPass(recorder, pass);
        }
        mrhiD3d12LeavePass(lanes, pass);
    }
    if (recorder->status == mrhi_success)
    {
        mrhiD3d12EndLanes(lanes);
    }
    if (recorder->status == mrhi_success)
    {
        mrhiD3d12QueuePlanned(recorder, (mrhiPassId){0});
        mrhiD3d12FlushBarriers(recorder);
        MRHI_ASSERT(recorder->barrierAt == frame->barrierCount);
    }
    slot->readbackCount = recorder->readbackCount;
    return mrhiD3d12CloseLanes(lanes) ? recorder->status : mrhi_errorDeviceLost;
}

// Notes the device removed when D3D12 says so: whether it has.
MRHI_NODISCARD static bool Removed(mrhiD3d12Frames* frames)
{
    HRESULT reason = ID3D12Device_GetDeviceRemovedReason(frames->device);
    if (reason != S_OK)
    {
        frames->removed = reason;
        frames->lost = true;
    }
    return frames->lost;
}

// Presents the frame's surface images after its work: success, or
// mrhi_errorDeviceLost.
static mrhiResult Present(mrhiD3d12Frames* frames, const mrhiDriverFrame* frame)
{
    bool presented = true;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (resource->kind == mrhiDriverSurfaceImage)
        {
            presented = mrhiD3d12Present(frames->swapchains, resource->handle) && presented;
        }
    }
    return presented ? mrhi_success : mrhi_errorDeviceLost;
}

// Notes that the device's resources a submitted frame used are what their
// memory holds now. A frame that failed leaves them fresh, as its barriers
// may never have run.
static void NoteUsed(const mrhiD3d12Frames* frames, const mrhiDriverFrame* frame)
{
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (resource->needed && resource->kind == mrhiDriverDeviceTexture)
        {
            frames->objects->textures[resource->handle - 1].fresh = false;
        }
        else if (resource->needed && resource->kind == mrhiDriverDeviceBuffer)
        {
            frames->objects->buffers[resource->handle - 1].fresh = false;
        }
    }
}

mrhiResult mrhiD3d12Submit(mrhiD3d12Frames* frames, const mrhiDriverFrame* frame, uint64_t tag,
                           mrhiDiagnosticCode* budgetOut)
{
    if (frames->lost)
    {
        return mrhi_errorDeviceLost;
    }
    mrhiD3d12Slot* slot = &frames->slots[frames->submitted % frames->slotCount];
    MRHI_ASSERT(slot->tag == 0 && tag != 0);
    if (!TakeObjects(frames, slot, frame))
    {
        mrhiD3d12DropTransients(&slot->transients);
        bool removed = Removed(frames);
        *budgetOut = removed ? 0 : mrhi_diagnosticSubmitMemory;
        return removed ? mrhi_errorDeviceLost : mrhi_errorCapacity;
    }
    if (frame->stagingBytes > 0)
    {
        MRHI_ASSERT(frame->stagingBytes <= frames->uploadBytes);
        memcpy(slot->stagingBytes, frame->staging, frame->stagingBytes);
    }
    mrhiResult status = Record(frames, slot, frame);
    // A frame recorded whole may be queued in part when it fails after.
    bool queued = status == mrhi_success;
    if (status == mrhi_success)
    {
        status = mrhiD3d12RunLanes(&frames->lanes, &slot->lanes, frames->fence, frame);
    }
    if (status == mrhi_success)
    {
        status = Present(frames, frame);
    }
    if (status == mrhi_success &&
        FAILED(ID3D12CommandQueue_Signal(frames->queue, frames->fence, frames->submitted + 1)))
    {
        status = mrhi_errorDeviceLost;
    }
    if (status != mrhi_success)
    {
        if (queued)
        {
            Drain(frames);
        }
        mrhiD3d12DropTransients(&slot->transients);
        slot->readbackCount = 0;
        if (status == mrhi_errorDeviceLost)
        {
            // A list D3D12 refuses to close is a recording the core
            // never makes; either way the device is gone to the program.
            (void)Removed(frames);
            frames->lost = true;
        }
        *budgetOut = status == mrhi_errorCapacity ? frames->recorder.budget : 0;
        return status;
    }
    mrhiD3d12NoteTransients(&slot->transients, frames->table);
    NoteUsed(frames, frame);
    ++frames->submitted;
    slot->serial = frames->submitted;
    slot->tag = tag;
    slot->ring = frame->readbackRing;
    return mrhi_success;
}

// Copies a finished frame's readbacks into the core's ring.
static void FillReadbacks(const mrhiD3d12Frames* frames, mrhiD3d12Slot* slot)
{
    for (uint32_t i = 0; i < slot->readbackCount; ++i)
    {
        const mrhiD3d12Range* range = &slot->readbacks[i];
        memcpy(slot->ring + range->offset, frames->readbackBytes + range->offset, range->size);
    }
    slot->readbackCount = 0;
}

size_t mrhiD3d12PollFrames(mrhiD3d12Frames* frames, mrhiDriverEvent* events, size_t capacity)
{
    if (frames->lost || capacity == 0)
    {
        return 0;
    }
    // A removed device's fence reads all ones.
    uint64_t done = ID3D12Fence_GetCompletedValue(frames->fence);
    if (done == UINT64_MAX && Removed(frames))
    {
        events[0] = (mrhiDriverEvent){.tag = 0, .outcome = mrhi_errorDeviceLost};
        return 1;
    }
    size_t moved = 0;
    while (moved < capacity && frames->finished < frames->submitted && frames->finished < done)
    {
        mrhiD3d12Slot* slot = &frames->slots[frames->finished % frames->slotCount];
        FillReadbacks(frames, slot);
        mrhiD3d12KeepTransients(&slot->transients);
        RetireUpTo(frames, slot->serial);
        events[moved++] = (mrhiDriverEvent){.tag = slot->tag, .outcome = mrhi_success};
        slot->tag = 0;
        ++frames->finished;
    }
    return moved;
}

// Milliseconds, rounded up, for a wait of timeoutNs; INFINITE for the
// longest.
static DWORD Milliseconds(uint64_t timeoutNs)
{
    if (timeoutNs == UINT64_MAX)
    {
        return INFINITE;
    }
    uint64_t ms = timeoutNs / 1000000 + (timeoutNs % 1000000 != 0 ? 1 : 0);
    return ms < INFINITE ? (DWORD)ms : INFINITE - 1;
}

bool mrhiD3d12WaitFrame(mrhiD3d12Frames* frames, uint64_t tag, uint64_t timeoutNs)
{
    uint64_t serial = 0;
    for (uint32_t i = 0; i < frames->slotCount; ++i)
    {
        serial = frames->slots[i].tag == tag ? frames->slots[i].serial : serial;
    }
    MRHI_ASSERT(serial != 0);
    DWORD total = Milliseconds(timeoutNs);
    ULONGLONG start = GetTickCount64();
    // The event is the device's one, so an earlier wait's completion may
    // wake this one early; it waits again for what time is left.
    for (;;)
    {
        if (ID3D12Fence_GetCompletedValue(frames->fence) >= serial)
        {
            return true;
        }
        ULONGLONG spent = GetTickCount64() - start;
        if (total != INFINITE && spent >= total)
        {
            return false;
        }
        (void)ResetEvent(frames->event);
        if (FAILED(ID3D12Fence_SetEventOnCompletion(frames->fence, serial, frames->event)))
        {
            return false;
        }
        (void)WaitForSingleObject(frames->event,
                                  total == INFINITE ? INFINITE : (DWORD)(total - spent));
    }
}

// The message of a loss: D3D12's reason as eight hex digits.
static size_t Describe(char* message, HRESULT result)
{
    static const char text[] = "D3D12 removed the device: HRESULT 0x";
    static const char digits[] = "0123456789ABCDEF";
    static_assert(sizeof(text) - 1 + 8 <= MRHI_LOSS_MESSAGE_BYTES, "the message fits");
    memcpy(message, text, sizeof(text) - 1);
    uint32_t bits = (uint32_t)result;
    for (size_t i = 0; i < 8; ++i)
    {
        message[sizeof(text) - 1 + i] = digits[(bits >> (28 - 4 * i)) & 0xF];
    }
    return sizeof(text) - 1 + 8;
}

void mrhiD3d12LossReport(const mrhiD3d12Frames* frames, mrhiDeviceLossReport* reportOut)
{
    mrhiDeviceLossReason reason = mrhi_lossUnknown;
    switch (frames->removed)
    {
    case DXGI_ERROR_DEVICE_HUNG:
        reason = mrhi_lossHung;
        break;
    case DXGI_ERROR_DEVICE_RESET:
        reason = mrhi_lossReset;
        break;
    case DXGI_ERROR_DEVICE_REMOVED:
        reason = mrhi_lossRemoved;
        break;
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
        reason = mrhi_lossDriverFault;
        break;
    default:
        break;
    }
    *reportOut = (mrhiDeviceLossReport){.reason = reason};
    reportOut->messageLength = Describe(reportOut->message, frames->removed);
}
