// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Updating a graph instance: weights shared down from the
// output in reverse node order, then every clip node's
// (graph_clip_step.c) and motion matching node's playhead moved in node
// order, its events listed and its root motion blended.

#include "bytes.h"
#include "fpenv.h"
#include "graph_clip_step.h"
#include "graph_emit.h"
#include "graph_file.h"
#include "graph_inertia.h"
#include "graph_instance.h"
#include "graph_lasting.h"
#include "graph_learned_step.h"
#include "graph_lock.h"
#include "graph_machine.h"
#include "graph_machine_listen.h"
#include "graph_machine_step.h"
#include "graph_match_step.h"
#include "graph_shot.h"
#include "graph_shot_step.h"
#include "graph_space.h"
#include "graph_spring.h"
#include "graph_turn.h"
#include "invariant.h"
#include "root_motion.h"

#include "maul-anim/base.h"
#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"
#include "maul-anim/rootmotion.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef maniGraphUpdate Update;

static maniGraphNodeState* Node(const Update* u, uint32_t p)
{
    MANI_ASSERT(p < u->graph->nodeCount);
    return &u->instance->cells[u->graph->parameterCount + p].node;
}

static const uint8_t* Record(const Update* u, uint32_t p)
{
    return u->graph->nodes + (size_t)p * MANI_GRAPH_NODE_SIZE;
}

static uint32_t Word(const Update* u, uint32_t at)
{
    return maniGraphUpdateWord(u, at);
}

// A node's input k: the opener checked that every input comes before its
// reader, so the weights flow down in one pass from the last node. The
// bytes stay in the caller's hands, so an input past the node's inputs
// (maniGraphInputCount) or past the nodes is MANI_GRAPH_NO_NODE, which
// takes no share.
static uint32_t InputOf(const Update* u, const uint8_t* record, uint32_t k)
{
    if (k >= maniGraphInputCount(u->graph, record))
    {
        return MANI_GRAPH_NO_NODE;
    }
    uint32_t input = maniLoadU32(u->graph->inputs + 4 * (size_t)(maniLoadU32(record + 4) + k));
    return input < u->graph->nodeCount ? input : MANI_GRAPH_NO_NODE;
}

static float Scalar(const Update* u, uint32_t at)
{
    return maniGraphUpdateScalar(u, at);
}

// What a parent hands an input: shares of its weights, its time factor,
// and its seek when the input has none yet.
typedef struct Share
{
    float weight;
    float rootWeight;
    float factor;
    float seekTo;
    uint32_t flags;
    uint32_t inertia;
} Share;

static float Finite(float value)
{
    return isfinite(value) ? value : 0.0f;
}

// The one place a node takes its weights, time factor and seek. Parents that
// differ in the factor have a say in it by the weight they give, so one that
// is not heard has none, and the speed does not jump as weights change; equal
// factors stay as they are, bit for bit. The inertialize node that eases the
// node's transitions is that of the parent that gives the most weight. The opener
// lets no share be other than finite; one that is not (the bytes changed
// since the open) is 0, so every playhead stays finite.
static void Give(const Update* u, uint32_t input, Share share)
{
    if (input == MANI_GRAPH_NO_NODE)
    {
        return;
    }
    maniGraphNodeState* s = Node(u, input);
    float before = s->weight;
    float weight = Finite(before + share.weight);
    s->weight = weight > 0.0f ? weight : 0.0f;
    s->rootWeight = Finite(s->rootWeight + share.rootWeight);
    if ((s->flags & MANI_GRAPH_REACHED) == 0)
    {
        s->factor = Finite(share.factor);
        s->seekTo = Finite(share.seekTo);
        s->flags = MANI_GRAPH_REACHED | (share.flags & (MANI_GRAPH_SEEKING | MANI_GRAPH_PHASE));
    }
    else if (share.factor != s->factor && weight > before)
    {
        float part = before > 0.0f ? share.weight / weight : 1.0f;
        s->factor = Finite(s->factor * (1.0f - part) + share.factor * part);
    }
    // More than all before it together: of two parents the heavier, and never
    // one without weight, which has none to give.
    if (share.weight > before)
    {
        s->inertia = share.inertia;
    }
}

