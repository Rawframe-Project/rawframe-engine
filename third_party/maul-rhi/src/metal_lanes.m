// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Metal device's lanes (metal_lanes.h). A batch is committed when it
// closes, and waits only for batches closed before a pass was encoded into
// it: every wait names a value whose signal is committed before it. Each event is
// signalled in the order of its values, since every batch on a lane waits
// for the one before just before it signals, and every native pass's
// command buffer comes after a wait for the one before.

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

// A transfer pass comes as one where nothing else in the frame touches what
// it copies, and else with the class of the passes that do. Its copies go
// among the graphics queue's passes, where Metal runs them beside whatever
// does not touch what they do: on a queue of their own they would gain
// nothing (docs/internals/metal.md has the measurements).
static mrhiMetalLane LaneOfClass(mrhiPassClass passClass)
{
    return passClass == mrhi_passAsyncCompute ? mrhiMetalLaneCompute : mrhiMetalLaneGraphics;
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
// values, for all its lane has waited for so far and, on the graphics lane,
// for the last native pass.
static void Open(mrhiMetalLanes* lanes, mrhiMetalLane lane, const uint64_t* waits)
{
    // A pass opens one batch at most, beside the frame's first and last.
    MRHI_ASSERT(lanes->batchCount < lanes->batchLimit);
    mrhiMetalBatch* batch = &lanes->batches[lanes->batchCount++];
    *batch = (mrhiMetalBatch){.event = lane};
    Note(lanes, lane, waits);
    if (lane == mrhiMetalLaneGraphics)
    {
        uint64_t native = lanes->values[MRHI_METAL_NATIVE];
        Raise(&lanes->waited[lane][MRHI_METAL_NATIVE],
              native > lanes->done[MRHI_METAL_NATIVE] ? native : 0);
    }
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        batch->waits[event] = lanes->waited[lane][event];
        // Signalled by a command buffer committed before.
        MRHI_ASSERT(batch->waits[event] <= lanes->values[event]);
    }
    lanes->open[lane] = lanes->batchCount;
    lanes->empty[lane] = true;
    lanes->commands[lane] = [lanes->queues[lane] commandBuffer];
    Wait(lanes, lanes->commands[lane], batch->waits);
}

// Has a lane's open batch, which holds no pass yet, wait for more.
static void Widen(mrhiMetalLanes* lanes, mrhiMetalLane lane, const uint64_t* waits)
{
    mrhiMetalBatch* batch = &lanes->batches[lanes->open[lane] - 1];
    Note(lanes, lane, waits);
    for (int event = 0; event < MRHI_METAL_EVENTS; ++event)
    {
        Raise(&batch->waits[event], waits[event]);
        MRHI_ASSERT(batch->waits[event] <= lanes->values[event]);
    }
    Wait(lanes, lanes->commands[lane], waits);
}

// Closes a lane's open batch, if any: it waits for the lane's batch
// before, signals the lane's next value and is committed. The wait stands
// after all the batch's work, which it holds nothing of back.
static void Close(mrhiMetalLanes* lanes, mrhiMetalLane lane)
{
    if (lanes->open[lane] == 0)
    {
        return;
    }
    mrhiMetalBatch* batch = &lanes->batches[lanes->open[lane] - 1];
    lanes->open[lane] = 0;
    if (lanes->values[lane] != 0)
    {
        [lanes->commands[lane] encodeWaitForEvent:lanes->events[lane] value:lanes->values[lane]];
    }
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
        lanes->unsettled[lane] = value;
        lanes->stamping[lane] = false;
    }
    MRHI_ASSERT(lanes->commits->count < lanes->commitLimit);
    mrhiMetalCommit(lanes->commits, lanes->commands[lane]);
    lanes->commands[lane] = nil;
}

// A value of an event, or 0 where the frames known to have finished left it.
static uint64_t Running(const mrhiMetalLanes* lanes, int event, uint64_t value)
{
    return value > lanes->done[event] ? value : 0;
}

