// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Positions are normalized playheads; a clip of no duration stays at 0.
// A one-shot records its leading clip's clip seconds left. The whole
// loops a repeating clip wrapped come from where its playhead
// landed, so a crossing at a loop's end counts in one update only. A
// clip's events heard are the stretches its update listed: the same
// ranges, the same whole loops. The bytes stay in the caller's hands
// after the open: a list entry that is not a clip node is skipped, a list
// is at most the nodes long, and a machine or one-shot whose block does
// not fit keeps no record.

#include "graph_machine_listen.h"

#include "bytes.h"
#include "clip_view.h"
#include "graph_file.h"
#include "graph_instance.h"
#include "graph_machine.h"
#include "graph_shot.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct Listen
{
    const maniGraph* graph;
    maniGraphInstance* instance;
    maniGraphCell* cells;
} Listen;

static const uint8_t* Record(const Listen* l, uint32_t p)
{
    return l->graph->nodes + (size_t)p * MANI_GRAPH_NODE_SIZE;
}

static maniGraphNodeState* Node(const Listen* l, uint32_t p)
{
    return &l->cells[l->graph->parameterCount + p].node;
}

static uint32_t Word(const Listen* l, uint32_t at)
{
    return maniGraphWord(l->graph, at);
}

// Whether a node a list names is a clip node with a clip.
MANI_NODISCARD static bool IsClip(const Listen* l, uint32_t p)
{
    return p < l->graph->nodeCount && maniLoadU16(Record(l, p)) == maniGraphNodeClip &&
           l->graph->clipCount > 0;
}

// A list's count as the words give it, at most the nodes.
static uint32_t ListCount(const Listen* l, uint32_t count)
{
    return count < l->graph->nodeCount ? count : l->graph->nodeCount;
}

static maniGraphMachine MachineAt(const Listen* l, uint32_t p)
{
    const uint8_t* record = Record(l, p);
    return (maniGraphMachine){l->graph, maniLoadU32(record + 12), maniLoadU32(record + 8)};
}

// A clip node's clip (IsClip), its loop as the node says.
static maniClip ClipOf(const Listen* l, uint32_t p)
{
    uint32_t data = maniLoadU32(Record(l, p) + 12);
    maniClip clip = *maniGraphBoundClip(l->instance->binding, Word(l, data));
    uint32_t loop = Word(l, data + 2);
    clip.loop = loop == 0 ? clip.loop : (loop == 1 ? maniLoopClamp : maniLoopRepeat);
    return clip;
}

MANI_NODISCARD static bool Repeats(const maniClip* clip)
{
    return clip->loop == maniLoopRepeat && clip->duration > 0.0f;
}

// Whether an event of the name lies in one stretch the playhead passed.
MANI_NODISCARD static bool InRange(const maniClip* clip, double from, double to, uint64_t hash)
{
    uint32_t first = 0;
    uint32_t count = 0;
    maniClipEventRangeEntered(clip, (float)from, (float)to, &first, &count);
    bool heard = false;
    for (uint32_t k = 0; k < count && !heard; ++k)
    {
        heard = maniClip_GetEvent(clip, first + k).nameHash == hash;
    }
    return heard;
}

// Whether the playhead from t0 over step passed an event of the name,
// across wraps (a whole loop passes every event).
MANI_NODISCARD static bool Heard(const maniClip* clip, double t0, double step, uint64_t hash)
{
    double t1 = t0 + step;
    double d = (double)clip->duration;
    if (!Repeats(clip))
    {
        return InRange(clip, t0, t1 < 0.0 ? 0.0 : (t1 > d ? d : t1), hash);
    }
    double wraps = floor(t1 / d);
    if (wraps == 0.0)
    {
        return InRange(clip, t0, t1, hash);
    }
    bool forward = wraps > 0.0;
    double start = forward ? 0.0 : d;
    double end = forward ? d : 0.0;
    return InRange(clip, t0, end, hash) || (fabs(wraps) > 1.0 && InRange(clip, start, end, hash)) ||
           InRange(clip, start, t1 - wraps * d, hash);
}

// State k's clip of greatest effective weight, the first of equals, or
// MANI_GRAPH_NO_NODE when it has none.
static uint32_t Leading(const Listen* l, const maniGraphMachine* m, uint32_t k)
{
    uint32_t leading = MANI_GRAPH_NO_NODE;
    float most = 0.0f;
    for (uint32_t i = 0; i < ListCount(l, maniGraphMachineState(m, k, 3)); ++i)
    {
        uint32_t clip = maniGraphMachineClip(m, k, i);
        if (!IsClip(l, clip))
        {
            continue;
        }
        float weight = Node(l, clip)->weight;
        if (leading == MANI_GRAPH_NO_NODE || weight > most)
        {
            leading = clip;
            most = weight;
        }
    }
    return leading;
}

