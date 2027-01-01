// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 device's lanes (d3d12_lanes.h). Batches run in the order they
// open, which is the frame's order of their first passes, and a batch
// waits only for passes earlier in the frame, whose batches have closed
// by then: every wait names a value whose signal is queued before it.
// Each batch starts its lists after its lane's work before has finished,
// so buffers start each part in the common state they decayed to.

#include "d3d12_lanes.h"

#include "d3d12_barrier.h"
#include "d3d12_copy.h"
#include "d3d12_refusal.h"
#include "d3d12_shared.h"
#include "invariant.h"

#include <string.h>

// The states a copy list takes.
#define COPY_STATES (D3D12_RESOURCE_STATE_COPY_DEST | D3D12_RESOURCE_STATE_COPY_SOURCE)

D3D12_COMMAND_LIST_TYPE mrhiD3d12ListType(mrhiD3d12Lane lane)
{
    static const D3D12_COMMAND_LIST_TYPE types[] = {
        [mrhiD3d12LaneDirect] = D3D12_COMMAND_LIST_TYPE_DIRECT,
        [mrhiD3d12LaneCompute] = D3D12_COMMAND_LIST_TYPE_COMPUTE,
        [mrhiD3d12LaneCopy] = D3D12_COMMAND_LIST_TYPE_COPY,
    };
    return types[lane];
}

// The states a lane's lists take: every state on the direct lane.
static D3D12_RESOURCE_STATES StatesOf(mrhiD3d12Lane lane)
{
    switch (lane)
    {
    case mrhiD3d12LaneCompute:
        return MRHI_D3D12_COMPUTE_STATES;
    case mrhiD3d12LaneCopy:
        return COPY_STATES;
    default:
        return (D3D12_RESOURCE_STATES)~0;
    }
}

// Notes what D3D12 says of a list it closes or resets, or of an allocator.
// For want of memory the frame is refused, unless it failed already. Any
// other failure is of a recording the core never makes: the device is gone to
// the program, whatever ran out before.
static void Note(mrhiD3d12Recorder* recorder, HRESULT result)
{
    if (FAILED(result) && mrhiD3d12Status(result) != mrhi_errorMemory)
    {
        recorder->status = mrhi_errorDeviceLost;
    }
    else if (FAILED(result) && recorder->status == mrhi_success)
    {
        recorder->status = mrhi_errorMemory;
        recorder->budget = mrhi_diagnosticSubmitCommandLists;
    }
}

// Releases a list D3D12 did not close or reset, which may still be recording:
// the slot's next frame has it made anew.
static void LetGo(ID3D12GraphicsCommandList** list)
{
    ID3D12GraphicsCommandList_Release(*list);
    *list = nullptr;
}

static mrhiD3d12Lane LaneOfClass(mrhiPassClass passClass)
{
    switch (passClass)
    {
    case mrhi_passAsyncCompute:
        return mrhiD3d12LaneCompute;
    case mrhi_passTransfer:
        return mrhiD3d12LaneCopy;
    default:
        return mrhiD3d12LaneDirect;
    }
}

// Keeps a pass on a lane no later than one: an earlier lane's lists take
// more.
static void Lower(mrhiD3d12Lanes* lanes, mrhiPassId pass, mrhiD3d12Lane most)
{
    mrhiD3d12Lane* lane = &lanes->passLanes[pass.index1];
    *lane = *lane < most ? *lane : most;
}

// The latest lane whose lists make a pass's clears: a copy list has no
// ClearUnorderedAccessViewUint, and only a direct list clears a render
// target's or a depth texture's view.
static mrhiD3d12Lane ClearLane(const mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass)
{
    const mrhiDriverFrame* frame = recorder->frame;
    const uint64_t clears =
        MRHI_COMMAND_BIT(mrhiCommandClearBuffer) | MRHI_COMMAND_BIT(mrhiCommandClearTexture);
    if ((pass->commandTypes & clears) == 0)
    {
        return mrhiD3d12LaneCopy;
    }
    for (uint32_t chunk = pass->firstChunk; chunk != 0; chunk = frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            const mrhiCommand* command = &at->commands[i];
            if (command->type == mrhiCommandClearTexture &&
                mrhiD3d12ClearsOnDirect(command, recorder->table[command->a - 1].texture))
            {
                return mrhiD3d12LaneDirect;
            }
        }
    }
    return mrhiD3d12LaneCompute;
}

