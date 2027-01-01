// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What a graph asks of its clips and they do not have, for a tool that
// pairs them: a condition on an event or a finish that no clip beneath its
// state can meet, and a sync group whose clips carry markers but no name in
// common. The machines and the groups do nothing wrong with any of them, so
// nothing else tells.

#include "bytes.h"
#include "fpenv.h"
#include "graph_clip_step.h"
#include "graph_emit.h"
#include "graph_file.h"
#include "graph_instance.h"
#include "graph_machine.h"
#include "graph_nodes.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct Gaps
{
    const maniGraphBinding* binding;
    maniGraphGap* out;
    uint32_t capacity;
    uint32_t count;
} Gaps;

static void Tell(Gaps* g, maniGraphGap gap)
{
    if (g->count < g->capacity)
    {
        g->out[g->count] = gap;
    }
    g->count += g->count < UINT32_MAX ? 1u : 0u;
}

MANI_NODISCARD static bool HasEvent(const maniClip* clip, uint64_t hash)
{
    bool has = false;
    for (uint32_t i = 0; i < maniClip_GetEventCount(clip) && !has; ++i)
    {
        has = maniClip_GetEvent(clip, i).nameHash == hash;
    }
    return has;
}

// Whether a clip node's clip meets a condition: it has the event of a name,
// or for a finish it does not repeat.
MANI_NODISCARD static bool ClipMeets(const Gaps* g, const uint8_t* record, uint32_t kind,
                                     uint64_t hash)
{
    const maniGraph* graph = &g->binding->graph;
    uint32_t data = maniLoadU32(record + 12);
    const maniClip* clip = maniGraphBoundClip(g->binding, maniGraphWord(graph, data));
    if (kind == maniGraphConditionEvent)
    {
        return HasEvent(clip, hash);
    }
    uint32_t loop = maniGraphWord(graph, data + 2);
    bool repeats =
        loop == maniGraphLoopClip ? clip->loop == maniLoopRepeat : loop == maniGraphLoopRepeat;
    return !repeats || !(clip->duration > 0.0f);
}

// Whether a clip beneath a state meets a condition, as the machine listens
// for it (graph_machine_listen.c); a state whose own machine tells when it
// is finished meets a finish.
MANI_NODISCARD static bool StateMeets(const Gaps* g, const maniGraphMachine* m, uint32_t k,
                                      uint32_t kind, uint64_t hash)
{
    const maniGraph* graph = m->graph;
    uint32_t count = maniGraphMachineState(m, k, 3);
    bool meets =
        kind == maniGraphConditionFinished && maniGraphMachineState(m, k, 1) != MANI_GRAPH_NO_NODE;
    for (uint32_t i = 0; i < count && i < graph->nodeCount && !meets; ++i)
    {
        uint32_t p = maniGraphMachineClip(m, k, i);
        const uint8_t* record =
            graph->nodes + (size_t)(p < graph->nodeCount ? p : 0u) * MANI_GRAPH_NODE_SIZE;
        meets = p < graph->nodeCount && maniLoadU16(record) == maniGraphNodeClip &&
                ClipMeets(g, record, kind, hash);
    }
    return meets;
}

// The conditions of transition t on an event or a finish that nothing
// meets: from a state, by its clips; from any, by no state's.
static void Transition(Gaps* g, uint32_t p, const maniGraphMachine* m, uint32_t t)
{
    uint32_t from = maniGraphMachineTransition(m, t, 0);
    bool any = from == MANI_GRAPH_ANY_STATE;
    uint32_t end = any ? m->states : (from < m->states ? from + 1u : 0u);
    uint32_t first = 0;
    uint32_t count = maniGraphMachineConditionsOf(m, t, &first);
    for (uint32_t c = first; c < first + count; ++c)
    {
        uint32_t at = maniGraphMachineCondition(m, c);
        uint32_t kind = maniGraphMachineWord(m, at);
        bool event = kind == maniGraphConditionEvent;
        uint64_t hash = event ? maniGraphMachineWord(m, at + 1) +
                                    ((uint64_t)maniGraphMachineWord(m, at + 2) << 32)
                              : 0u;
        bool met = !event && kind != maniGraphConditionFinished;
        for (uint32_t k = any ? 0u : from; k < end && !met; ++k)
        {
            met = StateMeets(g, m, k, kind, hash);
        }
        if (!met)
        {
            Tell(g, (maniGraphGap){event ? maniGraphGapEvent : maniGraphGapFinish, p, from,
                                   maniGraphMachineTransition(m, t, 1), MANI_GRAPH_NONE, 0, hash});
        }
    }
}

static MANI_NOINLINE maniResult GapsWork(const maniGraphBinding* binding, maniGraphGap* gapsOut,
                                         uint32_t capacity, uint32_t* countOut)
{
    if (binding == NULL || binding->stamp != MANI_GRAPH_BINDING_STAMP || countOut == NULL ||
        (gapsOut == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    const maniGraph* graph = &binding->graph;
    Gaps g = {binding, gapsOut, capacity, 0};
    for (uint32_t p = 0; p < graph->nodeCount && graph->clipCount > 0; ++p)
    {
        const uint8_t* record = graph->nodes + (size_t)p * MANI_GRAPH_NODE_SIZE;
        maniGraphMachine m = {graph, maniLoadU32(record + 12), maniLoadU32(record + 8)};
        // A machine whose block fits has no more states, transitions and
        // conditions than the instance has words, also when the graph's
        // bytes were changed after the open.
        bool fits = maniLoadU16(record) == maniGraphNodeMachine &&
                    maniGraphFittingBlock(graph, p) != UINT32_MAX;
        uint32_t count = fits ? maniGraphMachineCount(&m) : 0u;
        for (uint32_t t = 0; t < count; ++t)
        {
            Transition(&g, p, &m, t);
        }
    }
    for (uint32_t s = 0; s < graph->syncGroupCount && graph->clipCount > 0; ++s)
    {
        if (maniGraphMarkersApart(&(maniGraphUpdate){.graph = graph, .binding = binding}, s))
        {
            Tell(&g, (maniGraphGap){maniGraphGapMarkers, MANI_GRAPH_NONE, MANI_GRAPH_NONE,
                                    MANI_GRAPH_NONE, s, 0, 0});
        }
    }
    *countOut = g.count;
    return mani_success;
}

maniResult maniGraphBinding_GetGaps(const maniGraphBinding* binding, maniGraphGap* gapsOut,
                                    uint32_t capacity, uint32_t* countOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = GapsWork(binding, gapsOut, capacity, countOut);
    maniFloatEnvLeave(env);
    return result;
}