// Whether a parent reached a node this update.
MANI_NODISCARD static bool Reached(const maniGraphNodeState* s)
{
    return (s->flags & MANI_GRAPH_REACHED) != 0;
}

static Share Pass(const maniGraphNodeState* s, float part, float rootPart)
{
    return (Share){s->weight * part, s->rootWeight * rootPart, s->factor, s->seekTo, s->flags,
                   s->inertia};
}

static void ShareBlend(const Update* u, const uint8_t* record, const maniGraphNodeState* s)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t n = maniGraphInputCount(u->graph, record);
    bool direct = Word(u, d) != 0;
    float total = 0.0f;
    for (uint32_t k = 0; k < n; ++k)
    {
        float v = Scalar(u, d + 1 + 2 * k);
        total += v > 0.0f ? v : 0.0f;
    }
    float scale = direct ? 1.0f : 1.0f / (total > MANI_GRAPH_EVENT_THRESHOLD ? total : 1e-5f);
    for (uint32_t k = 0; k < n; ++k)
    {
        float v = Scalar(u, d + 1 + 2 * k);
        v = v > 0.0f ? v : 0.0f;
        v = direct && v > 1.0f ? 1.0f : v;
        Give(u, InputOf(u, record, k), Pass(s, v * scale, v * scale));
    }
}

static void ShareMask(const Update* u, const uint8_t* record, const maniGraphNodeState* s)
{
    uint32_t bones = u->graph->skeletonBoneCount;
    const uint8_t* weights = maniGraphMaskWeights(u->graph, Word(u, maniLoadU32(record + 12)));
    if (weights == NULL)
    {
        // A mask past the count (the bytes changed since the open): the
        // whole body inside.
        Give(u, InputOf(u, record, 0), Pass(s, 1.0f, 1.0f));
        return;
    }
    float inside = 0.0f;
    float outside = 0.0f;
    for (uint32_t b = 0; b < bones; ++b)
    {
        float m = 0.0f;
        memcpy(&m, weights + 4 * (size_t)b, sizeof m);
        inside = m > inside ? m : inside;
        outside = 1.0f - m > outside ? 1.0f - m : outside;
    }
    float root = 0.0f;
    uint32_t bone = u->binding->rootMotionBone;
    if (bone < bones)
    {
        memcpy(&root, weights + 4 * (size_t)bone, sizeof root);
    }
    Give(u, InputOf(u, record, 0), Pass(s, inside, root));
    Give(u, InputOf(u, record, 1), Pass(s, outside, 1.0f - root));
}

static void ShareAdditive(const Update* u, const uint8_t* record, const maniGraphNodeState* s)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t n = maniGraphInputCount(u->graph, record);
    Give(u, InputOf(u, record, 0), Pass(s, 1.0f, 1.0f));
    for (uint32_t k = 1; k < n; ++k)
    {
        float v = Scalar(u, d + 2 * (k - 1));
        v = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
        Give(u, InputOf(u, record, k), Pass(s, v, 0.0f));
    }
}

// A blend space's weights, shared as a normalized blend shares them.
static void ShareSpace(const Update* u, const uint8_t* record, const maniGraphNodeState* s)
{
    uint32_t n = maniGraphInputCount(u->graph, record);
    n = n < MANI_MAX_GRAPH_SPACE_POINTS ? n : MANI_MAX_GRAPH_SPACE_POINTS;
    float weights[MANI_MAX_GRAPH_SPACE_POINTS];
    maniGraphSpaceWeights(u->graph, u->instance->cells, maniLoadU16(record),
                          maniLoadU32(record + 12), n, weights);
    for (uint32_t k = 0; k < n; ++k)
    {
        Give(u, InputOf(u, record, k), Pass(s, weights[k], weights[k]));
    }
}

