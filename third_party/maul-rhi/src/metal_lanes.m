// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Metal device's lanes (metal_lanes.h). A batch is committed when it
// closes, and waits only for batches closed before it opened: every wait
// names a value whose signal is committed before it. Each event is
// signalled in the order of its values, since every batch on a lane, and
// every native pass's command buffer, waits for the one before.

#include "metal_lanes.h"

#include "invariant.h"

#include <string.h>

// Raises a wait to a value.
static void Raise(uint64_t* wait, uint64_t value)
{
    *wait = value > *wait ? value : *wait;
}

bool mrhiMetalOpenLanes(mrhiMetalLanes* lanes, id<MTLDevice> device, id<MTLCommandQueue> queue,
                        NSString* label)
{
    static NSString* const names[] = {
        [mrhiMetalLaneCompute] = @"async compute",
        [mrhiMetalLaneTransfer] = @"transfer",
    };
    lanes->queues[mrhiMetalLaneGraphics] = queue;
    bool made = true;
    @autoreleasepool
    {
        for (int lane = mrhiMetalLaneCompute; lane < mrhiMetalLaneCount; ++lane)
        {
            lanes->queues[lane] = [device newCommandQueue];
            lanes->queues[lane].label =
                label != nil ? [NSString stringWithFormat:@"%@ (%@)", label, names[lane]]
                             : names[lane];
            made = made && lanes->queues[lane] != nil;
        }
        for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
        {
            lanes->events[event] = [device newEvent];
            lanes->values[event] = 0;
            made = made && lanes->events[event] != nil;
        }
        for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
        {
            lanes->settled[lane] = [device newSharedEvent];
            made = made && lanes->settled[lane] != nil;
        }
    }
    if (!made)
    {
        mrhiMetalCloseLanes(lanes);
    }
    return made;
}

void mrhiMetalCloseLanes(mrhiMetalLanes* lanes)
{
    for (int lane = mrhiMetalLaneCompute; lane < mrhiMetalLaneCount; ++lane)
    {
        [lanes->queues[lane] release];
        lanes->queues[lane] = nil;
    }
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        [lanes->events[event] release];
        lanes->events[event] = nil;
    }
    for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
    {
        [lanes->settled[lane] release];
        lanes->settled[lane] = nil;
    }
}

void mrhiMetalCompleted(mrhiMetalCommits* commits)
{
    if (atomic_fetch_sub_explicit(&commits->running, 1, memory_order_acq_rel) != 1)
    {
        return;
    }
    // Each timeline moves on from the value the frame's turn began at;
    // the other side moves it only once it has, so the exchange fails
    // only where the timeline has already moved.
    for (uint32_t i = 0; i < commits->handOverCount; ++i)
    {
        const mrhiMetalHandOver* handOver = &commits->handOvers[i];
        _Atomic uint64_t* value = IOSurfaceGetBaseAddress(handOver->timeline);
        uint64_t from = handOver->from;
        (void)atomic_compare_exchange_strong_explicit(value, &from, handOver->from + 1,
                                                      memory_order_release, memory_order_relaxed);
    }
    mrhiMetalRestSet(commits->transients);
    // Settled last: the frame's slot may be reused once it is.
    dispatch_semaphore_signal(commits->done);
    atomic_store_explicit(&commits->settled, true, memory_order_release);
}

void mrhiMetalCommit(mrhiMetalCommits* commits, id<MTLCommandBuffer> commands)
{
    atomic_fetch_add_explicit(&commits->running, 1, memory_order_relaxed);
    [commands addCompletedHandler:^(id<MTLCommandBuffer> finished) {
      (void)finished;
      mrhiMetalCompleted(commits);
    }];
    commits->buffers[commits->count++] = [commands retain];
    [commands commit];
}

static mrhiMetalLane LaneOfClass(mrhiPassClass passClass)
{
    switch (passClass)
    {
    case mrhi_passAsyncCompute:
        return mrhiMetalLaneCompute;
    case mrhi_passTransfer:
        return mrhiMetalLaneTransfer;
    default:
        return mrhiMetalLaneGraphics;
    }
}

