// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// An instance goes on from another whose graph differs only in its clips.
// Parameters, weights, machines, one-shots and every node's history are
// taken over as they are; a clip that is another one now stands as far
// through as the old one stood, by its share of the length. What ran in
// the old clip in seconds is made anew: its events that last end, and a
// one-shot learns what its new clip has left.

#include "bytes.h"
#include "fpenv.h"
#include "graph_clip_step.h"
#include "graph_emit.h"
#include "graph_file.h"
#include "graph_instance.h"
#include "graph_lasting.h"
#include "graph_machine_listen.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

static uint32_t KindOf(const maniGraph* graph, uint32_t p)
{
    return maniLoadU16(graph->nodes + (size_t)p * MANI_GRAPH_NODE_SIZE);
}

static const maniClip* ClipAt(const maniGraphBinding* binding, uint32_t p)
{
    const uint8_t* record = binding->graph.nodes + (size_t)p * MANI_GRAPH_NODE_SIZE;
    return maniGraphBoundClip(binding, maniGraphWord(&binding->graph, maniLoadU32(record + 12)));
}

// The playhead of a clip node taken to its new clip: the same place of the
// same clip, else the same share of the length. u lists for the instance
// left, whose events that last in the old clip end.
static void TakeClip(maniGraphUpdate* u, maniGraphInstance* instance, uint32_t p)
{
    const maniClip* now = ClipAt(instance->binding, p);
    const maniClip* then = ClipAt(u->binding, p);
    if (maniClip_GetIdentity(now) == maniClip_GetIdentity(then))
    {
        return;
    }
    maniClip clip;
    maniGraphSpot spot;
    if (maniGraphClipSpot(u, p, &clip, &spot))
    {
        maniGraphLastingJump(u, p, &spot, NULL);
    }
    maniGraphNodeState* s = &instance->cells[u->graph->parameterCount + p].node;
    double share = then->duration > 0.0f ? s->time / (double)then->duration : 0.0;
    double time = share * (double)now->duration;
    s->time = time < (double)now->duration ? time : (double)now->duration;
    // The next update begins the events its new place stands in.
    s->word = 0;
}

// Each inertialize node eases what it gives next from what it gave last.
// One without weight holds no output and eases nothing.
static void Ease(maniGraphInstance* instance, float seconds)
{
    maniGraphUpdate u = {
        .instance = instance, .graph = &instance->binding->graph, .binding = instance->binding};
    for (uint32_t p = 0; p < u.graph->nodeCount; ++p)
    {
        if (KindOf(u.graph, p) == maniGraphNodeInertialize &&
            maniGraphNodeBlock(instance, p) != NULL)
        {
            maniGraphRequest(&u, p, seconds);
        }
    }
}

// Whether the two graphs are one but for their clips. The hash says so; a
// crafted file may have another's, so what the copy relies on is compared.
MANI_NODISCARD static bool SameStructure(const maniGraphBinding* a, const maniGraphBinding* b)
{
    const maniGraph* g = &a->graph;
    const maniGraph* h = &b->graph;
    return g->structure == h->structure && g->parameterCount == h->parameterCount &&
           g->nodeCount == h->nodeCount && g->syncGroupCount == h->syncGroupCount &&
           g->machineWords == h->machineWords && g->skeletonBoneCount == h->skeletonBoneCount &&
           a->poseCount == b->poseCount;
}

static MANI_NOINLINE maniResult ContinueWork(maniGraphInstance* instance,
                                             const maniGraphInstance* from, float seconds,
                                             maniGraphEvent* events, uint32_t capacity,
                                             uint32_t* countOut)
{
    if (instance == NULL || instance->stamp != MANI_GRAPH_INSTANCE_STAMP || from == NULL ||
        from->stamp != MANI_GRAPH_INSTANCE_STAMP || instance == from ||
        !SameStructure(instance->binding, from->binding) ||
        !(isfinite(seconds) && seconds >= 0.0f) || (events == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    maniGraphCopyState(instance, from);
    // The instance left is read alone: a jump lists and moves nothing.
    maniGraphUpdate u = {.instance = (maniGraphInstance*)from,
                         .graph = &from->binding->graph,
                         .binding = from->binding,
                         .events = events,
                         .capacity = capacity};
    for (uint32_t p = 0; p < u.graph->nodeCount && u.graph->clipCount > 0; ++p)
    {
        if (KindOf(u.graph, p) == maniGraphNodeClip)
        {
            TakeClip(&u, instance, p);
        }
    }
    maniGraphCarryShots(instance, from);
    if (seconds > 0.0f)
    {
        Ease(instance, seconds);
    }
    if (countOut != NULL)
    {
        *countOut = (uint32_t)u.count;
    }
    return mani_success;
}

maniResult maniGraphInstance_Continue(maniGraphInstance* instance, const maniGraphInstance* from,
                                      float easeSeconds, maniGraphEvent* eventsOut,
                                      uint32_t capacity, uint32_t* countOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = ContinueWork(instance, from, easeSeconds, eventsOut, capacity, countOut);
    maniFloatEnvLeave(env);
    return result;
}
