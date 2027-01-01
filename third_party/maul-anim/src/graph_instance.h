// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A graph's binding and instances as they lie in caller memory,
// shared by binding, instances, update and evaluation.

#ifndef MAUL_ANIM_SRC_GRAPH_INSTANCE_H
#define MAUL_ANIM_SRC_GRAPH_INSTANCE_H

#include "learned_view.h"
#include "match_view.h"
#include "spring_view.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/learned.h"
#include "maul-anim/match.h"
#include "maul-anim/mirror.h"
#include "maul-anim/retarget.h"
#include "maul-anim/skeleton.h"
#include "maul-anim/spring.h"

#include <float.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Stamps a binding and an instance carry while they are made.
#define MANI_GRAPH_BINDING_STAMP  0x4D474244u
#define MANI_GRAPH_INSTANCE_STAMP 0x4D474953u
// A saved state's header: the state prefix ("MGST", the writer's ABI
// version, the format version, the header size), the graph's identity
// (u64) and the state's size (u64), then 16 bytes per parameter and per
// node.
#define MANI_GRAPH_STATE_MAGIC       0x5453474Du
#define MANI_GRAPH_STATE_VERSION     2u
#define MANI_GRAPH_STATE_HEADER_SIZE 32u
// After them, every state machine's block, a little-endian word each.
#define MANI_GRAPH_VALUE_SIZE      16u
#define MANI_GRAPH_NODE_STATE_SIZE 16u

struct maniGraphBinding
{
    uint32_t stamp;
    uint32_t reserved;
    maniGraph graph;
    const maniSkeleton* skeleton;
    // The mirror map the graph names, or NULL.
    const maniMirrorMap* mirrorMap;
    // The bytes each clip node's cursor takes (a multiple of 8).
    size_t cursorSize;
    // The bone the clips' root motion names (MANI_NO_BONE for none).
    uint32_t rootMotionBone;
    // The most inputs a node takes: the layers evaluation lists at once.
    uint32_t maxInputs;
    // What the instance's layout is made from, counted once here: the
    // nodes that sample clips through a cursor, the pose parameters, the
    // room (maniGraphRoom) and every learned node's cache in floats. The
    // graph's bytes stay in the caller's hands, so later calls never
    // count them again.
    uint32_t clipNodeCount;
    uint32_t poseCount;
    size_t room;
    size_t cacheFloats;
    // The scratch evaluation carries a mapped clip's pose in: two poses
    // of the largest source skeleton, a pose of the graph's and the
    // largest transfer scratch, each part a multiple of
    // MANI_POSE_ALIGNMENT (0 without map slots).
    size_t sourcePoseSize;
    size_t retargetScratchSize;
    // The clip each slot binds, in slot order; then the database each
    // database slot binds, read by maniGraphBoundDatabase; then the model
    // each model slot binds, read by maniGraphBoundModel; then the spring
    // set each spring set slot binds, read by maniGraphBoundSpringSet;
    // then the map each map slot binds and the map's source skeleton,
    // read by maniGraphBoundMap.
    const maniClip* clips[];
};

// The databases a binding's database slots bind, in slot order: after its
// clips.
static inline const maniMotionDatabase** maniGraphBoundDatabases(maniGraphBinding* binding)
{
    return (const maniMotionDatabase**)(uint8_t*)(binding->clips + binding->graph.clipCount);
}

// A slot read from the graph's bytes, clamped to the count: the bytes
// are not checked again after the open, so a changed one names the last
// slot; UINT32_MAX for a count of 0.
static inline uint32_t maniGraphBoundSlot(uint32_t slot, uint32_t count)
{
    return slot < count ? slot : count - 1u;
}

// The database a database slot binds; NULL for a graph without them,
// and for a database whose view, the caller's, no longer checks.
static inline const maniMotionDatabase* maniGraphBoundDatabase(const maniGraphBinding* binding,
                                                               uint32_t slot)
{
    uint32_t count = binding->graph.databaseCount;
    const uint8_t* at = (const uint8_t*)(binding->clips + binding->graph.clipCount);
    const maniMotionDatabase* d =
        count > 0 ? ((const maniMotionDatabase* const*)at)[maniGraphBoundSlot(slot, count)] : NULL;
    return maniMotionDatabaseValid(d) ? d : NULL;
}

// The models a binding's model slots bind, in slot order: after its
// databases; maniGraphBoundModel gives NULL for a graph without them,
// and for a model whose view, the caller's, no longer checks.
static inline const maniLearnedModel** maniGraphBoundModels(maniGraphBinding* binding)
{
    return (const maniLearnedModel**)(uint8_t*)(maniGraphBoundDatabases(binding) +
                                                binding->graph.databaseCount);
}

static inline const maniLearnedModel* maniGraphBoundModel(const maniGraphBinding* binding,
                                                          uint32_t slot)
{
    const uint8_t* at = (const uint8_t*)(binding->clips + binding->graph.clipCount);
    at += (size_t)binding->graph.databaseCount * sizeof(const maniMotionDatabase*);
    uint32_t count = binding->graph.modelCount;
    const maniLearnedModel* m =
        count > 0 ? ((const maniLearnedModel* const*)at)[maniGraphBoundSlot(slot, count)] : NULL;
    return maniLearnedModelValid(m) ? m : NULL;
}