// A machine a parent reached stepped by its own time, then its states
// shared by their weights; a state it entered at weight 0 this step by a
// restart or a match reached even so, seeking 0 or the leading clip's
// phase, so its playheads start over or match. A seek above the machine
// starts it over too. One whose block does not fit the bytes as they are
// now (maniGraphNodeBlock) keeps no state and shares nothing.
static void ShareMachine(const Update* u, const uint8_t* record, uint32_t p, maniGraphNodeState* s)
{
    // The states the record gives, as maniGraphNodeBlock sized the block.
    maniGraphMachine m = {u->graph, maniLoadU32(record + 12), maniLoadU32(record + 8)};
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    if (block == NULL)
    {
        return;
    }
    if ((s->flags & MANI_GRAPH_SEEKING) != 0)
    {
        maniGraphResetMachine(&m, block);
    }
    maniGraphEntered entered;
    maniGraphStepMachine(&m, u->instance->cells, block, fabs(u->delta * (double)s->factor),
                         &entered);
    maniGraphRequest(u, s->inertia, entered.inertia);
    MANI_ASSERT(entered.count <= MANI_MAX_GRAPH_CHAIN);
    for (uint32_t k = 0; k < m.states; ++k)
    {
        float weight = maniGraphMachineWeight(block, k);
        Share share = Pass(s, weight, weight);
        uint32_t entry = maniGraphEntryKeep;
        for (uint32_t e = 0; e < entered.count; ++e)
        {
            entry = entered.states[e] == k ? entered.entries[e] : entry;
        }
        bool restart = entry != maniGraphEntryKeep;
        bool match = entry == maniGraphEntryMatch;
        double position = maniGraphBlockDouble(block, maniGraphBlockPosition);
        share.flags &= restart ? ~MANI_GRAPH_PHASE : ~0u;
        share.flags |= restart ? MANI_GRAPH_SEEKING : 0u;
        share.flags |= match ? MANI_GRAPH_PHASE : 0u;
        share.seekTo = restart ? (match ? (float)position : 0.0f) : share.seekTo;
        if (weight > 0.0f || restart)
        {
            Give(u, InputOf(u, record, k), share);
        }
    }
}

// A one-shot a parent reached stepped by its own time, then its base and
// shot shared as a mask of the shot's weight times the mask's per-bone
// weights (1 without one, or for one past the masks) shares them; a shot
// fire restarted reached even at weight 0, seeking 0. A seek above it
// stops the shot. One whose block does not fit shares nothing.
static void ShareShot(const Update* u, const uint8_t* record, uint32_t p,
                      const maniGraphNodeState* s)
{
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    if (block == NULL)
    {
        return;
    }
    maniGraphShot shot = {u->graph, maniLoadU32(record + 12), 0};
    if ((s->flags & MANI_GRAPH_SEEKING) != 0)
    {
        maniGraphResetShot(block);
    }
    bool restart =
        maniGraphStepShot(&shot, u->instance->cells, block, fabs(u->delta * (double)s->factor));
    float w = 0.0f;
    memcpy(&w, &block[maniGraphShotWeight], sizeof w);
    float most = 1.0f;
    float least = 1.0f;
    float root = 1.0f;
    const uint8_t* weights =
        maniGraphMaskWeights(u->graph, maniGraphShotWord(&shot, maniGraphShotMask));
    if (weights != NULL)
    {
        uint32_t bones = u->graph->skeletonBoneCount;
        most = 0.0f;
        for (uint32_t b = 0; b < bones; ++b)
        {
            float m = 0.0f;
            memcpy(&m, weights + 4 * (size_t)b, sizeof m);
            most = m > most ? m : most;
            least = m < least ? m : least;
            root = b == u->binding->rootMotionBone ? m : root;
        }
    }
    Give(u, InputOf(u, record, 0), Pass(s, 1.0f - w * least, 1.0f - w * root));
    if (w > 0.0f || restart)
    {
        Share share = Pass(s, w * most, w * root);
        share.flags =
            restart ? (share.flags | MANI_GRAPH_SEEKING) & ~MANI_GRAPH_PHASE : share.flags;
        share.seekTo = restart ? 0.0f : share.seekTo;
        Give(u, InputOf(u, record, 1), share);
    }
}