// Places each pass on its class's lane, or on the graphics lane for a
// native pass and a pass touching a surface image: the frame presents
// there, after the lane's work.
static void Place(mrhiMetalLanes* lanes)
{
    const mrhiDriverFrame* frame = lanes->frame;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        mrhiMetalLane lane = pass->native ? mrhiMetalLaneGraphics : LaneOfClass(pass->passClass);
        for (uint32_t i = 0; i < pass->accessCount; ++i)
        {
            if (frame->resources[pass->accesses[i].resource - 1].kind == mrhiDriverSurfaceImage)
            {
                lane = mrhiMetalLaneGraphics;
            }
        }
        lanes->passLanes[pass->id.index1] = lane;
    }
}

// The pass a pass follows by class c, or, at MRHI_PASS_CLASSES, the pass
// of its own class before it: its id's index, 0 for none.
static uint32_t Followed(const mrhiDriverPass* pass, const uint32_t* lastOf, uint32_t c)
{
    return c < MRHI_PASS_CLASSES ? pass->waitFor[c].index1 : lastOf[pass->passClass];
}

// Notes what a lane's work from here on follows.
static void Note(mrhiMetalLanes* lanes, mrhiMetalLane lane, const uint64_t* waits)
{
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        Raise(&lanes->waited[lane][event], waits[event]);
    }
}

// Encodes a command buffer's waits.
static void Wait(const mrhiMetalLanes* lanes, id<MTLCommandBuffer> commands, const uint64_t* waits)
{
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        if (waits[event] != 0)
        {
            [commands encodeWaitForEvent:lanes->events[event] value:waits[event]];
        }
    }
}

// Opens a batch on a lane: a command buffer that waits for the given
// values, for the lane's batch before (on the graphics lane, for the
// native pass that may have run after it too, and for what that pass's
// gate waited for) and, as the lane's first in the frame, for every
// event's value before the frame.
static void Open(mrhiMetalLanes* lanes, mrhiMetalLane lane, const uint64_t* waits)
{
    // A pass opens one batch at most, beside the frame's first and last.
    MRHI_ASSERT(lanes->batchCount < lanes->batchLimit);
    mrhiMetalBatch* batch = &lanes->batches[lanes->batchCount++];
    *batch = (mrhiMetalBatch){.event = lane};
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        batch->waits[event] = waits[event];
        if (!lanes->started[lane])
        {
            Raise(&batch->waits[event], lanes->before[event]);
        }
    }
    Raise(&batch->waits[lane], lanes->values[lane]);
    if (lane == mrhiMetalLaneGraphics)
    {
        Raise(&batch->waits[MRHI_METAL_NATIVE], lanes->values[MRHI_METAL_NATIVE]);
        for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
        {
            Raise(&batch->waits[event], lanes->gated[event]);
            lanes->gated[event] = 0;
        }
    }
    Note(lanes, lane, batch->waits);
    lanes->started[lane] = true;
    lanes->heaped[lane] = false;
    lanes->open[lane] = lanes->batchCount;
    lanes->commands[lane] = [lanes->queues[lane] commandBuffer];
    Wait(lanes, lanes->commands[lane], batch->waits);
}

// Closes a lane's open batch, if any: it signals the lane's next value
// and is committed.
static void Close(mrhiMetalLanes* lanes, mrhiMetalLane lane)
{
    if (lanes->open[lane] == 0)
    {
        return;
    }
    mrhiMetalBatch* batch = &lanes->batches[lanes->open[lane] - 1];
    lanes->open[lane] = 0;
    batch->signal = ++lanes->values[lane];
    [lanes->commands[lane] encodeSignalEvent:lanes->events[lane] value:batch->signal];
    if (lanes->stamping[lane])
    {
        // A queue's command buffers complete in order, so the value only
        // rises; the check keeps it from falling if one did not.
        id<MTLSharedEvent> settled = lanes->settled[lane];
        uint64_t value = batch->signal;
        [lanes->commands[lane] addCompletedHandler:^(id<MTLCommandBuffer> finished) {
          (void)finished;
          if (settled.signaledValue < value)
          {
              settled.signaledValue = value;
          }
        }];
        lanes->stamped[lane] = value;
        lanes->stamping[lane] = false;
    }
    MRHI_ASSERT(lanes->commits->count < lanes->commitLimit);
    mrhiMetalCommit(lanes->commits, lanes->commands[lane]);
    lanes->commands[lane] = nil;
}