// The spring sets a binding's spring set slots bind, in slot order:
// after its models; maniGraphBoundSpringSet gives NULL for a graph
// without them, and for a set whose view, the caller's, no longer checks.
static inline const maniSpringSet** maniGraphBoundSpringSets(maniGraphBinding* binding)
{
    return (const maniSpringSet**)(uint8_t*)(maniGraphBoundModels(binding) +
                                             binding->graph.modelCount);
}

static inline const maniSpringSet* maniGraphBoundSpringSet(const maniGraphBinding* binding,
                                                           uint32_t slot)
{
    const uint8_t* at = (const uint8_t*)(binding->clips + binding->graph.clipCount);
    at += (size_t)binding->graph.databaseCount * sizeof(const maniMotionDatabase*);
    at += (size_t)binding->graph.modelCount * sizeof(const maniLearnedModel*);
    uint32_t count = binding->graph.springSetCount;
    const maniSpringSet* set =
        count > 0 ? ((const maniSpringSet* const*)at)[maniGraphBoundSlot(slot, count)] : NULL;
    return maniSpringSetValid(set) ? set : NULL;
}

// A map slot's map and its source skeleton: after the spring sets, a
// pair a slot.
typedef struct maniGraphBoundMapPair
{
    const maniRetargetMap* map;
    const maniSkeleton* source;
} maniGraphBoundMapPair;

// Seconds a binary32 timer keeps: a sum or a step at or past FLT_MAX
// saturates there, so a saved state stays finite; any other converts as
// a cast does.
static inline float maniGraphSeconds(double seconds)
{
    return seconds < (double)FLT_MAX ? (float)seconds : FLT_MAX;
}

static inline const maniGraphBoundMapPair* maniGraphBoundMap(const maniGraphBinding* binding,
                                                             uint32_t slot)
{
    const uint8_t* at = (const uint8_t*)(binding->clips + binding->graph.clipCount);
    at += (size_t)binding->graph.databaseCount * sizeof(const maniMotionDatabase*);
    at += (size_t)binding->graph.modelCount * sizeof(const maniLearnedModel*);
    at += (size_t)binding->graph.springSetCount * sizeof(const maniSpringSet*);
    uint32_t count = binding->graph.mapCount;
    return count > 0 ? (const maniGraphBoundMapPair*)at + maniGraphBoundSlot(slot, count) : NULL;
}

// The map pair a clip slot plays through; NULL for a clip of the graph's
// skeleton.
static inline const maniGraphBoundMapPair* maniGraphClipMapPair(const maniGraphBinding* binding,
                                                                uint32_t clip)
{
    uint32_t slot = maniGraph_GetClipRetargetMap(&binding->graph, clip);
    return slot == MANI_NO_TRACK ? NULL : maniGraphBoundMap(binding, slot);
}

// A node's flags during an update: its time factor set from a parent, a
// seek above it firing (to a normalized time with phase), and a clip's
// events listed. FAILED, kept until the next update: a learned node's
// model gave a value past the float range in that update or an
// evaluation after it, and the node held its last finite state or gave
// the neutral pose.
#define MANI_GRAPH_REACHED 1u
#define MANI_GRAPH_SEEKING 2u
#define MANI_GRAPH_PHASE   4u
#define MANI_GRAPH_LISTED  8u
#define MANI_GRAPH_FAILED  16u

// A node's state: its effective weight, a word its kind keeps (a
// select's input; 1 for a clip or motion matching node that listed events
// in the last update, so that its lasting ones have begun) and its playhead in seconds (a clip's),
// all saved; and for the update in progress its root motion weight, time factor, flags and the time
// a seek above it sets; a clip's playhead before the update and how far it moved (0 for a seek),
// kept until the next; the nearest inertialize node above it on its first parent's path (UINT32_MAX
// for none).
typedef struct maniGraphNodeState
{
    float weight;
    uint32_t word;
    double time;
    float rootWeight;
    float factor;
    uint32_t flags;
    float seekTo;
    double from;
    double step;
    uint32_t inertia;
    uint32_t reserved;
} maniGraphNodeState;

// A sync group's flags during an update: its leader declared, its
// leader seeking, the group synced by markers.
#define MANI_GRAPH_DECLARED       1u
#define MANI_GRAPH_LEADER_SEEKING 2u
#define MANI_GRAPH_MARKERS        4u

// A sync group during an update (not saved): its leader, and the leader's
// phase (its playhead over its duration) before the update and how far
// the update moves it; by markers, its playhead and step in seconds.
typedef struct maniGraphGroupState
{
    uint32_t leader;
    uint32_t flags;
    double phase;
    double delta;
} maniGraphGroupState;

// A cell of an instance: a parameter's value, a node's state or a sync
// group's.
typedef union maniGraphCell
{
    maniGraphValue value;
    maniGraphNodeState node;
    maniGraphGroupState group;
} maniGraphCell;