// An inertialize node: its count and step for the evaluation, its clock
// advanced, its trigger read; its input reached as it was, with this node
// the nearest above. A seek above clears it, and so does an update that
// gives it no weight, reached or not: no evaluation visits it then, and a
// request, an easing under way or an output kept from before would show
// when it is weighed again, however long after. Such a node takes its
// trigger and asks nothing, and is no node above its input. One whose block
// does not fit only passes its input on.
static void ShareInertia(const Update* u, const uint8_t* record, const maniGraphNodeState* s,
                         uint32_t p)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    bool weighed = Reached(s) && s->weight > 0.0f;
    bool holds = block != NULL && (block[maniGraphInertiaFlags] != 0 ||
                                   maniGraphInertiaGet(block, maniGraphInertiaPending) < HUGE_VALF);
    if (block != NULL && (weighed ? (s->flags & MANI_GRAPH_SEEKING) != 0 : holds))
    {
        maniGraphInertia node = maniGraphInertiaOf(u->graph, d);
        maniGraphResetInertia(block, &node);
    }
    if (!Reached(s))
    {
        return;
    }
    Share share = Pass(s, 1.0f, 1.0f);
    bool asked = block != NULL && maniGraphTakeTrigger(u->graph, u->instance->cells, Word(u, d));
    if (block != NULL)
    {
        share.inertia = weighed ? p : MANI_GRAPH_NO_NODE;
    }
    if (block != NULL && weighed)
    {
        float step = maniGraphSeconds(fabs(u->delta * (double)s->factor));
        block[maniGraphInertiaSerial] += 1u;
        maniGraphInertiaSet(block, maniGraphInertiaStep, step);
        double elapsed = (double)maniGraphInertiaGet(block, maniGraphInertiaElapsed) + (double)step;
        maniGraphInertiaSet(block, maniGraphInertiaElapsed, maniGraphSeconds(elapsed));
        if (asked)
        {
            maniGraphRequest(u, p, Scalar(u, d + maniGraphInertiaDurationScalar));
        }
    }
    Give(u, InputOf(u, record, 0), share);
}

// The input a select's parameter chooses, clamped to its inputs; 0 for a
// parameter past the count or a select without inputs (the bytes
// changed since the open).
static uint32_t Chosen(const Update* u, const uint8_t* record)
{
    uint32_t parameter = Word(u, maniLoadU32(record + 12));
    uint32_t n = maniGraphInputCount(u->graph, record);
    const maniGraphValue* v = maniGraphParameterValue(u->graph, u->instance->cells, parameter);
    if (v == NULL || n == 0)
    {
        return 0;
    }
    const uint8_t* entry = u->graph->parameters + (size_t)parameter * MANI_GRAPH_PARAMETER_SIZE;
    int64_t i = maniLoadU32(entry) == maniGraphParameterInt ? (int64_t)v->i : (int64_t)v->b;
    return i < 0 ? 0u : (i >= (int64_t)n ? n - 1 : (uint32_t)i);
}

static void ShareOne(const Update* u, const uint8_t* record, maniGraphNodeState* s)
{
    uint32_t kind = maniLoadU16(record);
    uint32_t d = maniLoadU32(record + 12);
    Share share = Pass(s, 1.0f, 1.0f);
    if (kind == maniGraphNodeSelect)
    {
        s->word = Chosen(u, record);
        Give(u, InputOf(u, record, s->word), share);
        return;
    }
    if (kind == maniGraphNodeTimeScale)
    {
        share.factor *= Scalar(u, d);
    }
    else if (kind == maniGraphNodeSeek)
    {
        if (maniGraphTakeTrigger(u->graph, u->instance->cells, Word(u, d)))
        {
            share.flags = (share.flags | MANI_GRAPH_SEEKING) & ~MANI_GRAPH_PHASE;
            share.seekTo = Scalar(u, d + 1);
        }
    }
    Give(u, InputOf(u, record, 0), share);
}

// Whether a reset trigger fired; a fired one is cleared.
MANI_NODISCARD static bool Consumed(const Update* u, uint32_t reset)
{
    return maniGraphTakeTrigger(u->graph, u->instance->cells, reset);
}

// A spring node a parent reached: the time it moves by kept for its
// evaluation, its motion dropped by a seek above it or its reset trigger;
// its input reached as it was. One whose block does not fit only passes
// its input on.
static void ShareSpring(const Update* u, const uint8_t* record, uint32_t p, maniGraphNodeState* s)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    if (block == NULL)
    {
        ShareOne(u, record, s);
        return;
    }
    if (Consumed(u, Word(u, d + maniGraphSpringReset)) || (s->flags & MANI_GRAPH_SEEKING) != 0)
    {
        maniGraphResetSpring(u->graph, d, block);
    }
    maniGraphSpringAdd(block, fabs(u->delta * (double)s->factor));
    ShareOne(u, record, s);
}