// Places each pass on its class's lane, or an earlier one where its
// textures, their barriers, an aliasing barrier or its clears ask it. A placed
// target's first use discards it in a target state.
static void Place(mrhiD3d12Lanes* lanes)
{
    const mrhiD3d12Recorder* recorder = lanes->recorder;
    const mrhiDriverFrame* frame = recorder->frame;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        lanes->passLanes[pass->id.index1] =
            pass->native ? mrhiD3d12LaneDirect : LaneOfClass(pass->passClass);
        // A timed pass runs where its times tick as the direct queue's,
        // whose frequency is the device's timestamp period: on the compute
        // queue where its frequency is the same, which also takes every
        // copy of a transfer pass, and on the direct queue otherwise. The
        // copy queue would need a query heap of its own type.
        if (pass->timestampSet != 0)
        {
            Lower(lanes, pass->id,
                  lanes->computeTimes ? mrhiD3d12LaneCompute : mrhiD3d12LaneDirect);
        }
        for (uint32_t i = 0; i < pass->accessCount; ++i)
        {
            mrhiD3d12Object* object = &recorder->table[pass->accesses[i].resource - 1];
            if (object->activate && object->texture == nullptr && object->activatedBy == 0)
            {
                object->activatedBy = pass->id.index1;
                Lower(lanes, pass->id, mrhiD3d12LaneCompute);
            }
            if (object->resource != nullptr && object->texture != nullptr)
            {
                Lower(lanes, pass->id, mrhiD3d12LaneCompute);
                if (!mrhiD3d12ComputeTakes(mrhiD3d12TextureState(pass->accesses[i].state)))
                {
                    Lower(lanes, pass->id, mrhiD3d12LaneDirect);
                }
            }
        }
    }
    for (size_t i = 0; i < frame->barrierCount; ++i)
    {
        const mrhiBarrier* barrier = &frame->barriers[i];
        if (barrier->pass.index1 == 0)
        {
            continue;
        }
        const mrhiD3d12Object* object = &recorder->table[barrier->resource.index1 - 1];
        if (object->resource == nullptr)
        {
            continue;
        }
        if (barrier->aliasing || object->texture != nullptr)
        {
            Lower(lanes, barrier->pass, mrhiD3d12LaneCompute);
        }
        if (object->texture == nullptr)
        {
            continue;
        }
        bool takes = barrier->before == mrhi_stateUndefined
                         ? !object->discard && mrhiD3d12ComputeTakes(object->initial)
                         : mrhiD3d12ComputeTakes(mrhiD3d12TextureState(barrier->before));
        if (!takes || !mrhiD3d12ComputeTakes(mrhiD3d12TextureState(barrier->after)))
        {
            Lower(lanes, barrier->pass, mrhiD3d12LaneDirect);
        }
    }
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        // The direct lane makes every clear.
        if (lanes->passLanes[pass->id.index1] != mrhiD3d12LaneDirect)
        {
            Lower(lanes, pass->id, ClearLane(recorder, pass));
        }
    }
}