// Whether a pass of the frame, placed on its lane, can follow another
// lane's work of an earlier frame, or work of any that named a heap.
static bool Meets(const mrhiMetalLanes* lanes)
{
    bool uses[mrhiMetalLaneCount] = {false};
    for (uint32_t p = 0; p < lanes->frame->passCount; ++p)
    {
        uses[lanes->passLanes[lanes->frame->passes[p].id.index1]] = true;
    }
    for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
    {
        if (Running(lanes, lane, lanes->heaped[lane]) != 0)
        {
            return true;
        }
        for (int other = 0; other < mrhiMetalLaneCount; ++other)
        {
            if (uses[lane] && other != lane && lanes->before[other] != 0)
            {
                return true;
            }
        }
    }
    return false;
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
        lanes->done[event] = lanes->ends[lanes->frameCount % MRHI_METAL_FRAMES][event];
        lanes->before[event] = lanes->values[event] > lanes->done[event] ? lanes->values[event] : 0;
    }
    for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
    {
        lanes->open[lane] = 0;
        lanes->heapedBefore[lane] = lanes->heaped[lane];
        lanes->sampledBefore[lane] = lanes->sampled[lane];
        // What the frame follows of the frames before it, its passes say as
        // they are entered. A native pass alone may have reached more.
        memset(lanes->waited[lane], 0, sizeof(lanes->waited[lane]));
        lanes->waited[lane][MRHI_METAL_NATIVE] = lanes->before[MRHI_METAL_NATIVE];
        lanes->stamped[lane] = 0;
        lanes->unsettledBefore[lane] = Running(lanes, lane, lanes->unsettled[lane]);
        lanes->settledIn[lane] = 0;
        lanes->stamping[lane] = false;
    }
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        lanes->passBatches[frame->passes[p].id.index1] = 0;
        lanes->followed[frame->passes[p].id.index1] = false;
    }
    Place(lanes);
    mrhiMetalBeginUses(&lanes->uses, frame, (uint32_t)(lanes->frameCount % MRHI_METAL_FRAMES),
                       Meets(lanes));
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
// the sealed state.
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
        if (barrier->pass.index1 == pass->id.index1 && barrier->before == mrhi_stateSealed)
        {
            unseals = true;
            // The pass itself waits, and only a write of the object has to
            // wait again: it may come in a later frame.
            mrhiMetalNoteUnsealed(&lanes->uses, barrier->resource.index1, lanes->heaped);
        }
    }
    return unseals;
}

// Raises waits to the work of the frames before that a pass has to follow
// and that Metal does not order. It orders a lane's own by what is bound or
// named to an encoder. It does not see what a shader reads through a heap
// without the pass declaring it, a sealed object: so what takes one out of
// that state follows every pass that may have read it so, and a pass that
// names a heap follows the frame that sealed last, whose work, or that of
// one before it, wrote what it may read. Nor does it track a timestamp set,
// whose queries a frame may still resolve when the next one writes them.
// Between lanes it orders nothing, so there a pass follows the work that
// used what it declares as well.
static void Unseen(mrhiMetalLanes* lanes, const mrhiDriverPass* pass, mrhiMetalLane lane,
                   uint64_t* waits)
{
    bool unseals = Unseals(lanes, pass);
    mrhiMetalFollowUses(&lanes->uses, pass, lane, waits);
    for (int on = 0; on < mrhiMetalLaneCount; ++on)
    {
        // Within the frame, the core orders the lanes.
        uint64_t heaped = on == (int)lane ? lanes->heaped[on] : lanes->heapedBefore[on];
        Raise(&waits[on], unseals ? heaped : 0);
        Raise(&waits[on], pass->heap != 0 ? lanes->sealed[on] : 0);
        Raise(&waits[on], pass->timestampSet != 0 ? lanes->sampledBefore[on] : 0);
        waits[on] = Running(lanes, on, waits[on]);
    }
}

// Has a lane's open batch wait for the samples of the frames before that no
// resolve has waited for: one written late would otherwise land in a query
// that the batch's timed pass writes again.
static void FollowSamples(mrhiMetalLanes* lanes, mrhiMetalLane lane)
{
    if (lanes->settledIn[lane] == lanes->open[lane])
    {
        return;
    }
    lanes->settledIn[lane] = lanes->open[lane];
    for (int other = 0; other < mrhiMetalLaneCount; ++other)
    {
        if (lanes->unsettledBefore[other] != 0)
        {
            [lanes->commands[lane] encodeWaitForEvent:lanes->settled[other]
                                                value:lanes->unsettledBefore[other]];
        }
    }
}