// A turn limit node: not reached, what it holds dropped (each bone takes
// its input as it is when next evaluated); reached, the time it moves by kept
// for its evaluation, its hold dropped by a seek above it or its reset
// trigger; its input reached as it was. One whose block does not fit only
// passes its input on.
static void ShareTurn(const Update* u, const uint8_t* record, uint32_t p, maniGraphNodeState* s)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    if (block == NULL)
    {
        if (Reached(s))
        {
            ShareOne(u, record, s);
        }
        return;
    }
    if (!Reached(s))
    {
        maniGraphResetTurn(block, u->graph->skeletonBoneCount);
        return;
    }
    if (Consumed(u, Word(u, d + maniGraphTurnReset)) || (s->flags & MANI_GRAPH_SEEKING) != 0)
    {
        maniGraphResetTurn(block, u->graph->skeletonBoneCount);
    }
    maniGraphTurnAdd(block, fabs(u->delta * (double)s->factor));
    ShareOne(u, record, s);
}

// A foot lock node: not reached, its holds dropped; reached, the time it
// moves by kept for its evaluation, its holds dropped by a seek above it
// or its reset trigger; its input reached as it was. One whose block
// does not fit only passes its input on.
static void ShareLock(const Update* u, const uint8_t* record, uint32_t p, maniGraphNodeState* s)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    if (block == NULL)
    {
        if (Reached(s))
        {
            ShareOne(u, record, s);
        }
        return;
    }
    if (!Reached(s))
    {
        maniGraphResetLock(block);
        return;
    }
    if (Consumed(u, Word(u, d + maniGraphLockReset)) || (s->flags & MANI_GRAPH_SEEKING) != 0)
    {
        maniGraphResetLock(block);
    }
    maniGraphLockAdd(block, fabs(u->delta * (double)s->factor));
    ShareOne(u, record, s);
}

// Whether a node that no parent reached keeps something to clear then; the
// rest hand nothing down, so nothing beneath them is reached by them.
MANI_NODISCARD static bool Clears(uint32_t kind)
{
    return kind == maniGraphNodeInertialize || kind == maniGraphNodeTurnLimit ||
           kind == maniGraphNodeFootLock;
}

// Weights from the output down: each node, last first, shares its own.
static void Weigh(const Update* u)
{
    uint32_t n = u->graph->nodeCount;
    MANI_ASSERT(n >= 1);
    for (uint32_t p = 0; p < n; ++p)
    {
        maniGraphNodeState* s = Node(u, p);
        s->weight = 0.0f;
        s->rootWeight = 0.0f;
        s->factor = 0.0f;
        s->flags = 0;
        s->seekTo = 0.0f;
        s->inertia = MANI_GRAPH_NO_NODE;
    }
    maniGraphNodeState* output = Node(u, n - 1);
    output->weight = 1.0f;
    output->rootWeight = 1.0f;
    output->factor = 1.0f;
    output->flags = MANI_GRAPH_REACHED;
    for (uint32_t p = n; p-- > 0;)
    {
        const uint8_t* record = Record(u, p);
        maniGraphNodeState* s = Node(u, p);
        uint32_t kind = maniLoadU16(record);
        if (!Reached(s) && !Clears(kind))
        {
            continue;
        }
        if (kind == maniGraphNodeBlend)
        {
            ShareBlend(u, record, s);
        }
        else if (kind == maniGraphNodeMask)
        {
            ShareMask(u, record, s);
        }
        else if (kind == maniGraphNodeAdditive)
        {
            ShareAdditive(u, record, s);
        }
        else if (kind == maniGraphNodeBlendSpace1D || kind == maniGraphNodeBlendSpaceTriangles ||
                 kind == maniGraphNodeBlendSpaceBands)
        {
            ShareSpace(u, record, s);
        }
        else if (kind == maniGraphNodeMachine)
        {
            ShareMachine(u, record, p, s);
        }
        else if (kind == maniGraphNodeOneShot)
        {
            ShareShot(u, record, p, s);
        }
        else if (kind == maniGraphNodeInertialize)
        {
            ShareInertia(u, record, s, p);
        }
        else if (kind == maniGraphNodeSpring)
        {
            ShareSpring(u, record, p, s);
        }
        else if (kind == maniGraphNodeTurnLimit)
        {
            ShareTurn(u, record, p, s);
        }
        else if (kind == maniGraphNodeFootLock)
        {
            ShareLock(u, record, p, s);
        }
        else if (kind != maniGraphNodeClip && kind != maniGraphNodeMatch &&
                 kind != maniGraphNodeLearned && kind != maniGraphNodePose)
        {
            ShareOne(u, record, s);
        }
    }
}