void mrhiD3d12BeginLanes(mrhiD3d12Lanes* lanes, mrhiD3d12LaneSlot* slot,
                         ID3D12DescriptorHeap* views, ID3D12DescriptorHeap* samplers,
                         uint64_t frameWait)
{
    lanes->slot = slot;
    lanes->heaps[0] = views;
    lanes->heaps[1] = samplers;
    lanes->frameWait = frameWait;
    lanes->several = false;
    lanes->current = mrhiD3d12LaneDirect;
    for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
    {
        lanes->open[lane] = 0;
        lanes->lists[lane] = nullptr;
        lanes->laneRunCount[lane] = 0;
        lanes->last[lane] = 0;
        lanes->started[lane] = false;
        memset(lanes->waited[lane], 0, sizeof(lanes->waited[lane]));
        slot->listsUsed[lane] = 0;
        Note(lanes->recorder, ID3D12CommandAllocator_Reset(slot->allocators[lane]));
    }
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        lanes->lastOf[c] = 0;
    }
    slot->runCount = 0;
    slot->batchCount = 0;
    const mrhiDriverFrame* frame = lanes->recorder->frame;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        lanes->passBatches[frame->passes[p].id.index1] = 0;
        lanes->followed[frame->passes[p].id.index1] = false;
    }
    Place(lanes);
    // Each pass follows those its waitFor names and the last of its class.
    // Of those on another lane, only the latest is waited for, and only if
    // the pass's lane has not waited for it or a later one: a pass's index
    // rises in the frame's order.
    uint32_t lastOf[MRHI_PASS_CLASSES] = {0};
    uint32_t met[mrhiD3d12LaneCount][mrhiD3d12LaneCount] = {0};
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        MRHI_ASSERT(p == 0 || frame->passes[p - 1].id.index1 < pass->id.index1);
        mrhiD3d12Lane lane = lanes->passLanes[pass->id.index1];
        lanes->several = lanes->several || lane != mrhiD3d12LaneDirect;
        uint32_t latest[mrhiD3d12LaneCount] = {0};
        for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
        {
            uint32_t followed =
                c < MRHI_PASS_CLASSES ? pass->waitFor[c].index1 : lastOf[pass->passClass];
            uint32_t* on = &latest[followed != 0 ? lanes->passLanes[followed] : lane];
            *on = followed > *on ? followed : *on;
        }
        for (int other = 0; other < mrhiD3d12LaneCount; ++other)
        {
            if (other != (int)lane && latest[other] > met[lane][other])
            {
                met[lane][other] = latest[other];
                lanes->followed[latest[other]] = true;
            }
        }
        lastOf[pass->passClass] = pass->id.index1;
    }
}

// Starts a part on a lane: its list begun, which has no root signature
// until a pipeline sets its own, and on the direct and compute lanes the
// slot's shader-visible heaps set. Buffers start the part in the common
// state they decayed to. A sealed one is counted in every read a heap may
// make of it on the lane, since a heap may read one in any pass without it
// being declared: D3D12 promotes it to those reads without a barrier, and
// a pass that writes it after the frame unseals it needs one from them.
static void BeginPart(mrhiD3d12Lanes* lanes, mrhiD3d12Lane lane)
{
    mrhiD3d12Recorder* recorder = lanes->recorder;
    mrhiD3d12LaneSlot* slot = lanes->slot;
    // A batch takes a list, and each native pass one more.
    MRHI_ASSERT(slot->listsUsed[lane] < lanes->listLimit[lane]);
    ID3D12GraphicsCommandList** list = &slot->lists[lane][slot->listsUsed[lane]];
    if (*list == nullptr)
    {
        // A list is made recording.
        HRESULT result = ID3D12Device_CreateCommandList(
            lanes->device, 0, mrhiD3d12ListType(lane), slot->allocators[lane], nullptr,
            &IID_ID3D12GraphicsCommandList, (void**)list);
        if (FAILED(result))
        {
            *list = nullptr;
            mrhiD3d12RunOut(recorder, mrhi_diagnosticSubmitCommandLists);
            recorder->status = mrhiD3d12Status(result);
            return;
        }
    }
    else
    {
        HRESULT result = ID3D12GraphicsCommandList_Reset(*list, slot->allocators[lane], nullptr);
        if (FAILED(result))
        {
            Note(recorder, result);
            LetGo(list);
            return;
        }
    }
    ++slot->listsUsed[lane];
    lanes->lists[lane] = *list;
    lanes->current = lane;
    recorder->list = *list;
    recorder->lane = lane;
    recorder->laneStates = StatesOf(lane);
    recorder->graphicsRoot = nullptr;
    recorder->computeRoot = nullptr;
    const mrhiDriverFrame* frame = recorder->frame;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        recorder->table[i].state[lane] = D3D12_RESOURCE_STATE_COMMON;
    }
    if (lane == mrhiD3d12LaneDirect)
    {
        recorder->scratchState = D3D12_RESOURCE_STATE_COMMON;
    }
    if (lane == mrhiD3d12LaneCopy)
    {
        return;
    }
    ID3D12GraphicsCommandList_SetDescriptorHeaps(recorder->list, 2, lanes->heaps);
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        if (frame->resources[i].sealed && recorder->table[i].resource != nullptr &&
            recorder->table[i].texture == nullptr)
        {
            mrhiD3d12Use(recorder, i + 1, mrhiD3d12BufferState(mrhi_stateSealed));
        }
    }
}

