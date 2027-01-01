// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Evaluating a graph instance: each weighed node in order
// writes its slot's pose from its inputs' slots, through a scratch of a
// pose per slot, made again on every evaluation.

#include "blend_groups.h"
#include "bytes.h"
#include "clip_view.h"
#include "fpenv.h"
#include "graph_evaluate_ik.h"
#include "graph_evaluation.h"
#include "graph_file.h"
#include "graph_inertia_apply.h"
#include "graph_instance.h"
#include "graph_learned.h"
#include "graph_machine.h"
#include "graph_match.h"
#include "graph_shot.h"
#include "graph_space.h"
#include "graph_spring.h"
#include "graph_subset.h"
#include "graph_turn.h"
#include "invariant.h"
#include "learned_eval.h"
#include "pose_memory.h"
#include "spring_state.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/blend.h"
#include "maul-anim/bodyik.h"
#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/ik.h"
#include "maul-anim/mirror.h"
#include "maul-anim/pose.h"
#include "maul-anim/retarget.h"
#include "maul-anim/rootmotion.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static size_t Round(size_t size)
{
    return (size + MANI_GRAPH_SCRATCH_ALIGNMENT - 1) / MANI_GRAPH_SCRATCH_ALIGNMENT *
           MANI_GRAPH_SCRATCH_ALIGNMENT;
}

static maniGraphEvalParts PartsOf(const maniGraphBinding* binding, size_t poseSize)
{
    maniGraphEvalParts parts;
    parts.layersAt = 0;
    parts.weightsAt = parts.layersAt + Round((size_t)binding->maxInputs * sizeof(maniBlendLayer));
    parts.posesAt =
        parts.weightsAt + Round(2 * (size_t)binding->graph.skeletonBoneCount * sizeof(float));
    parts.poseSize = poseSize;
    parts.size = parts.posesAt + (size_t)binding->graph.slotCount * parts.poseSize;
    parts.retargetAt = parts.size;
    if (binding->sourcePoseSize > 0)
    {
        parts.size = parts.retargetAt + 2 * binding->sourcePoseSize + parts.poseSize +
                     binding->retargetScratchSize;
    }
    return parts;
}

size_t maniGraphBinding_GetScratchSize(const maniGraphBinding* binding)
{
    if (binding == NULL || binding->stamp != MANI_GRAPH_BINDING_STAMP)
    {
        return 0;
    }
    return PartsOf(binding, maniSkeleton_GetPoseSize(binding->skeleton)).size;
}

static maniPose* ScratchSlot(const maniGraphEvaluation* e, uint32_t slot)
{
    void* memory = e->scratch + e->parts.posesAt + (size_t)slot * e->parts.poseSize;
    return memory;
}

// Where a node that composes model matrices works on its output out: out
// itself, or for the caller's pose the slot the scratch still has for it,
// whose locals the node then copies to out.
static maniPose* Composed(const maniGraphEvaluation* e, maniPose* out)
{
    return out != e->output
               ? out
               : maniPoseMakeHeader(e->binding->skeleton, ScratchSlot(e, e->outputSlot));
}

// Out of line: inlined at each of its uses it weighs more than the calls
// of a frame take.
MANI_NOINLINE maniPose* maniGraphEvalSlot(const maniGraphEvaluation* e, uint32_t slot)
{
    slot = maniGraphBoundSlot(slot, e->graph->slotCount);
    if (e->output != NULL && slot == e->outputSlot)
    {
        return e->output;
    }
    return ScratchSlot(e, slot);
}

// The slots' poses' headers, made on every evaluation: the scratch is
// the caller's memory, and what an earlier evaluation left in it may
// since have been written over. A node writes its slot's bones before
// any node reads them.
static void Prepare(maniGraphEvaluation* e)
{
    for (uint32_t slot = 0; slot < e->graph->slotCount; ++slot)
    {
        (void)maniPoseMakeHeader(e->binding->skeleton, maniGraphEvalSlot(e, slot));
    }
}