id<MTLCommandBuffer> mrhiMetalBeginLanes(mrhiMetalLanes* lanes, const mrhiDriverFrame* frame,
                                         mrhiMetalCommits* commits)
{
    lanes->frame = frame;
    lanes->commits = commits;
    lanes->batchCount = 0;
    lanes->barrierAt = 0;
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        lanes->before[event] = lanes->values[event];
        lanes->gated[event] = 0;
    }
    for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
    {
        lanes->open[lane] = 0;
        lanes->started[lane] = false;
        memset(lanes->waited[lane], 0, sizeof(lanes->waited[lane]));
        lanes->stamped[lane] = 0;
        lanes->stamping[lane] = false;
    }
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
    uint32_t met[mrhiMetalLaneCount][mrhiMetalLaneCount] = {0};
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        MRHI_ASSERT(p == 0 || frame->passes[p - 1].id.index1 < pass->id.index1);
        mrhiMetalLane lane = lanes->passLanes[pass->id.index1];
        uint32_t latest[mrhiMetalLaneCount] = {0};
        for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
        {
            uint32_t followed = Followed(pass, lastOf, c);
            uint32_t* on = &latest[followed != 0 ? lanes->passLanes[followed] : lane];
            *on = followed > *on ? followed : *on;
        }
        for (int other = 0; other < mrhiMetalLaneCount; ++other)
        {
            if (other != (int)lane && latest[other] > met[lane][other])
            {
                met[lane][other] = latest[other];
                lanes->followed[latest[other]] = true;
            }
        }
        lastOf[pass->passClass] = pass->id.index1;
    }
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        lanes->lastOf[c] = 0;
    }
    const uint64_t none[MRHI_METAL_EVENTS] = {0};
    Open(lanes, mrhiMetalLaneGraphics, none);
    return lanes->commands[mrhiMetalLaneGraphics];
}

// Raises waits to the batches on other lanes that a pass on a lane
// follows, but for those the lane has waited for in the frame, and notes
// it as the last of its class: whether a wait is left.
static bool Follow(mrhiMetalLanes* lanes, const mrhiDriverPass* pass, mrhiMetalLane lane,
                   uint64_t* waits)
{
    for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
    {
        uint32_t followed = Followed(pass, lanes->lastOf, c);
        if (followed == 0 || lanes->passLanes[followed] == lane)
        {
            continue;
        }
        // The latest pass of a lane that is waited for has closed its
        // batch, so those before it have too, and a native pass's command
        // buffer signals as it is committed.
        const mrhiMetalBatch* batch = &lanes->batches[lanes->passBatches[followed] - 1];
        MRHI_ASSERT(batch->signal != 0);
        Raise(&waits[batch->event], batch->signal);
    }
    lanes->lastOf[pass->passClass] = pass->id.index1;
    bool left = false;
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        waits[event] = waits[event] > lanes->waited[lane][event] ? waits[event] : 0;
        left = left || waits[event] != 0;
    }
    return left;
}

// Whether a pass, entered in the frame's order, takes an object out of
// the sealed state. A pass before it on its lane may have read the object
// through a heap, which Metal does not see, so its own tracking would let
// the two run at once.
static bool Unseals(mrhiMetalLanes* lanes, const mrhiDriverPass* pass)
{
    const mrhiDriverFrame* frame = lanes->frame;
    bool unseals = false;
    for (; lanes->barrierAt < frame->barrierCount; ++lanes->barrierAt)
    {
        const mrhiBarrier* barrier = &frame->barriers[lanes->barrierAt];
        // The frame's end, which no pass has, comes last.
        if (barrier->pass.index1 == 0 || barrier->pass.index1 > pass->id.index1)
        {
            break;
        }
        unseals = unseals ||
                  (barrier->pass.index1 == pass->id.index1 && barrier->before == mrhi_stateSealed);
    }
    return unseals;
}