// Ends a lane's part, if one is recording, and adds it, then a list of
// the program's (none when NULL), to the lane's batch, which does not run
// when D3D12 does not close it.
static void EndPart(mrhiD3d12Lanes* lanes, mrhiD3d12Lane lane, void* native)
{
    ID3D12GraphicsCommandList* list = lanes->lists[lane];
    if (list == nullptr)
    {
        return;
    }
    lanes->lists[lane] = nullptr;
    HRESULT result = ID3D12GraphicsCommandList_Close(list);
    if (FAILED(result))
    {
        Note(lanes->recorder, result);
        LetGo(&lanes->slot->lists[lane][lanes->slot->listsUsed[lane] - 1]);
        return;
    }
    uint32_t* count = &lanes->laneRunCount[lane];
    MRHI_ASSERT(*count + (native != nullptr ? 2u : 1u) <= MRHI_D3D12_BATCH_RUNS);
    lanes->laneRuns[lane][(*count)++] = (ID3D12CommandList*)list;
    if (native != nullptr)
    {
        lanes->laneRuns[lane][(*count)++] = (ID3D12CommandList*)native;
    }
}

// Opens a batch on a lane that waits for the other lanes' given values,
// and for the frame before where it is the lane's first beside the
// direct lane.
static void Open(mrhiD3d12Lanes* lanes, mrhiD3d12Lane lane, const uint64_t* waits)
{
    mrhiD3d12LaneSlot* slot = lanes->slot;
    // A pass opens one batch at most, beside the frame's last.
    MRHI_ASSERT(slot->batchCount < lanes->batchLimit);
    mrhiD3d12Batch* batch = &slot->batches[slot->batchCount++];
    *batch = (mrhiD3d12Batch){.lane = lane};
    for (int l = 0; l < mrhiD3d12LaneCount; ++l)
    {
        batch->waits[l] = l == (int)lane ? 0 : waits[l];
        lanes->waited[lane][l] = batch->waits[l] != 0 ? batch->waits[l] : lanes->waited[lane][l];
    }
    if (lane != mrhiD3d12LaneDirect && !lanes->started[lane])
    {
        batch->frameWait = lanes->frameWait;
    }
    lanes->started[lane] = true;
    lanes->open[lane] = slot->batchCount;
    lanes->laneRunCount[lane] = 0;
    BeginPart(lanes, lane);
}

// Closes a lane's open batch, if any: its lists join the slot's runs,
// and with work beyond the direct lane it signals the lane's next value.
// After a failure its list is only closed, and nothing runs.
static void Close(mrhiD3d12Lanes* lanes, mrhiD3d12Lane lane)
{
    if (lanes->open[lane] == 0)
    {
        return;
    }
    EndPart(lanes, lane, nullptr);
    mrhiD3d12LaneSlot* slot = lanes->slot;
    mrhiD3d12Batch* batch = &slot->batches[lanes->open[lane] - 1];
    lanes->open[lane] = 0;
    if (lanes->recorder->status != mrhi_success)
    {
        return;
    }
    MRHI_ASSERT(slot->runCount + lanes->laneRunCount[lane] <= lanes->runLimit);
    batch->firstRun = slot->runCount;
    batch->runCount = lanes->laneRunCount[lane];
    for (uint32_t i = 0; i < batch->runCount; ++i)
    {
        slot->runs[slot->runCount++] = lanes->laneRuns[lane][i];
    }
    if (lanes->several)
    {
        batch->signal = ++lanes->values[lane];
        lanes->last[lane] = batch->signal;
    }
}

// Leaves out of a lane's waits those its batches of the frame have waited
// for: whether one is left.
MRHI_NODISCARD static bool LeaveNew(const mrhiD3d12Lanes* lanes, mrhiD3d12Lane lane,
                                    uint64_t* waits)
{
    bool left = false;
    for (int other = 0; other < mrhiD3d12LaneCount; ++other)
    {
        waits[other] =
            other != (int)lane && waits[other] > lanes->waited[lane][other] ? waits[other] : 0;
        left = left || waits[other] != 0;
    }
    return left;
}

// Makes a lane's list the recorder's. The roots the recorder knows are
// those set on its list, so they are forgotten when the list changes.
static void Switch(mrhiD3d12Lanes* lanes, mrhiD3d12Lane lane)
{
    mrhiD3d12Recorder* recorder = lanes->recorder;
    if (lanes->current != lane)
    {
        recorder->graphicsRoot = nullptr;
        recorder->computeRoot = nullptr;
    }
    lanes->current = lane;
    recorder->list = lanes->lists[lane];
    recorder->lane = lane;
    recorder->laneStates = StatesOf(lane);
}