static void Blend(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out,
                  bool difference)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t n = maniGraphEvalInputCount(e, record);
    bool direct = maniGraphEvalWord(e, d) != 0;
    float total = 0.0f;
    for (uint32_t k = 0; k < n; ++k)
    {
        float v = maniGraphEvalScalar(e, d + 1 + 2 * k);
        total += v > 0.0f ? v : 0.0f;
    }
    float scale = direct || total < MANI_BLEND_THRESHOLD ? 1.0f : 1.0f / total;
    uint32_t count = 0;
    for (uint32_t k = 0; k < n; ++k)
    {
        float v = maniGraphEvalScalar(e, d + 1 + 2 * k) * scale;
        v = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
        const maniPose* input = maniGraphEvalInput(e, record, k);
        if (v > 0.0f && input != NULL)
        {
            e->layers[count++] = (maniBlendLayer){input, v, NULL};
        }
    }
    if (count == 0 || maniBlendPosesIn(e->binding->skeleton, e->layers, count, MANI_BLEND_THRESHOLD,
                                       out, e->groups) != mani_success)
    {
        maniGraphEvalNeutral(e, out, difference);
    }
}

// A blend space: its inputs at their weights, blended.
static void Space(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out,
                  bool difference)
{
    uint32_t n = maniGraphEvalInputCount(e, record);
    n = n < MANI_MAX_GRAPH_SPACE_POINTS ? n : MANI_MAX_GRAPH_SPACE_POINTS;
    float weights[MANI_MAX_GRAPH_SPACE_POINTS];
    maniGraphSpaceWeights(e->graph, e->instance->cells, maniLoadU16(record),
                          maniLoadU32(record + 12), n, weights);
    uint32_t count = 0;
    for (uint32_t k = 0; k < n; ++k)
    {
        const maniPose* input = maniGraphEvalInput(e, record, k);
        if (weights[k] > 0.0f && input != NULL)
        {
            e->layers[count++] = (maniBlendLayer){input, weights[k], NULL};
        }
    }
    if (count == 0 || maniBlendPosesIn(e->binding->skeleton, e->layers, count, MANI_BLEND_THRESHOLD,
                                       out, e->groups) != mani_success)
    {
        maniGraphEvalNeutral(e, out, difference);
    }
}

// A state machine: its states of weight above 0, blended by its weights
// (a state past its inputs, or past the layers the scratch holds, has
// none); the neutral pose without a block that fits.
static void Machine(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record, maniPose* out,
                    bool difference)
{
    maniGraphMachine m = {e->graph, maniLoadU32(record + 12), maniLoadU32(record + 8)};
    const uint32_t* block = maniGraphNodeBlockRead(e->instance, p);
    uint32_t n = maniGraphEvalInputCount(e, record);
    n = block != NULL && m.states < n ? m.states : (block != NULL ? n : 0u);
    uint32_t count = 0;
    for (uint32_t k = 0; k < n; ++k)
    {
        float weight = maniGraphMachineWeight(block, k);
        const maniPose* input = maniGraphEvalInput(e, record, k);
        if (weight > 0.0f && input != NULL)
        {
            e->layers[count++] = (maniBlendLayer){input, weight, NULL};
        }
    }
    if (count == 0 || maniBlendPosesIn(e->binding->skeleton, e->layers, count, MANI_BLEND_THRESHOLD,
                                       out, e->groups) != mani_success)
    {
        maniGraphEvalNeutral(e, out, difference);
    }
}

static void Mask(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out,
                 bool difference)
{
    uint32_t bones = e->graph->skeletonBoneCount;
    // A mask past the count (maniGraphMaskWeights): the whole body inside.
    const uint8_t* weights =
        maniGraphMaskWeights(e->graph, maniGraphEvalWord(e, maniLoadU32(record + 12)));
    for (uint32_t b = 0; b < bones; ++b)
    {
        float m = 1.0f;
        if (weights != NULL)
        {
            memcpy(&m, weights + 4 * (size_t)b, sizeof m);
        }
        e->inside[b] = m;
        e->outside[b] = 1.0f - m;
    }
    uint32_t count = 0;
    const maniPose* inside = maniGraphEvalInput(e, record, 0);
    const maniPose* outside = maniGraphEvalInput(e, record, 1);
    if (inside != NULL)
    {
        e->layers[count++] = (maniBlendLayer){inside, 1.0f, e->inside};
    }
    if (outside != NULL)
    {
        e->layers[count++] = (maniBlendLayer){outside, 1.0f, e->outside};
    }
    if (count == 0 || maniBlendPosesIn(e->binding->skeleton, e->layers, count, MANI_BLEND_THRESHOLD,
                                       out, e->groups) != mani_success)
    {
        maniGraphEvalNeutral(e, out, difference);
    }
}

