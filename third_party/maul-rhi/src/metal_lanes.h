// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Metal device's lanes (metal_lanes.m): the graphics, async compute and
// transfer command queues a frame's passes run on, an event each, and a
// frame's batches of work on them. A pass runs on its class's queue,
// except that a pass touching a surface image and a native pass run on
// the graphics queue, where the frame presents. A pass follows the passes
// its waitFor names and the pass of its class before it, which keeps a
// class in order across lanes. A lane's passes go in the frame's order
// into batches, a new one where a pass follows another lane's pass that
// its lane has not waited for in the frame, and after a pass that another
// lane is the first to wait for. A batch is one command buffer: it
// waits first for the batch before it on its lane, for the other lanes'
// batches its first pass follows and, as its lane's first in the frame,
// for every lane's work before the frame; and it signals its lane's
// event last. Metal signals an event once the command buffer's earlier
// commands finish, not the queue's, so the wait for the lane's batch
// before is what makes a signal stand for the lane's work up to it, and a
// batch's wait hold for the lane's batches after it.
// A native pass's command buffer is the program's, which takes no wait
// at its start: a command buffer of the library's that only waits runs
// before it on the graphics queue, which blocks there until the waits
// are met, and the native pass's command buffer signals the native
// event last.
//
// Timestamps take more: Metal writes an encoder's stage-boundary samples
// after its commands, and no event signalled on the GPU promises them
// written (docs/internals/metal.md has the measurements). A batch with a pass
// that writes timestamps sets its lane's settled event, a shared event,
// to its value from its completion handler; a pass that resolves
// timestamps first closes every lane's batch that writes them, and its
// command buffer waits for each lane's settled event at the value of the
// last such batch. Included by the driver's Objective-C files only.

#ifndef MAUL_RHI_SRC_METAL_LANES_H
#define MAUL_RHI_SRC_METAL_LANES_H

#include "driver.h"
#include "metal_transient.h"

#include <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>

typedef enum mrhiMetalLane
{
    mrhiMetalLaneGraphics,
    mrhiMetalLaneCompute,
    mrhiMetalLaneTransfer,
    mrhiMetalLaneCount,
} mrhiMetalLane;

// The events batches wait for and signal: each lane's, then the one
// native passes' command buffers signal.
#define MRHI_METAL_NATIVE mrhiMetalLaneCount
#define MRHI_METAL_EVENTS (mrhiMetalLaneCount + 1)

// A shared texture a frame hands over: its timeline's surface, retained,
// and the value there the frame moves on by one (metal_shared.h).
typedef struct mrhiMetalHandOver
{
    IOSurfaceRef timeline;
    uint64_t from;
} mrhiMetalHandOver;

// The command buffers a frame committed, retained, in the order they
// were committed, the native passes' among them, and the shared textures
// it hands over. The frame is done when all have completed; the last
// completion handler to run settles it: it hands the textures over, puts
// the frame's transients to rest, signals done, and marks the frame settled last, after which it
// touches nothing of the frame's.
typedef struct mrhiMetalCommits
{
    id<MTLCommandBuffer>* buffers;
    uint32_t count;
    mrhiMetalHandOver* handOvers;
    uint32_t handOverCount;
    mrhiMetalTransients* transients;
    _Atomic uint32_t running;
    _Atomic bool settled;
    dispatch_semaphore_t done;
} mrhiMetalCommits;

// A batch of a frame's work: the event it signals (its lane's, or the
// native event for a native pass's command buffer), the values of each
// event it waits for first (0 for none), and the value it signals.
typedef struct mrhiMetalBatch
{
    uint32_t event;
    uint64_t waits[MRHI_METAL_EVENTS];
    uint64_t signal;
} mrhiMetalBatch;