void mrhiD3d12EnterPass(mrhiD3d12Lanes* lanes, const mrhiDriverPass* pass)
{
    mrhiD3d12Recorder* recorder = lanes->recorder;
    mrhiD3d12LaneSlot* slot = lanes->slot;
    mrhiD3d12Lane lane = lanes->passLanes[pass->id.index1];
    uint64_t waits[mrhiD3d12LaneCount] = {0};
    for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
    {
        uint32_t followed =
            c < MRHI_PASS_CLASSES ? pass->waitFor[c].index1 : lanes->lastOf[pass->passClass];
        if (followed == 0 || lanes->passLanes[followed] == lane)
        {
            continue;
        }
        // The latest pass of a lane that is waited for has ended its batch,
        // so those before it have too.
        const mrhiD3d12Batch* batch = &slot->batches[lanes->passBatches[followed] - 1];
        MRHI_ASSERT(batch->signal != 0);
        mrhiD3d12Lane other = lanes->passLanes[followed];
        waits[other] = batch->signal > waits[other] ? batch->signal : waits[other];
    }
    lanes->lastOf[pass->passClass] = pass->id.index1;
    if (LeaveNew(lanes, lane, waits))
    {
        Close(lanes, lane);
    }
    if (recorder->status != mrhi_success)
    {
        return;
    }
    if (lanes->open[lane] == 0)
    {
        Open(lanes, lane, waits);
    }
    lanes->passBatches[pass->id.index1] = lanes->open[lane];
    if (recorder->status == mrhi_success)
    {
        Switch(lanes, lane);
    }
}

void mrhiD3d12LeavePass(mrhiD3d12Lanes* lanes, const mrhiDriverPass* pass)
{
    if (lanes->followed[pass->id.index1] && lanes->recorder->status == mrhi_success)
    {
        Close(lanes, lanes->passLanes[pass->id.index1]);
    }
}

void mrhiD3d12EndLanes(mrhiD3d12Lanes* lanes)
{
    uint64_t waits[mrhiD3d12LaneCount] = {0};
    // The direct lane, the first, is closed only for a wait it has not had.
    for (int lane = mrhiD3d12LaneDirect + 1; lane < mrhiD3d12LaneCount; ++lane)
    {
        Close(lanes, (mrhiD3d12Lane)lane);
        waits[lane] = lanes->last[lane];
    }
    if (LeaveNew(lanes, mrhiD3d12LaneDirect, waits))
    {
        Close(lanes, mrhiD3d12LaneDirect);
    }
    if (lanes->recorder->status != mrhi_success)
    {
        return;
    }
    if (lanes->open[mrhiD3d12LaneDirect] == 0)
    {
        Open(lanes, mrhiD3d12LaneDirect, waits);
    }
    if (lanes->recorder->status == mrhi_success)
    {
        Switch(lanes, mrhiD3d12LaneDirect);
    }
}

void mrhiD3d12CloseLanes(mrhiD3d12Lanes* lanes)
{
    for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
    {
        Close(lanes, (mrhiD3d12Lane)lane);
    }
}

void mrhiD3d12NextPart(mrhiD3d12Lanes* lanes, void* native)
{
    MRHI_ASSERT(lanes->current == mrhiD3d12LaneDirect);
    EndPart(lanes, mrhiD3d12LaneDirect, native);
    if (lanes->recorder->status == mrhi_success)
    {
        BeginPart(lanes, mrhiD3d12LaneDirect);
    }
}

// Whether a batch, or one of its lane's before it, waits on a lane for a
// batch that runs before it, for at least the value that one signals.
MRHI_NODISCARD static bool WaitsFor(const mrhiD3d12LaneSlot* slot, uint32_t held, uint32_t earlier,
                                    mrhiD3d12Lane lane)
{
    if (earlier == 0 || earlier >= held)
    {
        return false;
    }
    const mrhiD3d12Batch* before = &slot->batches[earlier - 1];
    bool waits = false;
    for (uint32_t b = earlier; b < held; ++b)
    {
        const mrhiD3d12Batch* batch = &slot->batches[b];
        waits = waits || (batch->lane == slot->batches[held - 1].lane &&
                          batch->waits[lane] >= before->signal);
    }
    return waits && before->lane == lane && before->signal != 0;
}