// The instance's cells follow it, a value per parameter, a state per
// node, a state per sync group; then, at cursorsAt, a cursor per clip
// node in node order; then, at machinesAt, every state machine's block
// (the graph's machineWords words); then, at posesAt, every pose
// parameter's locals in parameter order (maniGraphPoseLocals); then, at
// roomAt, the room a
// learned node's update evaluates its model in and a spring or
// full-body node's evaluation works in (maniGraphRoom), kept by none
// between calls; then, at cachesAt, when any learned node has a cache,
// a word a node giving its cache's place in floats after the words
// (UINT32_MAX for none), then each learned node's cache in node order
// (maniGraphLearnedCache), not saved.
struct maniGraphInstance
{
    uint32_t stamp;
    uint32_t clipNodeCount;
    const maniGraphBinding* binding;
    size_t size;
    size_t cursorsAt;
    size_t machinesAt;
    size_t posesAt;
    size_t roomAt;
    size_t cachesAt;
    // What follows is laid out in multiples of 8 from here, also where a
    // double needs only 4 (32-bit x86): the cursors want 8.
    _Alignas(8) maniGraphCell cells[];
};
static_assert(offsetof(maniGraphInstance, cells) % 8 == 0 && sizeof(maniGraphCell) % 8 == 0,
              "what follows the cells is aligned to 8");

// A parameter read from the graph's bytes: its value among the cells;
// NULL past the count (the bytes changed since the open), which every
// reader takes as no parameter.
static inline maniGraphValue* maniGraphParameterValue(const maniGraph* graph, maniGraphCell* cells,
                                                      uint32_t parameter)
{
    return parameter < graph->parameterCount ? &cells[parameter].value : NULL;
}

// A trigger read from the graph's bytes, consumed: whether it was set;
// false for MANI_NO_PARAMETER and a parameter past the count.
MANI_NODISCARD static inline bool maniGraphTakeTrigger(const maniGraph* graph, maniGraphCell* cells,
                                                       uint32_t parameter)
{
    maniGraphValue* v = maniGraphParameterValue(graph, cells, parameter);
    bool set = v != NULL && v->b != 0;
    if (set)
    {
        v->b = 0;
    }
    return set;
}

// The clip a clip slot read from the graph's bytes binds, the slot
// clamped (maniGraphBoundSlot); NULL for a graph without clips. Bind
// refuses a graph with a clip slot left unbound.
static inline const maniClip* maniGraphBoundClip(const maniGraphBinding* binding, uint32_t slot)
{
    uint32_t count = binding->graph.clipCount;
    return count > 0 ? binding->clips[maniGraphBoundSlot(slot, count)] : NULL;
}

// A pose parameter's locals in the instance, in a pose's layout (groups
// of MANI_POSE_GROUP_BONES bones, MANI_POSE_COMPONENTS floats each);
// NULL for a parameter past the count, of another type, or past the pose
// parameters bind counted.
float* maniGraphPoseLocals(maniGraphInstance* instance, uint32_t parameter);
const float* maniGraphPoseLocalsRead(const maniGraphInstance* instance, uint32_t parameter);

// A pose parameter's pose into out, a pose of the skeleton: a pose (not
// differences), its model stale; the rest for a parameter that is not a
// pose parameter bind counted.
void maniGraphPoseInput(const maniGraphInstance* instance, uint32_t parameter, maniPose* out);

// The bytes the instance's room needs: for a learned node, its model's
// scratch, its state and its Decompressor's outputs after the bones';
// for a spring node, its set's work area; for a full-body node, its
// effectors, settings and solve's scratch from a 16-byte boundary; the
// most any node takes (a multiple of 8; 0 without learned, spring or
// full-body nodes).
size_t maniGraphRoom(const maniGraphBinding* binding);

// Node p's block among the machines' words: its first word as the
// node's data gives it now, when the block its kind and data size fits
// in the words the graph was opened with; NULL for a node past the
// count, of a kind without a block, or whose block does not fit (the
// bytes changed since the open).
uint32_t* maniGraphNodeBlock(maniGraphInstance* instance, uint32_t p);

// The state of an instance of a graph of the same structure (parameters,
// nodes, blocks, pose parameters) copied into another; its cursors start
// over.
void maniGraphCopyState(maniGraphInstance* instance, const maniGraphInstance* from);
const uint32_t* maniGraphNodeBlockRead(const maniGraphInstance* instance, uint32_t p);

// Counts once, at bind, what the instance's layout is made from: the
// clip nodes, the pose parameters, the room and the caches' floats.
void maniGraphRecordLayout(maniGraphBinding* binding);

// Learned node node's cache: a word, 0 until its update keeps a state
// and 1 after; the state its update decompressed at (its model's
// features and latents); the Decompressor's hidden values there
// (maniLearnedHiddenCount), for its evaluation at the same state; found
// through the table at cachesAt. NULL for a node of another kind, a
// Decompressor of one layer, or a model (the one the node names now)
// that takes more than the caches from the node's place on. A pure
// function of the state, so restores leave it right.
float* maniGraphLearnedCache(maniGraphInstance* instance, uint32_t node,
                             const maniLearnedModel* model);

#endif // MAUL_ANIM_SRC_GRAPH_INSTANCE_H