// A one-shot: per bone the shot at its weight times the mask's (1
// without one, or for one past the masks), the base at the rest, as a
// mask node of those weights; the shot at 0 without a block that fits.
static void Shot(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record, maniPose* out,
                 bool difference)
{
    maniGraphShot shot = {e->graph, maniLoadU32(record + 12), 0};
    const uint32_t* block = maniGraphNodeBlockRead(e->instance, p);
    float w = 0.0f;
    if (block != NULL)
    {
        memcpy(&w, &block[maniGraphShotWeight], sizeof w);
    }
    uint32_t bones = e->graph->skeletonBoneCount;
    const uint8_t* weights =
        maniGraphMaskWeights(e->graph, maniGraphShotWord(&shot, maniGraphShotMask));
    for (uint32_t b = 0; b < bones; ++b)
    {
        float m = 1.0f;
        if (weights != NULL)
        {
            memcpy(&m, weights + 4 * (size_t)b, sizeof m);
        }
        e->inside[b] = w * m;
        e->outside[b] = 1.0f - w * m;
    }
    uint32_t count = 0;
    const maniPose* base = maniGraphEvalInput(e, record, 0);
    const maniPose* played = maniGraphEvalInput(e, record, 1);
    if (played != NULL && w > 0.0f)
    {
        e->layers[count++] = (maniBlendLayer){played, 1.0f, e->inside};
    }
    if (base != NULL)
    {
        e->layers[count++] = (maniBlendLayer){base, 1.0f, e->outside};
    }
    if (count == 0 || maniBlendPosesIn(e->binding->skeleton, e->layers, count, MANI_BLEND_THRESHOLD,
                                       out, e->groups) != mani_success)
    {
        maniGraphEvalNeutral(e, out, difference);
    }
}

// An inertialize node: its input eased by its block, which keeps the
// output; its input as it is without a block that fits.
static void Inertia(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record, maniPose* out,
                    bool difference)
{
    uint32_t data = maniLoadU32(record + 12);
    uint32_t* block = maniGraphNodeBlock(e->instance, p);
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    if (input == NULL)
    {
        maniGraphEvalNeutral(e, out, difference);
        return;
    }
    if (block == NULL)
    {
        maniPoseCopy(out, input);
        return;
    }
    maniGraphInertia node = maniGraphInertiaOf(e->graph, data);
    if (e->plan != NULL)
    {
        node.list = maniGraphSubsetList(e->plan);
        node.listed = e->plan->count;
    }
    maniGraphInertiaEvaluate(block, &node, input, out);
}