id<MTLCommandBuffer> mrhiMetalEnterPass(mrhiMetalLanes* lanes, const mrhiDriverPass* pass,
                                        bool resolvesTimestamps)
{
    mrhiMetalLane lane = lanes->passLanes[pass->id.index1];
    uint64_t waits[MRHI_METAL_EVENTS] = {0};
    Unseen(lanes, pass, lane, waits);
    if (Follow(lanes, pass, lane, waits))
    {
        if (lanes->open[lane] != 0 && lanes->empty[lane])
        {
            Widen(lanes, lane, waits);
        }
        else
        {
            Close(lanes, lane);
        }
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
            lanes->unsettled[other] = 0;
        }
    }
    if (pass->timestampSet != 0)
    {
        FollowSamples(lanes, lane);
    }
    lanes->empty[lane] = false;
    lanes->stamping[lane] = lanes->stamping[lane] || pass->timestampSet != 0;
    // The value the open batch will signal.
    uint64_t value = lanes->values[lane] + 1;
    lanes->heaped[lane] = pass->heap != 0 ? value : lanes->heaped[lane];
    lanes->sampled[lane] =
        pass->timestampSet != 0 || resolvesTimestamps ? value : lanes->sampled[lane];
    mrhiMetalNoteUses(&lanes->uses, pass, lane, value);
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
    // Neither Metal nor the library may see all that the program's commands
    // reach, so they follow all the work before them, and the next batch
    // waits again for all that the gate waits for.
    uint64_t waits[MRHI_METAL_EVENTS] = {0};
    memcpy(waits, lanes->before, sizeof(waits));
    (void)Follow(lanes, pass, mrhiMetalLaneGraphics, waits);
    Close(lanes, mrhiMetalLaneGraphics);
    Raise(&waits[mrhiMetalLaneGraphics], lanes->values[mrhiMetalLaneGraphics]);
    Raise(&waits[MRHI_METAL_NATIVE], lanes->values[MRHI_METAL_NATIVE]);
    Note(lanes, mrhiMetalLaneGraphics, waits);
    memcpy(waits, lanes->waited[mrhiMetalLaneGraphics], sizeof(waits));
    id<MTLCommandQueue> queue = lanes->queues[mrhiMetalLaneGraphics];
    // The program's command buffer takes no wait at its start, so one of
    // the library's that only waits goes before it on the queue.
    id<MTLCommandBuffer> gate = [queue commandBuffer];
    Wait(lanes, gate, waits);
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

// Whether a frame's batches order every pass after the passes it
// follows, worked out again from the frame view: those its waitFor names
// and the pass of its class before it, which are in the same batch, in an
// earlier one of its lane, which Metal orders, or in one whose signal the
// pass's batch waits for at its start. So is every pass before or after a
// native one on the graphics lane. Each pass's batch also waits for the
// other lane's work of earlier frames that used what the pass does. Only an
// assertion calls it.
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
        const mrhiMetalBatch* batch = &lanes->batches[held - 1];
        for (uint32_t c = 0; c <= MRHI_PASS_CLASSES; ++c)
        {
            uint32_t followed = Followed(pass, lastOf, c);
            uint32_t earlier = followed == 0 ? held : lanes->passBatches[followed];
            const mrhiMetalBatch* before = &lanes->batches[earlier == 0 ? 0 : earlier - 1];
            bool waits = before->signal != 0 && batch->waits[before->event] >= before->signal;
            // A batch that waits for another's may have been opened before it,
            // empty until then.
            if (earlier == 0 || (batch->event == before->event ? earlier > held : !waits))
            {
                return false;
            }
        }
        lastOf[pass->passClass] = pass->id.index1;
        uint64_t earlier[mrhiMetalLaneCount] = {0};
        mrhiMetalFollowUses(&lanes->uses, pass, LaneOfBatch(batch), earlier);
        for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
        {
            if (batch->waits[lane] < Running(lanes, lane, earlier[lane]))
            {
                return false;
            }
        }
    }
    for (uint32_t b = 0; b < lanes->batchCount; ++b)
    {
        const mrhiMetalBatch* batch = &lanes->batches[b];
        const mrhiMetalBatch* last = b == 0 ? batch : batch - 1;
        bool native = batch->event == MRHI_METAL_NATIVE || last->event == MRHI_METAL_NATIVE;
        if (native && last != batch && LaneOfBatch(batch) == LaneOfBatch(last) &&
            batch->waits[last->event] < last->signal)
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
    // The frame's end seals: its barriers come last.
    const mrhiDriverFrame* frame = lanes->frame;
    bool seals = false;
    for (; lanes->barrierAt < frame->barrierCount; ++lanes->barrierAt)
    {
        seals = seals || frame->barriers[lanes->barrierAt].after == mrhi_stateSealed;
    }
    for (int lane = 0; seals && lane < mrhiMetalLaneCount; ++lane)
    {
        lanes->sealed[lane] = lanes->values[lane];
    }
    memcpy(lanes->ends[lanes->frameCount % MRHI_METAL_FRAMES], lanes->values,
           sizeof(lanes->values));
    ++lanes->frameCount;
    MRHI_ASSERT(HoldsFollows(lanes));
}