typedef struct mrhiMetalLanes
{
    // The queues by lane, the graphics one the device's own; the events,
    // and the value each last took.
    id<MTLCommandQueue> queues[mrhiMetalLaneCount];
    id<MTLEvent> events[MRHI_METAL_EVENTS];
    uint64_t values[MRHI_METAL_EVENTS];
    // Each lane's settled event, and, in the frame recording, the value of
    // its last batch closed with a pass that writes timestamps (0 for
    // none), and whether its open batch has one.
    id<MTLSharedEvent> settled[mrhiMetalLaneCount];
    uint64_t stamped[mrhiMetalLaneCount];
    bool stamping[mrhiMetalLaneCount];
    // The command buffers a frame commits at most, and its batches.
    uint32_t commitLimit;
    uint32_t batchLimit;
    mrhiMetalBatch* batches;
    uint32_t batchCount;
    // By kept pass, by its id's index: its lane, its batch's index plus
    // one, and whether a pass on another lane is the first to wait for it.
    mrhiMetalLane* passLanes;
    uint32_t* passBatches;
    bool* followed;
    // The frame recording: its view and the commits it adds to; each
    // event's value before the frame; each lane's open batch (its index
    // plus one, 0 for none), its command buffer and whether it took a
    // batch; and the last pass of each class so far.
    const mrhiDriverFrame* frame;
    mrhiMetalCommits* commits;
    uint64_t before[MRHI_METAL_EVENTS];
    uint32_t open[mrhiMetalLaneCount];
    id<MTLCommandBuffer> commands[mrhiMetalLaneCount];
    bool started[mrhiMetalLaneCount];
    // By lane, the greatest value of each event that its command buffers of
    // the frame wait for. A pass that needs no greater one opens no batch.
    uint64_t waited[mrhiMetalLaneCount][MRHI_METAL_EVENTS];
    // What the gates of the native passes since the last graphics batch
    // wait for, which the next graphics batch waits for as well.
    uint64_t gated[MRHI_METAL_EVENTS];
    // Whether a pass in each lane's open batch names a heap.
    bool heaped[mrhiMetalLaneCount];
    uint32_t lastOf[MRHI_PASS_CLASSES];
    // The frame's barriers looked at so far, which are in the passes' order.
    uint32_t barrierAt;
} mrhiMetalLanes;

// Makes the async compute and transfer queues beside the device's, each
// labelled as the device is with its lane's name after, and the events:
// false when Metal makes one not, with those made released.
MRHI_NODISCARD bool mrhiMetalOpenLanes(mrhiMetalLanes* lanes, id<MTLDevice> device,
                                       id<MTLCommandQueue> queue, NSString* label);

// Releases the queues and events the lanes made.
void mrhiMetalCloseLanes(mrhiMetalLanes* lanes);

// Commits a command buffer of a frame, retained, its completion counted.
void mrhiMetalCommit(mrhiMetalCommits* commits, id<MTLCommandBuffer> commands);

// Counts one of a frame's commits as completed, settling the frame when
// it was the last.
void mrhiMetalCompleted(mrhiMetalCommits* commits);

// Begins a frame's recording: places each pass on its lane, marks the
// passes another lane is the first to wait for, and opens the graphics
// lane's first batch, whose command buffer it returns.
id<MTLCommandBuffer> mrhiMetalBeginLanes(mrhiMetalLanes* lanes, const mrhiDriverFrame* frame,
                                         mrhiMetalCommits* commits);

// Before a pass records: returns its lane's command buffer, in a new
// batch where it follows another lane's pass that its lane has not waited
// for in the frame, or where it takes an object out of the sealed state
// that a heap may have read, waiting first for the timestamps the frame
// wrote so far to be settled where the pass resolves some.
id<MTLCommandBuffer> mrhiMetalEnterPass(mrhiMetalLanes* lanes, const mrhiDriverPass* pass,
                                        bool resolvesTimestamps);

// After a pass recorded: commits its batch when a pass on another lane is
// the first to wait for it.
void mrhiMetalLeavePass(mrhiMetalLanes* lanes, const mrhiDriverPass* pass);

// Runs a native pass: commits the graphics lane's batch, a command
// buffer that waits for what the pass follows, and the pass's command
// buffer (one of the library's when the program gave none), which
// signals the native event.
void mrhiMetalNativePass(mrhiMetalLanes* lanes, const mrhiDriverPass* pass);

// Ends the passes: for a frame that presents, returns the graphics
// lane's command buffer, in a new batch when it has none open; nil
// otherwise.
id<MTLCommandBuffer> mrhiMetalEndLanes(mrhiMetalLanes* lanes, bool presents);

// Commits every batch still open.
void mrhiMetalFinishLanes(mrhiMetalLanes* lanes);

#endif // MAUL_RHI_SRC_METAL_LANES_H