static void Additive(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t n = maniGraphEvalInputCount(e, record);
    const maniPose* base = maniGraphEvalInput(e, record, 0);
    if (base == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    maniPoseCopy(out, base);
    uint32_t count = 0;
    for (uint32_t k = 1; k < n; ++k)
    {
        float v = maniGraphEvalScalar(e, d + 2 * (k - 1));
        v = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
        const maniPose* layer = maniGraphEvalInput(e, record, k);
        if (v > 0.0f && layer != NULL)
        {
            e->layers[count++] = (maniBlendLayer){layer, v, NULL};
        }
    }
    (void)maniAddPosesIn(e->binding->skeleton, out, e->layers, count, e->groups);
}

// A mapped clip's pose: sampled into a pose of the map's source and
// carried; an additive clip's difference added to the source's rest,
// carried, and taken from the source's rest carried. The room's poses'
// headers are made on every call, as the slots' are; each pose's bones
// are written before they are read. A source whose view no longer checks
// gives the rest.
static void SampleMapped(const maniGraphEvaluation* e, const maniGraphBoundMapPair* pair,
                         maniClipCursor* c, const maniClip* clip, float time, maniPose* out)
{
    if (!maniSkeletonValid(pair->source))
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    uint8_t* at = e->scratch + e->parts.retargetAt;
    size_t sourceSize = e->binding->sourcePoseSize;
    const maniSkeleton* skeleton = e->binding->skeleton;
    maniPose* poses[3] = {maniPoseMakeHeader(pair->source, at),
                          maniPoseMakeHeader(pair->source, at + sourceSize),
                          maniPoseMakeHeader(skeleton, at + 2 * sourceSize)};
    void* scratch = at + 2 * sourceSize + e->parts.poseSize;
    size_t size = e->binding->retargetScratchSize;
    (void)maniSampleClipCursorEntered(c, clip, pair->source, time, poses[0]);
    if (!maniPose_IsDifference(poses[0]))
    {
        (void)maniRetargetMap_RetargetPose(pair->map, pair->source, poses[0], skeleton, out,
                                           scratch, size);
        return;
    }
    maniBlendLayer layer = {poses[0], 1.0f, NULL};
    (void)maniPose_SetRest(poses[1], pair->source);
    (void)maniPose_AddLayers(poses[1], pair->source, &layer, 1);
    (void)maniRetargetMap_RetargetPose(pair->map, pair->source, poses[1], skeleton, out, scratch,
                                       size);
    (void)maniPose_SetRest(poses[1], pair->source);
    (void)maniRetargetMap_RetargetPose(pair->map, pair->source, poses[1], skeleton, poses[2],
                                       scratch, size);
    (void)maniSkeleton_ComputePoseDifference(skeleton, out, poses[2], out);
}

// A clip at a time: through its cursor, or for a subset the plan's bones
// by random access, the same bits (the cursor's), the pose made of
// the clip's kind first.
static void SampleClip(const maniGraphEvaluation* e, maniClipCursor* c, const maniClip* clip,
                       float time, maniPose* out)
{
    if (e->plan == NULL)
    {
        (void)maniSampleClipCursorEntered(c, clip, e->binding->skeleton, time, out);
        return;
    }
    maniPoseSetKind(out, maniClip_GetAdditiveBasis(clip) != maniAdditiveNone);
    (void)maniSampleClipBonesEntered(clip, e->binding->skeleton, time, maniGraphSubsetList(e->plan),
                                     e->plan->count, out);
}

// Whether a clip or matching node has its cursor: one each, in node
// order, as bind counted them (the bytes may since make more).
MANI_NODISCARD static bool HasCursor(const maniGraphEvaluation* e, uint32_t cursor)
{
    return cursor < e->instance->clipNodeCount;
}

// A clip node's pose: its clip at its playhead, through its cursor (and
// its map); the neutral pose without a clip or a cursor.
static void Sample(const maniGraphEvaluation* e, const uint8_t* record, uint32_t cursor,
                   maniPose* out, const maniGraphNodeState* s)
{
    uint32_t word = maniGraphEvalWord(e, maniLoadU32(record + 12));
    const maniClip* clip = maniGraphBoundClip(e->binding, word);
    if (clip == NULL || !HasCursor(e, cursor))
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    uint32_t slot = maniGraphBoundSlot(word, e->graph->clipCount);
    void* memory =
        (uint8_t*)e->instance + e->instance->cursorsAt + (size_t)cursor * e->binding->cursorSize;
    maniClipCursor* c = memory;
    const maniGraphBoundMapPair* pair = maniGraphClipMapPair(e->binding, slot);
    if (pair != NULL)
    {
        SampleMapped(e, pair, c, clip, (float)s->time, out);
        return;
    }
    SampleClip(e, c, clip, (float)s->time, out);
}

// A motion matching node's pose: its entry's clip at its playhead,
// through its cursor; the neutral pose with no entry, and without a
// database, a block that fits, a cursor, or a clip within its database's
// clip run (the database record as maniGraphBoundDatabase clamps it).
static void SampleMatch(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record,
                        uint32_t cursor, maniPose* out, const maniGraphNodeState* s)
{
    uint32_t data = maniLoadU32(record + 12);
    uint32_t word = maniGraphEvalWord(e, data + maniGraphMatchDatabase);
    const maniMotionDatabase* database = maniGraphBoundDatabase(e->binding, word);
    const uint32_t* block = maniGraphNodeBlockRead(e->instance, p);
    maniMatchEntry m;
    if (database == NULL || block == NULL || !HasCursor(e, cursor) ||
        maniMotionDatabase_GetEntry(database, block[maniGraphMatchEntry], &m) != mani_success)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    uint32_t slot = maniGraphBoundSlot(word, e->graph->databaseCount);
    const uint8_t* d = e->graph->databases + (size_t)slot * MANI_GRAPH_DATABASE_SIZE;
    uint32_t run = maniLoadU32(d + 24);
    const maniClip* clip = NULL;
    if (run < e->graph->databaseClipCount && m.clip < e->graph->databaseClipCount - run)
    {
        clip = maniGraphBoundClip(
            e->binding, maniLoadU32(e->graph->databaseClips + 4 * (size_t)(run + m.clip)));
    }
    if (clip == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    void* memory =
        (uint8_t*)e->instance + e->instance->cursorsAt + (size_t)cursor * e->binding->cursorSize;
    maniClipCursor* c = memory;
    SampleClip(e, c, clip, (float)s->time, out);
    // A mirrored entry plays mirrored (its map bound as the graph's).
    if ((m.flags & maniMatchEntryMirrored) != 0)
    {
        (void)maniMirrorMap_MirrorPose(e->binding->mirrorMap, e->binding->skeleton, out, out);
    }
}

// The vec3 parameter a data word names, or zero for none.
static maniVec3 Vec3Or0(const maniGraphEvaluation* e, uint32_t at)
{
    const maniGraphValue* v = maniGraphEvalValue(e, maniGraphEvalWord(e, at));
    return v != NULL ? (maniVec3){v->f[0], v->f[1], v->f[2]} : (maniVec3){0.0f, 0.0f, 0.0f};
}

// What the program gives in the world as the node has to see it: beneath a
// mirror it is mirrored, so that what the mirror then draws is right in the
// world as it is.
static maniRootMove Seen(const maniGraphEvaluation* e, const uint8_t* record, maniRootMove move)
{
    return maniGraphEvalMirrored(record)
               ? maniMirrorMap_MirrorRootMotion(e->binding->mirrorMap, move)
               : move;
}

maniVec3 maniGraphEvalVector(const maniGraphEvaluation* e, const uint8_t* record, uint32_t at)
{
    return Seen(e, record, (maniRootMove){Vec3Or0(e, at), {0.0f, 0.0f, 0.0f, 1.0f}}).translation;
}

// The character's place in the world as the node's data words name it: the
// origin and no turn for none (also for a parameter past the count), the
// rotation normalized as maniSpringState_Step normalizes it.
maniRootMove maniGraphEvalPlace(const maniGraphEvaluation* e, const uint8_t* record,
                                uint32_t position, uint32_t rotation)
{
    const maniGraphValue* turn = maniGraphEvalValue(e, maniGraphEvalWord(e, rotation));
    maniRootMove place = {Vec3Or0(e, position), {0.0f, 0.0f, 0.0f, 1.0f}};
    if (turn != NULL)
    {
        const float* f = turn->f;
        place.rotation = maniQuatNormalize((maniQuat){f[0], f[1], f[2], f[3]});
    }
    return Seen(e, record, place);
}

// A spring node: its input with its set's joints turned toward the tails
// its block steps to; its input as it is without a set, or with one its
// block or the instance's room does not hold (bind checked both; the
// bytes may since name another set).
static void Spring(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record, maniPose* out)
{
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    if (input == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    uint32_t data = maniLoadU32(record + 12);
    uint32_t* block = maniGraphNodeBlock(e->instance, p);
    const maniSpringSet* set =
        maniGraphBoundSpringSet(e->binding, maniGraphEvalWord(e, data + maniGraphSpringSet));
    if (block == NULL || set == NULL || !maniGraphSpringFits(e->graph, data, set) ||
        maniGraphSpringWorkWords(set) > e->binding->room / 4)
    {
        maniPoseCopy(out, input);
        return;
    }
    maniRootMove place = maniGraphEvalPlace(e, record, data + maniGraphSpringPosition,
                                            data + maniGraphSpringRotation);
    maniTransform placement = {place.translation, place.rotation, {1.0f, 1.0f, 1.0f}};
    // The gravity of the set's joints is in the world too.
    const maniRootMove ones = {{1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
    const maniSpringWind wind = {maniGraphEvalVector(e, record, data + maniGraphSpringForce),
                                 maniGraphEvalVector(e, record, data + maniGraphSpringAir),
                                 Seen(e, record, ones).translation};
    uint32_t* work = (uint32_t*)((uint8_t*)e->instance + e->instance->roomAt);
    maniPose* own = Composed(e, out);
    maniPoseCopy(own, input);
    maniGraphSpringPose(set, e->binding->skeleton, block, work, &placement, wind, own);
    if (own != out)
    {
        maniPoseCopy(out, own);
    }
}

// A pose node: the pose its parameter holds. The program gives the pose that
// is drawn, so beneath a mirror the node gives it mirrored.
static void Given(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out)
{
    maniGraphPoseInput(e->instance, maniGraphEvalWord(e, maniLoadU32(record + 12)), out);
    if (maniGraphEvalMirrored(record))
    {
        (void)maniMirrorMap_MirrorPose(e->binding->mirrorMap, e->binding->skeleton, out, out);
    }
}

// A turn limit node: its input with each bone turned from the rotation
// its block holds toward the input's by at most its budget; its input as
// it is without a block that fits.
static void TurnLimit(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record,
                      maniPose* out)
{
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    if (input == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    maniPoseCopy(out, input);
    uint32_t data = maniLoadU32(record + 12);
    uint32_t* block = maniGraphNodeBlock(e->instance, p);
    if (block == NULL)
    {
        return;
    }
    // A mask past the count (maniGraphMaskWeights): every bone.
    const uint8_t* weights =
        maniGraphMaskWeights(e->graph, maniGraphEvalWord(e, data + maniGraphTurnMask));
    uint32_t bones = e->graph->skeletonBoneCount;
    if (weights != NULL)
    {
        memcpy(e->inside, weights, 4 * (size_t)bones);
    }
    // Under a subset, only the planned bones: the others' inputs are not
    // computed, and their held rotations wait for an evaluation that is.
    maniGraphTurnPose(block, weights != NULL ? e->inside : NULL,
                      maniGraphEvalScalar(e, data + maniGraphTurnSpeed),
                      e->plan != NULL ? maniGraphSubsetList(e->plan) : NULL,
                      e->plan != NULL ? e->plan->count : 0, out);
}

// A learned node's pose: its model's Decompressor at its state, worked
// in the instance's room, the hidden values its update kept taken when
// kept at the same state (the same bits); the neutral pose with no state,
// and without a model, a block that fits, or a model its block or the room
// does not hold (maniGraphLearnedHoused).
static void SampleLearned(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record,
                          maniPose* out)
{
    uint32_t data = maniLoadU32(record + 12);
    const maniLearnedModel* m =
        maniGraphBoundModel(e->binding, maniGraphEvalWord(e, data + maniGraphLearnedModel));
    const uint32_t* block = maniGraphNodeBlockRead(e->instance, p);
    if (m == NULL || block == NULL ||
        !maniGraphLearnedHoused(e->graph, data, m, e->binding->room) ||
        block[maniGraphLearnedHas] == 0)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    float* room = (float*)((uint8_t*)e->instance + e->instance->roomAt);
    size_t scratchSize = maniLearnedModel_GetScratchSize(m);
    float* state = room + scratchSize / 4;
    uint32_t states = m->featureCount + m->latentCount;
    maniGraphLearnedState(block, states, m->stepRate, state);
    const float* cache = maniGraphLearnedCache(e->instance, p, m);
    bool kept =
        cache != NULL && cache[0] != 0.0f && memcmp(cache + 1, state, sizeof(float) * states) == 0;
    maniLearnedOutput output = {out, NULL, 0, NULL, 0, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
    maniResult r = maniLearnedDecompressFrom(m, state, &output, room, scratchSize,
                                             kept ? cache + 1 + states : NULL);
    if (r != mani_success)
    {
        maniGraphEvalNeutral(e, out, false);
    }
    if (r == mani_errorFormat)
    {
        maniGraphEvalState(e, p)->flags |= MANI_GRAPH_FAILED;
        *e->failed = 1;
    }
}

// A mirror node: its input's pose mirrored (both of the bound skeleton,
// the map bound to it).
static void Mirror(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out)
{
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    const maniGraphBinding* b = e->binding;
    if (input == NULL ||
        maniMirrorMap_MirrorPose(b->mirrorMap, b->skeleton, input, out) != mani_success)
    {
        maniGraphEvalNeutral(e, out, false);
    }
}

// Input k passed on, or the neutral pose without it (also past the
// node's inputs).
static void PassOn(const maniGraphEvaluation* e, const uint8_t* record, uint32_t k, maniPose* out,
                   bool difference)
{
    const maniPose* input = maniGraphEvalInput(e, record, k);
    if (input != NULL)
    {
        maniPoseCopy(out, input);
    }
    else
    {
        maniGraphEvalNeutral(e, out, difference);
    }
}

static void EvaluateNode(const maniGraphEvaluation* e, uint32_t p, uint32_t cursor)
{
    const uint8_t* record = maniGraphEvalRecord(e, p);
    maniPose* out = maniGraphEvalSlot(e, maniLoadU32(record + 20));
    bool difference = (maniLoadU16(record + 2) & MANI_GRAPH_DIFFERENCE) != 0;
    switch (maniLoadU16(record))
    {
    case maniGraphNodeClip:
        Sample(e, record, cursor, out, maniGraphEvalState(e, p));
        return;
    case maniGraphNodeMatch:
        SampleMatch(e, p, record, cursor, out, maniGraphEvalState(e, p));
        return;
    case maniGraphNodeLearned:
        SampleLearned(e, p, record, out);
        return;
    case maniGraphNodeBlend:
        Blend(e, record, out, difference);
        return;
    case maniGraphNodeMask:
        Mask(e, record, out, difference);
        return;
    case maniGraphNodeAdditive:
        Additive(e, record, out);
        return;
    case maniGraphNodeBlendSpace1D:
    case maniGraphNodeBlendSpaceTriangles:
    case maniGraphNodeBlendSpaceBands:
        Space(e, record, out, difference);
        return;
    case maniGraphNodeOneShot:
        Shot(e, p, record, out, difference);
        return;
    case maniGraphNodeInertialize:
        Inertia(e, p, record, out, difference);
        return;
    case maniGraphNodeSpring:
        Spring(e, p, record, out);
        return;
    case maniGraphNodePose:
        Given(e, record, out);
        return;
    case maniGraphNodeTwoBone:
        maniGraphEvaluateTwoBone(e, record, out);
        return;
    case maniGraphNodeAim:
        maniGraphEvaluateAim(e, record, out);
        return;
    case maniGraphNodeCcd:
    case maniGraphNodeFabrik:
        maniGraphEvaluateChain(e, record, out, maniLoadU16(record) == maniGraphNodeFabrik);
        return;
    case maniGraphNodeBodyXpbd:
    case maniGraphNodeBodySdls:
        maniGraphEvaluateBody(e, record, out, maniLoadU16(record) == maniGraphNodeBodySdls);
        return;
    case maniGraphNodeMachine:
        Machine(e, p, record, out, difference);
        return;
    case maniGraphNodeMirror:
        Mirror(e, record, out);
        return;
    case maniGraphNodeTurnLimit:
        TurnLimit(e, p, record, out);
        return;
    case maniGraphNodeFeet:
        maniGraphEvaluateFeet(e, record, out);
        return;
    case maniGraphNodeModify:
        maniGraphEvaluateModify(e, record, out);
        return;
    case maniGraphNodeFootLock:
        maniGraphEvaluateFootLock(e, p, record, out);
        return;
    default:
        PassOn(e, record,
               maniLoadU16(record) == maniGraphNodeSelect ? maniGraphEvalState(e, p)->word : 0, out,
               difference);
        return;
    }
}

// Each planned bone of slot into pose, the pose made a pose (a graph's
// output never gives differences: refused at build).
static void WritePlanned(const maniGraphSubset* plan, const maniPose* slot, maniPose* pose)
{
    const uint32_t* bones = maniGraphSubsetList(plan);
    for (uint32_t i = 0; i < plan->count; ++i)
    {
        maniPose_SetLocal(pose, bones[i], maniPose_GetLocal(slot, bones[i]));
    }
    maniPoseSetKind(pose, false);
    maniPoseMarkStale(pose);
}

// The rest at each planned bone.
static void RestPlanned(const maniGraphSubset* plan, const maniSkeleton* skeleton, maniPose* pose)
{
    const uint32_t* bones = maniGraphSubsetList(plan);
    for (uint32_t i = 0; i < plan->count; ++i)
    {
        maniPose_SetLocal(pose, bones[i], maniSkeleton_GetRest(skeleton, bones[i]));
    }
    maniPoseSetKind(pose, false);
    maniPoseMarkStale(pose);
}

// Evaluates every bone, or a plan's.
static maniResult Run(maniGraphInstance* instance, const maniGraphSubset* plan, void* scratch,
                      size_t size, maniPose* pose)
{
    if (instance == NULL || instance->stamp != MANI_GRAPH_INSTANCE_STAMP || scratch == NULL ||
        (uintptr_t)scratch % MANI_GRAPH_SCRATCH_ALIGNMENT != 0 ||
        !maniPoseMatches(pose, instance->binding->skeleton))
    {
        return mani_errorInvalid;
    }
    const maniGraphBinding* binding = instance->binding;
    uint32_t failed = 0;
    maniGraphEvaluation e = {instance,
                             binding,
                             &binding->graph,
                             scratch,
                             PartsOf(binding, maniPoseSizeOf(binding->skeleton->boneCount)),
                             NULL,
                             NULL,
                             NULL,
                             plan,
                             plan != NULL ? maniGraphSubsetGroups(plan) : NULL,
                             &failed,
                             NULL,
                             0};
    if (size < e.parts.size)
    {
        return mani_errorCapacity;
    }
    void* layers = e.scratch + e.parts.layersAt;
    void* weights = e.scratch + e.parts.weightsAt;
    e.layers = layers;
    e.inside = weights;
    e.outside = e.inside + e.graph->skeletonBoneCount;
    // Opening refused a graph of no nodes.
    MANI_ASSERT(e.graph->nodeCount >= 1);
    uint32_t last = e.graph->nodeCount - 1;
    if (!(maniGraphEvalState(&e, last)->weight > 0.0f))
    {
        if (plan != NULL)
        {
            RestPlanned(plan, binding->skeleton, pose);
            return mani_success;
        }
        return maniPose_SetRest(pose, binding->skeleton);
    }
    uint32_t outputSlot =
        maniGraphBoundSlot(maniLoadU32(maniGraphEvalRecord(&e, last) + 20), e.graph->slotCount);
    e.output = plan == NULL ? pose : NULL;
    e.outputSlot = outputSlot;
    Prepare(&e);
    uint32_t cursor = 0;
    for (uint32_t p = 0; p <= last; ++p)
    {
        const uint8_t* record = maniGraphEvalRecord(&e, p);
        uint32_t kind = maniLoadU16(record);
        bool clip = kind == maniGraphNodeClip || kind == maniGraphNodeMatch;
        bool weighed = maniGraphEvalState(&e, p)->weight > 0.0f;
        if (weighed && plan != NULL && !maniGraphSubsetRuns(plan, p))
        {
            // Writing no planned bone: its input on, its state untouched.
            PassOn(&e, record, 0, maniGraphEvalSlot(&e, maniLoadU32(record + 20)),
                   (maniLoadU16(record + 2) & MANI_GRAPH_DIFFERENCE) != 0);
        }
        else if (weighed)
        {
            EvaluateNode(&e, p, cursor);
        }
        cursor += clip ? 1u : 0u;
    }
    if (plan != NULL)
    {
        WritePlanned(plan, maniGraphEvalSlot(&e, outputSlot), pose);
    }
    else
    {
        // The locals are new, the model matrices those of an earlier pose.
        maniPoseMarkStale(pose);
    }
    return failed != 0 ? mani_errorFormat : mani_success;
}

static MANI_NOINLINE maniResult EvaluateGraphWork(maniGraphInstance* instance, void* scratch,
                                                  size_t size, maniPose* pose)
{
    return Run(instance, NULL, scratch, size, pose);
}

maniResult maniGraphInstance_Evaluate(maniGraphInstance* instance, void* scratch, size_t size,
                                      maniPose* poseOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = EvaluateGraphWork(instance, scratch, size, poseOut);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult EvaluateGraphSubsetWork(maniGraphInstance* instance,
                                                        const maniGraphSubset* plan, void* scratch,
                                                        size_t size, maniPose* pose)
{
    if (plan == NULL || plan->stamp != MANI_GRAPH_SUBSET_STAMP || instance == NULL ||
        instance->stamp != MANI_GRAPH_INSTANCE_STAMP || plan->binding != instance->binding ||
        plan->identity != instance->binding->graph.identity)
    {
        return mani_errorInvalid;
    }
    return Run(instance, plan, scratch, size, pose);
}

maniResult maniGraphInstance_EvaluateSubset(maniGraphInstance* instance,
                                            const maniGraphSubset* plan, void* scratch, size_t size,
                                            maniPose* pose)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = EvaluateGraphSubsetWork(instance, plan, scratch, size, pose);
    maniFloatEnvLeave(env);
    return result;
}