static MANI_NOINLINE maniResult UpdateGraphWork(maniGraphInstance* instance, float delta,
                                                maniGraphEvent* events, uint32_t capacity,
                                                uint32_t* eventCountOut,
                                                maniRootMove* rootMotionOut)
{
    if (instance == NULL || instance->stamp != MANI_GRAPH_INSTANCE_STAMP || !isfinite(delta) ||
        (events == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    const maniGraphBinding* binding = instance->binding;
    Update u = {.instance = instance,
                .graph = &binding->graph,
                .binding = binding,
                .delta = (double)delta,
                .events = events,
                .capacity = capacity};
    Weigh(&u);
    maniGraphLead(&u);
    for (uint32_t p = 0; p < u.graph->nodeCount; ++p)
    {
        const uint8_t* record = Record(&u, p);
        if (maniLoadU16(record) == maniGraphNodeClip)
        {
            maniGraphAdvanceClip(&u, p);
        }
        else if (maniLoadU16(record) == maniGraphNodeMatch)
        {
            maniGraphAdvanceMatch(&u, p);
        }
        else if (maniLoadU16(record) == maniGraphNodeLearned)
        {
            maniGraphAdvanceLearned(&u, p);
        }
    }
    maniGraphListen(instance);
    if (eventCountOut != NULL)
    {
        *eventCountOut = u.count < UINT32_MAX ? (uint32_t)u.count : UINT32_MAX;
    }
    if (rootMotionOut != NULL)
    {
        *rootMotionOut = maniRootMotionSumResult(&u.root);
    }
    return u.failed != 0 ? mani_errorFormat : mani_success;
}

static MANI_NOINLINE maniResult LastingEventsWork(const maniGraphInstance* instance,
                                                  maniGraphEvent* events, uint32_t capacity,
                                                  uint32_t* countOut)
{
    if (instance == NULL || instance->stamp != MANI_GRAPH_INSTANCE_STAMP || countOut == NULL ||
        (events == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    const maniGraphBinding* binding = instance->binding;
    // An update that lists and moves nothing.
    Update u = {.instance = (maniGraphInstance*)instance,
                .graph = &binding->graph,
                .binding = binding,
                .events = events,
                .capacity = capacity};
    for (uint32_t p = 0; p < u.graph->nodeCount; ++p)
    {
        uint32_t kind = maniLoadU16(Record(&u, p));
        maniClip clip;
        maniGraphSpot spot;
        if ((kind == maniGraphNodeClip && maniGraphClipSpot(&u, p, &clip, &spot)) ||
            (kind == maniGraphNodeMatch && maniGraphMatchSpot(&u, p, &clip, &spot)))
        {
            maniGraphLastingNow(&u, p, &spot);
        }
    }
    *countOut = (uint32_t)u.count;
    return mani_success;
}

maniResult maniGraphInstance_GetLastingEvents(const maniGraphInstance* instance,
                                              maniGraphEvent* eventsOut, uint32_t capacity,
                                              uint32_t* countOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = LastingEventsWork(instance, eventsOut, capacity, countOut);
    maniFloatEnvLeave(env);
    return result;
}

maniResult maniGraphInstance_Update(maniGraphInstance* instance, float delta,
                                    maniGraphEvent* eventsOut, uint32_t capacity,
                                    uint32_t* eventCountOut, maniRootMove* rootMotionOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result =
        UpdateGraphWork(instance, delta, eventsOut, capacity, eventCountOut, rootMotionOut);
    maniFloatEnvLeave(env);
    return result;
}
