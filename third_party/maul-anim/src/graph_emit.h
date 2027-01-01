// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// An update in progress, shared by the update and the motion
// matching nodes' step: its instance, events and root motion, the events
// a stretch of a clip passes, and an inertialize node's request.

#ifndef MAUL_ANIM_SRC_GRAPH_EMIT_H
#define MAUL_ANIM_SRC_GRAPH_EMIT_H

#include "bytes.h"
#include "graph_file.h"
#include "graph_instance.h"
#include "graph_match.h"
#include "root_motion.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/match.h"
#include "maul-anim/rootmotion.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct maniGraphUpdate
{
    maniGraphInstance* instance;
    const maniGraph* graph;
    const maniGraphBinding* binding;
    double delta;
    maniGraphEvent* events;
    uint32_t capacity;
    // Nonzero once a node's data failed: the update reports mani_errorFormat.
    uint32_t failed;
    uint64_t count;
    maniRootMotionSum root;
} maniGraphUpdate;

static inline maniGraphNodeState* maniGraphUpdateNode(const maniGraphUpdate* u, uint32_t p)
{
    return &u->instance->cells[u->graph->parameterCount + p].node;
}

// Data word at, 0 past the words (maniGraphWord).
static inline uint32_t maniGraphUpdateWord(const maniGraphUpdate* u, uint32_t at)
{
    return maniGraphWord(u->graph, at);
}

// A scalar's value: its float parameter's, or its literal (also for a
// parameter past the count).
static inline float maniGraphUpdateScalar(const maniGraphUpdate* u, uint32_t at)
{
    const maniGraphValue* v =
        maniGraphParameterValue(u->graph, u->instance->cells, maniGraphUpdateWord(u, at));
    if (v != NULL)
    {
        return v->f[0];
    }
    uint32_t bits = maniGraphUpdateWord(u, at + 1);
    float value = 0.0f;
    memcpy(&value, &bits, sizeof value);
    return value;
}

// The events of one stretch of a clip node's (or motion matching node's)
// clip slot, from one clip time to another, in the order they are passed,
// listed while the buffer lasts and counted. The caller has checked the
// clip's view, and that none of its events lasts.
void maniGraphEmit(maniGraphUpdate* u, uint32_t node, uint32_t slot, const maniClip* clip,
                   double from, double to);

// Whole loops of a stretch (from to to, either way): listed while the
// buffer lasts, counted beyond it (at most 2^32 loops).
void maniGraphEmitLoops(maniGraphUpdate* u, uint32_t node, uint32_t slot, const maniClip* clip,
                        double from, double to, double loops);

// An inertialize node's request of seconds (none for MANI_GRAPH_NO_NODE
// or seconds not at least 0): the least of an update's. The node's block
// fits the bytes as they are (maniGraphNodeBlock).
void maniGraphRequest(const maniGraphUpdate* u, uint32_t node, float seconds);

// A node's move and an event or marker name of its clip (or model) as
// the update gives them: reflected and renamed through the bound mirror
// map when the node is under an odd number of mirror nodes, else as
// they are.
maniRootMove maniGraphNodeMove(const maniGraphUpdate* u, uint32_t node, maniRootMove move);
uint64_t maniGraphNodeName(const maniGraphUpdate* u, uint32_t node, uint64_t hash);

// What a node searches by: its channels (a database's or a model's), its
// up axis, and its features' offsets, then their scales (binary32, n
// each).
typedef struct maniGraphSearched
{
    const void* owner;
    maniGraphChannelFn* channel;
    uint32_t channelCount;
    maniMatchAxis up;
    const uint8_t* normalization;
    uint32_t n;
} maniGraphSearched;

// A node's query parameters, named by the data words from at, normalized
// into the features of the trajectory and float channels; one past the
// count leaves its features. Beneath an odd number of mirror nodes a path
// is mirrored, so that the node looks for the one that the mirror makes
// the path asked for.
void maniGraphNodeQuery(const maniGraphUpdate* u, uint32_t node, uint32_t at,
                        const maniGraphSearched* by, float* out);

#endif // MAUL_ANIM_SRC_GRAPH_EMIT_H