// Whether a recorded frame's batches order every pass after the passes
// it follows, worked out again from the frame view: those its waitFor
// names and the pass of its class before it, on its own lane in an
// earlier or the same batch, on another lane through a wait of its batch or
// of an earlier one of its lane. The compute and copy lanes' first batches
// wait for the frame before, and with work beyond the direct lane the
// frame's last batch on it follows every lane's last so. Only an assertion
// calls it.
MRHI_NODISCARD [[maybe_unused]] static bool HoldsFollows(const mrhiD3d12Lanes* lanes,
                                                         const mrhiD3d12LaneSlot* slot,
                                                         const mrhiDriverFrame* frame)
{
    uint32_t lastOf[MRHI_PASS_CLASSES] = {0};
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        uint32_t held = lanes->passBatches[pass->id.index1];
        mrhiD3d12Lane lane = lanes->passLanes[pass->id.index1];
        if (held == 0 || slot->batches[held - 1].lane != lane)
        {
            return false;
        }
        for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
        {
            uint32_t followed =
                c < MRHI_PASS_CLASSES ? pass->waitFor[c].index1 : lastOf[pass->passClass];
            uint32_t earlier = followed == 0 ? 0 : lanes->passBatches[followed];
            bool ordered =
                followed == 0 || (lanes->passLanes[followed] == lane
                                      ? earlier != 0 && earlier <= held
                                      : WaitsFor(slot, held, earlier, lanes->passLanes[followed]));
            if (!ordered)
            {
                return false;
            }
        }
        lastOf[pass->passClass] = pass->id.index1;
    }
    bool seen[mrhiD3d12LaneCount] = {0};
    uint32_t end = slot->batchCount;
    while (end > 0 && slot->batches[end - 1].lane != mrhiD3d12LaneDirect)
    {
        --end;
    }
    for (uint32_t b = 0; b < slot->batchCount; ++b)
    {
        const mrhiD3d12Batch* batch = &slot->batches[b];
        bool other = batch->lane != mrhiD3d12LaneDirect;
        if (other && !seen[batch->lane] && batch->frameWait != lanes->frameWait)
        {
            return false;
        }
        seen[batch->lane] = true;
        if (other && !WaitsFor(slot, end, b + 1, batch->lane))
        {
            return false;
        }
    }
    return end != 0;
}

mrhiResult mrhiD3d12RunLanes(const mrhiD3d12Lanes* lanes, const mrhiD3d12LaneSlot* slot,
                             ID3D12Fence* frameFence, const mrhiDriverFrame* frame)
{
    MRHI_ASSERT(HoldsFollows(lanes, slot, frame));
    // Stops at the first wait or signal that fails, on any lane: a batch
    // waits only for earlier batches, so every wait queued then refers to
    // a signal that went in, and what was queued finishes by itself.
    for (uint32_t b = 0; b < slot->batchCount; ++b)
    {
        const mrhiD3d12Batch* batch = &slot->batches[b];
        ID3D12CommandQueue* queue = lanes->queues[batch->lane];
        for (int lane = 0; lane < mrhiD3d12LaneCount; ++lane)
        {
            if (batch->waits[lane] != 0 &&
                FAILED(ID3D12CommandQueue_Wait(queue, lanes->fences[lane], batch->waits[lane])))
            {
                return mrhi_errorDeviceLost;
            }
        }
        if (batch->frameWait != 0 &&
            FAILED(ID3D12CommandQueue_Wait(queue, frameFence, batch->frameWait)))
        {
            return mrhi_errorDeviceLost;
        }
        for (uint32_t i = 0; i < batch->runCount; ++i)
        {
            ID3D12CommandQueue_ExecuteCommandLists(queue, 1, &slot->runs[batch->firstRun + i]);
        }
        if (batch->signal != 0 &&
            FAILED(ID3D12CommandQueue_Signal(queue, lanes->fences[batch->lane], batch->signal)))
        {
            return mrhi_errorDeviceLost;
        }
    }
    // The frame's last batch is on the direct queue, after every lane's
    // work: the frame hands its shared textures over there.
    return mrhiD3d12SignalShared(lanes->recorder->objects, lanes->queues[mrhiD3d12LaneDirect],
                                 frame)
               ? mrhi_success
               : mrhi_errorDeviceLost;
}