// The leading clip's move: positions before and after, whole wraps.
static void Move(const Listen* l, uint32_t clip, uint32_t* block)
{
    const maniGraphNodeState* s = Node(l, clip);
    maniClip c = ClipOf(l, clip);
    double d = (double)c.duration;
    double before = d > 0.0 ? s->from / d : 0.0;
    double after = d > 0.0 ? s->time / d : 0.0;
    double wraps = Repeats(&c) ? floor((s->from + s->step - s->time) / d + 0.5) : 0.0;
    maniGraphSetBlockDouble(block, maniGraphBlockBefore, before < 1.0 ? before : 1.0);
    maniGraphSetBlockDouble(block, maniGraphBlockPosition, after < 1.0 ? after : 1.0);
    maniGraphSetBlockDouble(block, maniGraphBlockWraps, wraps);
}

// Whether the current state finished: its nearest machine final and
// settled, or with none its leading clip, not repeating, at the end it
// moves toward (its end when still). A nearest node that is no machine
// with a block that fits never finishes.
MANI_NODISCARD static bool Finished(const Listen* l, const maniGraphMachine* m, uint32_t k,
                                    uint32_t leading)
{
    uint32_t nearest = maniGraphMachineState(m, k, 1);
    if (nearest != MANI_GRAPH_NO_NODE)
    {
        const uint32_t* block = maniGraphNodeBlockRead(l->instance, nearest);
        if (block == NULL || maniLoadU16(Record(l, nearest)) != maniGraphNodeMachine)
        {
            return false;
        }
        maniGraphMachine inner = MachineAt(l, nearest);
        return maniGraphMachineState(&inner, block[maniGraphBlockCurrent], 0) != 0 &&
               block[maniGraphBlockRunning] == MANI_GRAPH_NO_TRANSITION;
    }
    if (leading == MANI_GRAPH_NO_NODE)
    {
        return false;
    }
    const maniGraphNodeState* s = Node(l, leading);
    maniClip c = ClipOf(l, leading);
    return !Repeats(&c) && (s->step < 0.0 ? s->time <= 0.0 : s->time >= (double)c.duration);
}

// Each event condition of the current state's candidates heard from a
// clip beneath the state that listed its events.
static void Hear(const Listen* l, const maniGraphMachine* m, uint32_t* block, uint32_t k)
{
    for (uint32_t t = 0; t < maniGraphMachineCount(m); ++t)
    {
        uint32_t from = maniGraphMachineTransition(m, t, 0);
        uint32_t first = 0;
        uint32_t count = maniGraphMachineConditionsOf(m, t, &first);
        count = (from == k || from == MANI_GRAPH_ANY_STATE) ? count : 0u;
        for (uint32_t c = first; c < first + count; ++c)
        {
            uint32_t at = maniGraphMachineCondition(m, c);
            if (maniGraphMachineWord(m, at) != maniGraphConditionEvent)
            {
                continue;
            }
            uint64_t hash =
                maniGraphMachineWord(m, at + 1) + ((uint64_t)maniGraphMachineWord(m, at + 2) << 32);
            bool heard = false;
            for (uint32_t i = 0; i < ListCount(l, maniGraphMachineState(m, k, 3)) && !heard; ++i)
            {
                uint32_t clip = maniGraphMachineClip(m, k, i);
                if (!IsClip(l, clip))
                {
                    continue;
                }
                const maniGraphNodeState* s = Node(l, clip);
                maniClip view = ClipOf(l, clip);
                heard = (s->flags & MANI_GRAPH_LISTED) != 0 && Heard(&view, s->from, s->step, hash);
            }
            if (heard)
            {
                maniGraphSetMachineHeard(m, block, c);
            }
        }
    }
}

// One machine's record: the loops of the move before added, then this
// update's move, finish and events; a machine no parent reached records
// no move and keeps its finish.
static void Keep(const Listen* l, uint32_t p)
{
    maniGraphMachine m = MachineAt(l, p);
    uint32_t* block = maniGraphNodeBlock(l->instance, p);
    if (block == NULL)
    {
        return;
    }
    double loops = maniGraphBlockDouble(block, maniGraphBlockLoops);
    bool finished = block[maniGraphBlockFinished] != 0;
    loops += fabs(maniGraphRecordMove(block));
    maniGraphClearRecord(&m, block);
    maniGraphSetBlockDouble(block, maniGraphBlockLoops, loops);
    block[maniGraphBlockFinished] = finished ? 1u : 0u;
    if ((Node(l, p)->flags & MANI_GRAPH_REACHED) == 0)
    {
        return;
    }
    uint32_t k = block[maniGraphBlockCurrent];
    uint32_t leading = Leading(l, &m, k);
    if (leading != MANI_GRAPH_NO_NODE)
    {
        Move(l, leading, block);
    }
    block[maniGraphBlockFinished] = Finished(l, &m, k, leading) ? 1u : 0u;
    Hear(l, &m, block, k);
}