id<MTLCommandBuffer> mrhiMetalEnterPass(mrhiMetalLanes* lanes, const mrhiDriverPass* pass,
                                        bool resolvesTimestamps)
{
    mrhiMetalLane lane = lanes->passLanes[pass->id.index1];
    uint64_t waits[MRHI_METAL_EVENTS] = {0};
    bool follows = Follow(lanes, pass, lane, waits);
    // A new batch waits for all of the lane's work before it. A pass that
    // names no heap reads none.
    if (follows || (lanes->heaped[lane] && Unseals(lanes, pass)))
    {
        Close(lanes, lane);
    }
    for (int other = 0; resolvesTimestamps && other < mrhiMetalLaneCount; ++other)
    {
        if (lanes->stamping[other])
        {
            Close(lanes, (mrhiMetalLane)other);
        }
    }
    if (lanes->open[lane] == 0)
    {
        Open(lanes, lane, waits);
    }
    for (int other = 0; resolvesTimestamps && other < mrhiMetalLaneCount; ++other)
    {
        if (lanes->stamped[other] != 0)
        {
            [lanes->commands[lane] encodeWaitForEvent:lanes->settled[other]
                                                value:lanes->stamped[other]];
        }
    }
    lanes->stamping[lane] = lanes->stamping[lane] || pass->timestampSet != 0;
    lanes->heaped[lane] = lanes->heaped[lane] || pass->heap != 0;
    lanes->passBatches[pass->id.index1] = lanes->open[lane];
    return lanes->commands[lane];
}

void mrhiMetalLeavePass(mrhiMetalLanes* lanes, const mrhiDriverPass* pass)
{
    if (lanes->followed[pass->id.index1])
    {
        Close(lanes, lanes->passLanes[pass->id.index1]);
    }
}

void mrhiMetalNativePass(mrhiMetalLanes* lanes, const mrhiDriverPass* pass)
{
    uint64_t waits[MRHI_METAL_EVENTS] = {0};
    (void)Follow(lanes, pass, mrhiMetalLaneGraphics, waits);
    Close(lanes, mrhiMetalLaneGraphics);
    Raise(&waits[mrhiMetalLaneGraphics], lanes->values[mrhiMetalLaneGraphics]);
    Raise(&waits[MRHI_METAL_NATIVE], lanes->values[MRHI_METAL_NATIVE]);
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        Raise(&waits[event], lanes->gated[event]);
        lanes->gated[event] = waits[event];
    }
    id<MTLCommandQueue> queue = lanes->queues[mrhiMetalLaneGraphics];
    // The program's command buffer takes no wait at its start, so one of
    // the library's that only waits goes before it on the queue.
    id<MTLCommandBuffer> gate = [queue commandBuffer];
    Wait(lanes, gate, waits);
    Note(lanes, mrhiMetalLaneGraphics, waits);
    MRHI_ASSERT(lanes->commits->count + 2 <= lanes->commitLimit);
    mrhiMetalCommit(lanes->commits, gate);
    id<MTLCommandBuffer> commands = pass->nativeCommands != nullptr
                                        ? (id<MTLCommandBuffer>)pass->nativeCommands
                                        : [queue commandBuffer];
    MRHI_ASSERT(lanes->batchCount < lanes->batchLimit);
    mrhiMetalBatch* batch = &lanes->batches[lanes->batchCount++];
    *batch = (mrhiMetalBatch){.event = MRHI_METAL_NATIVE};
    memcpy(batch->waits, waits, sizeof(batch->waits));
    batch->signal = ++lanes->values[MRHI_METAL_NATIVE];
    [commands encodeSignalEvent:lanes->events[MRHI_METAL_NATIVE] value:batch->signal];
    mrhiMetalCommit(lanes->commits, commands);
    lanes->passBatches[pass->id.index1] = lanes->batchCount;
}