// What clip node p has left toward the end it moves to: none if it repeats.
static double LeftIn(const Listen* l, uint32_t p, bool back)
{
    maniClip c = ClipOf(l, p);
    double time = Node(l, p)->time;
    double left = back ? time : (double)c.duration - time;
    return Repeats(&c) ? HUGE_VAL : (left > 0.0 ? left : 0.0);
}

// A one-shot's block: its leading clip, the way that one moves, and the
// clip seconds it has left (+inf for none).
static void KeepShot(const Listen* l, uint32_t p, uint32_t* block)
{
    maniGraphShot shot = {l->graph, maniLoadU32(Record(l, p) + 12), 0};
    uint32_t leading = MANI_GRAPH_NONE;
    float most = 0.0f;
    for (uint32_t i = 0; i < ListCount(l, maniGraphShotWord(&shot, maniGraphShotClips)); ++i)
    {
        uint32_t clip = maniGraphShotClip(&shot, i);
        if (!IsClip(l, clip))
        {
            continue;
        }
        float weight = Node(l, clip)->weight;
        if (leading == MANI_GRAPH_NONE || weight > most)
        {
            leading = i;
            most = weight;
        }
    }
    double left = HUGE_VAL;
    if (leading != MANI_GRAPH_NONE)
    {
        uint32_t clip = maniGraphShotClip(&shot, leading);
        bool back = Node(l, clip)->step < 0.0;
        left = LeftIn(l, clip, back);
        leading = 2 * leading + (back ? 1u : 0u);
    }
    maniGraphSetBlockDouble(block, maniGraphShotRemaining, left);
    block[maniGraphShotLeading] = leading;
}

void maniGraphListen(maniGraphInstance* instance)
{
    const maniGraph* graph = &instance->binding->graph;
    Listen l = {graph, instance, instance->cells};
    for (uint32_t p = 0; p < graph->nodeCount; ++p)
    {
        uint32_t kind = maniLoadU16(Record(&l, p));
        maniGraphMachine m = MachineAt(&l, p);
        if (kind == maniGraphNodeMachine && maniGraphMachineListening(&m))
        {
            Keep(&l, p);
        }
        else if (kind == maniGraphNodeOneShot)
        {
            uint32_t* block = maniGraphNodeBlock(instance, p);
            if (block != NULL && (Node(&l, p)->flags & MANI_GRAPH_REACHED) != 0)
            {
                KeepShot(&l, p, block);
            }
        }
    }
}

// What a one-shot has left in the clips of now, where its leading clip is
// another than in then.
static void CarryShot(const Listen* now, const Listen* then, uint32_t p, uint32_t* block)
{
    maniGraphShot shot = {then->graph, maniLoadU32(Record(then, p) + 12), 0};
    uint32_t leading = block[maniGraphShotLeading];
    uint32_t clip =
        leading != MANI_GRAPH_NONE ? maniGraphShotClip(&shot, leading / 2) : MANI_GRAPH_NONE;
    if (!IsClip(then, clip))
    {
        return;
    }
    maniClip before = ClipOf(then, clip);
    maniClip after = ClipOf(now, clip);
    if (maniClip_GetIdentity(&before) != maniClip_GetIdentity(&after))
    {
        maniGraphSetBlockDouble(block, maniGraphShotRemaining, LeftIn(now, clip, leading % 2 != 0));
    }
}

void maniGraphCarryShots(maniGraphInstance* instance, const maniGraphInstance* from)
{
    const maniGraph* graph = &from->binding->graph;
    Listen now = {&instance->binding->graph, instance, instance->cells};
    // Read alone.
    Listen then = {graph, (maniGraphInstance*)from, ((maniGraphInstance*)from)->cells};
    for (uint32_t p = 0; p < graph->nodeCount; ++p)
    {
        uint32_t* block = maniLoadU16(Record(&then, p)) == maniGraphNodeOneShot
                              ? maniGraphNodeBlock(instance, p)
                              : NULL;
        if (block != NULL && block[maniGraphShotPhase] != maniGraphShotIdle)
        {
            CarryShot(&now, &then, p, block);
        }
    }
}