id<MTLCommandBuffer> mrhiMetalEndLanes(mrhiMetalLanes* lanes, bool presents)
{
    if (!presents)
    {
        return nil;
    }
    if (lanes->open[mrhiMetalLaneGraphics] == 0)
    {
        const uint64_t none[MRHI_METAL_EVENTS] = {0};
        Open(lanes, mrhiMetalLaneGraphics, none);
    }
    return lanes->commands[mrhiMetalLaneGraphics];
}

// The lane a batch ran on.
static mrhiMetalLane LaneOfBatch(const mrhiMetalBatch* batch)
{
    return batch->event == MRHI_METAL_NATIVE ? mrhiMetalLaneGraphics : (mrhiMetalLane)batch->event;
}

// Whether a batch, or one of its lane's before it, waits for the signal of
// one opened before it, by their indices plus one. What a native pass's
// gate waits for counts for that pass alone, since only the queue's
// standing still would make it hold for others.
static bool WaitsFor(const mrhiMetalLanes* lanes, uint32_t held, uint32_t earlier)
{
    const mrhiMetalBatch* before = &lanes->batches[earlier - 1];
    bool waits = false;
    for (uint32_t b = earlier; b < held; ++b)
    {
        const mrhiMetalBatch* batch = &lanes->batches[b];
        bool counts = batch->event != MRHI_METAL_NATIVE || b + 1 == held;
        waits = waits || (counts && LaneOfBatch(batch) == LaneOfBatch(&lanes->batches[held - 1]) &&
                          batch->waits[before->event] >= before->signal);
    }
    return waits && before->signal != 0;
}

// Whether a frame's batches order every pass after the passes it
// follows, worked out again from the frame view: those its waitFor names
// and the pass of its class before it, in the same batch or through a
// wait of its batch or of an earlier one of its lane (a native pass's,
// the command buffer's before it) on the event the earlier batch signals.
// Each lane's first batch waits for every event's value before the frame,
// and each later one for the lane's batch before it, which makes a wait
// hold for the batches after. Only an assertion calls it.
[[maybe_unused]] static bool HoldsFollows(const mrhiMetalLanes* lanes)
{
    const mrhiDriverFrame* frame = lanes->frame;
    uint32_t lastOf[MRHI_PASS_CLASSES] = {0};
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        const mrhiDriverPass* pass = &frame->passes[p];
        uint32_t held = lanes->passBatches[pass->id.index1];
        if (held == 0)
        {
            return false;
        }
        for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
        {
            uint32_t followed = Followed(pass, lastOf, c);
            uint32_t earlier = followed == 0 ? held : lanes->passBatches[followed];
            if (earlier == 0 || earlier > held ||
                (earlier != held && !WaitsFor(lanes, held, earlier)))
            {
                return false;
            }
        }
        lastOf[pass->passClass] = pass->id.index1;
    }
    const mrhiMetalBatch* last[mrhiMetalLaneCount] = {0};
    for (uint32_t b = 0; b < lanes->batchCount; ++b)
    {
        const mrhiMetalBatch* batch = &lanes->batches[b];
        const mrhiMetalBatch* before = last[LaneOfBatch(batch)];
        last[LaneOfBatch(batch)] = batch;
        for (int event = 0; before == nullptr && event < MRHI_METAL_EVENTS; ++event)
        {
            if (batch->waits[event] < lanes->before[event])
            {
                return false;
            }
        }
        if (before != nullptr && batch->waits[before->event] < before->signal)
        {
            return false;
        }
    }
    return true;
}

void mrhiMetalFinishLanes(mrhiMetalLanes* lanes)
{
    for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
    {
        Close(lanes, (mrhiMetalLane)lane);
    }
    MRHI_ASSERT(HoldsFollows(lanes));
}
