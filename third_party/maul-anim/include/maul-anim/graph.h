// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Graphs: a graph file built offline against one skeleton,
// opened in place, bound to its clips, and played by instances in caller
// memory. Its nodes form a DAG stored in topological order, each after
// its inputs, the output last.

#ifndef MAUL_ANIM_GRAPH_H
#define MAUL_ANIM_GRAPH_H

#include "maul-anim/base.h"
#include "maul-anim/clip.h"
#include "maul-anim/learned.h"
#include "maul-anim/match.h"
#include "maul-anim/mirror.h"
#include "maul-anim/pose.h"
#include "maul-anim/retarget.h"
#include "maul-anim/rootmotion.h"
#include "maul-anim/skeleton.h"
#include "maul-anim/spring.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

// What a lookup by name finds for no parameter, and a scalar's parameter
// when it is a literal.
#define MANI_NO_PARAMETER 0xFFFFFFFFu
// A clip node in no sync group.
#define MANI_NO_SYNC_GROUP 0xFFFFFFFFu
// No node, input, state, transition or entry in an inspection.
#define MANI_GRAPH_NONE 0xFFFFFFFFu
// Named limits, a source past one refused with mani_errorLimit: nodes,
// inputs of one node, parameters, clips, sync groups, motion databases,
// models, spring sets and maps of one graph.
#define MANI_MAX_GRAPH_NODES         65536u
#define MANI_MAX_GRAPH_INPUTS        4096u
#define MANI_MAX_GRAPH_PARAMETERS    65536u
#define MANI_MAX_GRAPH_CLIPS         65536u
#define MANI_MAX_GRAPH_SYNC_GROUPS   65536u
#define MANI_MAX_GRAPH_DATABASES     256u
#define MANI_MAX_GRAPH_MODELS        256u
#define MANI_MAX_GRAPH_SPRING_SETS   256u
#define MANI_MAX_GRAPH_RETARGET_MAPS 256u
// The most points (and inputs) a blend space has.
#define MANI_MAX_GRAPH_SPACE_POINTS 256u
// The most transitions of one state machine, conditions of one
// transition, and transitions one machine takes in an update.
#define MANI_MAX_GRAPH_TRANSITIONS 4096u
#define MANI_MAX_GRAPH_CONDITIONS  16u
#define MANI_MAX_GRAPH_CHAIN       16u
// The most states of a machine with a target, whose file holds a byte for
// each pair of them.
#define MANI_MAX_GRAPH_TARGET_STATES 255u
// The deepest subgraphs nest: a subgraph of the graph is at depth 1.
#define MANI_MAX_GRAPH_DEPTH 16u
// A transition's source when it leaves from any state.
#define MANI_GRAPH_ANY_STATE 0xFFFFFFFFu
// The largest size of a node's time factor: the product of the time
// scales on any path from the output to it, a scale read from a
// parameter at the larger size of its bounds. It is far past any
// playback rate a graph needs; each node records its bound, so opening
// checks it edge by edge.
#define MANI_MAX_GRAPH_TIME_FACTOR 1.0e6f

    // A parameter's type. A trigger is set by the host and consumed by the
    // first node that reads it within an update.
    typedef int32_t maniGraphParameterType;
    enum
    {
        maniGraphParameterBool = 0,
        maniGraphParameterInt = 1,
        maniGraphParameterFloat = 2,
        maniGraphParameterVec2 = 3,
        maniGraphParameterVec3 = 4,
        // Normalized when set.
        maniGraphParameterQuat = 5,
        maniGraphParameterTrigger = 6,
        // A pose of the graph's skeleton the host sets with
        // maniGraphInstance_SetPose (a ragdoll's, say), the rest pose until set;
        // read by pose input nodes. Its value is 0.
        maniGraphParameterPose = 7,
    };

    // A parameter's value: f for float (f[0]) and the vectors, i for int,
    // b (0 or 1) for bool and trigger.
    typedef union maniGraphValue
    {
        float f[4];
        int32_t i;
        uint32_t b;
    } maniGraphValue;

    // A node's kind.
    typedef int32_t maniGraphNodeKind;
    enum
    {
        // Plays a clip; no inputs.
        maniGraphNodeClip = 1,
        // Blends its inputs by weights, normalized or direct.
        maniGraphNodeBlend = 2,
        // Its first input on the bones a mask weighs, its second on the
        // rest, blended per bone.
        maniGraphNodeMask = 3,
        // Its first input with each other, a layer of differences, added.
        maniGraphNodeAdditive = 4,
        // One of its inputs, chosen by an int or bool parameter.
        maniGraphNodeSelect = 5,
        // Its input with time scaled.
        maniGraphNodeTimeScale = 6,
        // Its input, its playheads set to a time when a trigger fires.
        maniGraphNodeSeek = 7,
        // A blend space on a line: its inputs blended by where a position
        // falls among their points.
        maniGraphNodeBlendSpace1D = 8,
        // A blend space in a plane by triangles: the corners of the
        // triangle holding the position, or the ends of the nearest edge.
        maniGraphNodeBlendSpaceTriangles = 9,
        // A blend space in a plane by gradient bands, cartesian or polar;
        // where no band reaches the position (polar points far apart in
        // speed), the point at the least squared distance from it in the
        // plane alone, the first of equals.
        maniGraphNodeBlendSpaceBands = 10,
        // A state machine: its inputs are its states, blended by the
        // weights its transitions give them.
        maniGraphNodeMachine = 11,
        // A one-shot: a shot (input 1) played over a base (input 0) when
        // a trigger fires it, faded in and out by its weight.
        maniGraphNodeOneShot = 12,
        // An inertialize node: its input with the discontinuities
        // requested beneath it eased out over the requested time.
        maniGraphNodeInertialize = 13,
        // A motion matching node: plays the frame of a motion database
        // that best matches its query, searching again as it plays; no
        // inputs.
        maniGraphNodeMatch = 14,
        // A learned motion matching node: plays the state of a learned
        // model, stepping it on and projecting its query again as it
        // plays; no inputs.
        maniGraphNodeLearned = 15,
        // A spring bone node: its input with a spring set's joints turned
        // toward their tails, which sway behind its motion.
        maniGraphNodeSpring = 16,
        // A pose input node: the pose a pose parameter holds (a
        // ragdoll's, say); no inputs.
        maniGraphNodePose = 17,
        // A two-bone IK node: its input with a chain of two bones bent
        // to reach a goal.
        maniGraphNodeTwoBone = 18,
        // An aim IK node: its input with a bone, or a chain sharing the
        // turn, aimed at a goal.
        maniGraphNodeAim = 19,
        // A CCD IK node: its input with a chain bent toward a goal by
        // cyclic coordinate descent within its bones' limits.
        maniGraphNodeCcd = 20,
        // A FABRIK IK node: its input with a chain bent toward a goal by
        // forward and backward reaching within its bones' limits.
        maniGraphNodeFabrik = 21,
        // A full-body IK node by rigid bodies (XPBD): its input with the
        // bones from a top bone to several effectors bent toward their
        // goals.
        maniGraphNodeBodyXpbd = 22,
        // A full-body IK node by selectively damped least squares.
        maniGraphNodeBodySdls = 23,
        // A mirror node: its input's pose mirrored through the
        // graph's mirror map; the clip, match and learned nodes beneath it
        // give their moves reflected and their events and sync markers
        // renamed. A node beneath one may not also be beneath a path
        // without it (a subgraph shared by a mirrored and an unmirrored
        // state takes a second instance).
        maniGraphNodeMirror = 24,
        // A turn limit node: its input with each chosen bone's
        // rotation turned from the node's last output toward the input's
        // by no more than a speed allows.
        maniGraphNodeTurnLimit = 25,
        // A foot placement node: its input with its feet placed on the
        // ground its parameters give, the pelvis lowered so the lowest
        // foot reaches and each foot turned toward its ground's normal.
        maniGraphNodeFeet = 26,
        // A modify node: its input with bone modifiers applied in order,
        // each by its weight (maniPose_ApplyModifiers).
        maniGraphNodeModify = 27,
        // A foot lock node: its input with each foot held where it was
        // planted, in the world, while a parameter says it is planted,
        // blended out over a release time when it lifts.
        maniGraphNodeFootLock = 28,
    };

// The most modifiers a modify node applies.
#define MANI_MAX_GRAPH_MODIFIERS 8u

// The most steps of its model a learned node takes in one update: a
// longer update plays as this many steps' seconds and loses the rest, as
// fixed-step simulations lose time past their limit.
#define MANI_GRAPH_LEARNED_MAX_STEPS 20u

    // A graph over a file's bytes, which the caller keeps alive while
    // the view is used. Its fields are the library's; read a graph
    // through the functions below. A view is immutable and copyable.
    // Opening checks every byte once, and no later call checks them
    // again. Bytes changed after the open, or after a bind, give some
    // results: some names and inputs from the getters, some weights,
    // events and root motion from an update, some pose from an
    // evaluation, some state from a save. What a call reads from them (a
    // node's inputs and data, a parameter, a slot, a block, a count) is
    // bounded where it is read, so no call reads or writes outside the
    // file, the binding, the instance, the scratch or the plan, traps or
    // runs without end; the binding's and the instance's layout is what
    // bind counted.
    typedef struct maniGraph
    {
        const uint8_t* parameters;
        const uint8_t* nodes;
        const uint8_t* inputs;
        const uint8_t* data;
        const uint8_t* clips;
        const uint8_t* syncGroups;
        const uint8_t* maskWeights;
        const uint8_t* databases;
        const uint8_t* databaseClips;
        const uint8_t* names;
        const uint8_t* models;
        const uint8_t* springSets;
        const uint8_t* maps;
        uint64_t identity;
        uint64_t structure;
        uint64_t skeletonIdentity;
        uint64_t namesSize;
        uint64_t mirrorMapIdentity;
        uint32_t skeletonBoneCount;
        uint32_t parameterCount;
        uint32_t nodeCount;
        uint32_t inputCount;
        uint32_t dataWords;
        uint32_t clipCount;
        uint32_t syncGroupCount;
        uint32_t maskCount;
        uint32_t slotCount;
        uint32_t machineWords;
        uint32_t databaseCount;
        uint32_t databaseClipCount;
        uint32_t modelCount;
        uint32_t springSetCount;
        uint32_t mapCount;
    } maniGraph;

    /// Opens a graph file in place: checks the container, every record,
    /// index, count, float and name, and that every node's inputs come
    /// before it.
    ///
    /// @param bytes     The file, 16-byte aligned.
    /// @param size      Its size in bytes; bytes past the file are ignored.
    /// @param graphOut  Receives the view on success.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument or
    /// misaligned bytes; `mani_errorFormat` with the offset of the first
    /// byte found wrong; `mani_errorVersion` for an earlier or a newer
    /// format (build an earlier file again) or a section tag only a later
    /// format writes.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniFileResult maniOpenGraph(const void* bytes, size_t size,
                                                         maniGraph* graphOut);

    /// Returns the graph's identity, the hash of its contents.
    ///
    /// @param graph  An opened graph.
    /// @return The identity; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetIdentity(const maniGraph* graph);

    /// Returns the identity of the graph without its clips: equal for two
    /// graphs built from one text (or source) with other clips in its slots,
    /// whether of the graph's skeleton or carried by a retargeting map. An
    /// instance goes on from one to the other (maniGraphInstance_Continue).
    ///
    /// @param graph  An opened graph.
    /// @return The identity; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetStructureIdentity(const maniGraph* graph);

    /// Returns the identity of the skeleton the graph was built against.
    ///
    /// @param graph  An opened graph.
    /// @return The identity; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetSkeletonIdentity(const maniGraph* graph);

    /// Returns the number of nodes.
    ///
    /// @param graph  An opened graph.
    /// @return The count; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetNodeCount(const maniGraph* graph);

    /// Returns the number of parameters.
    ///
    /// @param graph  An opened graph.
    /// @return The count; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetParameterCount(const maniGraph* graph);

    /// Finds a parameter by its name.
    ///
    /// @param graph   An opened graph.
    /// @param name    The name's bytes, UTF-8.
    /// @param length  Its length in bytes.
    /// @return The parameter, or MANI_NO_PARAMETER.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_FindParameter(const maniGraph* graph, const char* name,
                                              size_t length);

    /// Returns a parameter's type.
    ///
    /// @param graph      An opened graph.
    /// @param parameter  The parameter.
    /// @param typeOut    Receives the type.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument or a
    /// parameter past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniResult maniGraph_GetParameterType(const maniGraph* graph,
                                                                  uint32_t parameter,
                                                                  maniGraphParameterType* typeOut);

    /// Returns a parameter's name, its bytes inside the file.
    ///
    /// @param graph      An opened graph.
    /// @param parameter  The parameter.
    /// @param lengthOut  Receives the name's length; 0 past the count, or
    /// for a name the bytes, changed since the open, place past the names.
    /// @return The name, not terminated, or NULL past the count or for
    /// such a name.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniGraph_GetParameterName(const maniGraph* graph, uint32_t parameter,
                                                    size_t* lengthOut);

    /// Returns the number of clip slots the graph plays.
    ///
    /// @param graph  An opened graph.
    /// @return The count; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetClipCount(const maniGraph* graph);

    /// Returns the identity of the clip a slot names.
    ///
    /// @param graph  An opened graph.
    /// @param clip   The slot.
    /// @return The clip's identity; 0 past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetClipIdentity(const maniGraph* graph, uint32_t clip);

    /// Returns the name a slot gives its clip, its bytes inside the file.
    ///
    /// @param graph      An opened graph.
    /// @param clip       The slot.
    /// @param lengthOut  Receives the name's length; 0 past the count, or
    /// for a name the bytes, changed since the open, place past the names.
    /// @return The name, not terminated, or NULL past the count or for
    /// such a name.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniGraph_GetClipName(const maniGraph* graph, uint32_t clip,
                                               size_t* lengthOut);

    /// Returns the number of motion database slots the graph's motion
    /// matching nodes search.
    ///
    /// @param graph  An opened graph.
    /// @return The count; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetDatabaseCount(const maniGraph* graph);

    /// Returns the identity of the motion database a slot names.
    ///
    /// @param graph     An opened graph.
    /// @param database  The slot.
    /// @return The database's identity; 0 past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetDatabaseIdentity(const maniGraph* graph, uint32_t database);

    /// Returns the name a slot gives its motion database, its bytes inside
    /// the file.
    ///
    /// @param graph      An opened graph.
    /// @param database   The slot.
    /// @param lengthOut  Receives the name's length; 0 past the count, or
    /// for a name the bytes, changed since the open, place past the names.
    /// @return The name, not terminated, or NULL past the count or for
    /// such a name.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniGraph_GetDatabaseName(const maniGraph* graph, uint32_t database,
                                                   size_t* lengthOut);

    /// Returns the number of learned model slots the graph's learned
    /// motion matching nodes play.
    ///
    /// @param graph  An opened graph.
    /// @return The count; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetModelCount(const maniGraph* graph);

    /// Returns the identity of the learned model a slot names.
    ///
    /// @param graph  An opened graph.
    /// @param model  The slot.
    /// @return The model's identity; 0 past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetModelIdentity(const maniGraph* graph, uint32_t model);

    /// Returns the name a slot gives its learned model, its bytes inside
    /// the file.
    ///
    /// @param graph      An opened graph.
    /// @param model      The slot.
    /// @param lengthOut  Receives the name's length; 0 past the count, or
    /// for a name the bytes, changed since the open, place past the names.
    /// @return The name, not terminated, or NULL past the count or for
    /// such a name.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniGraph_GetModelName(const maniGraph* graph, uint32_t model,
                                                size_t* lengthOut);

    /// Returns the number of spring set slots the graph's spring nodes
    /// read.
    ///
    /// @param graph  An opened graph.
    /// @return The count; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetSpringSetCount(const maniGraph* graph);

    /// Returns the identity of the spring set a slot names.
    ///
    /// @param graph  An opened graph.
    /// @param slot   The slot.
    /// @return The set's identity; 0 past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetSpringSetIdentity(const maniGraph* graph, uint32_t slot);

    /// Returns the name a slot gives its spring set, its bytes inside the
    /// file.
    ///
    /// @param graph      An opened graph.
    /// @param slot       The slot.
    /// @param lengthOut  Receives the name's length; 0 past the count, or
    /// for a name the bytes, changed since the open, place past the names.
    /// @return The name, not terminated, or NULL past the count or for
    /// such a name.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniGraph_GetSpringSetName(const maniGraph* graph, uint32_t slot,
                                                    size_t* lengthOut);

    /// Returns the number of retargeting map slots the graph's clips play
    /// through: one for each map its clip slots name.
    ///
    /// @param graph  An opened graph.
    /// @return The count; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetRetargetMapCount(const maniGraph* graph);

    /// Returns the identity of the retargeting map a slot names.
    ///
    /// @param graph  An opened graph.
    /// @param slot   The slot.
    /// @return The map's identity; 0 past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetRetargetMapIdentity(const maniGraph* graph, uint32_t slot);

    /// Returns the identity of the graph's mirror map, which
    /// its mirror nodes mirror through.
    ///
    /// @param graph  An opened graph.
    /// @return The map's identity; 0 for a graph without one, or NULL.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetMirrorMapIdentity(const maniGraph* graph);

    /// Returns the identity of the skeleton a map slot's map takes poses
    /// from: the skeleton its clips are of, which binding needs.
    ///
    /// @param graph  An opened graph.
    /// @param slot   The slot.
    /// @return The source skeleton's identity; 0 past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint64_t maniGraph_GetRetargetMapSourceIdentity(const maniGraph* graph, uint32_t slot);

    /// Returns the map slot a clip slot plays through.
    ///
    /// @param graph  An opened graph.
    /// @param clip   The clip slot.
    /// @return The map slot; MANI_NO_TRACK for a clip of the graph's
    /// skeleton, past the count, or whose map slot the bytes, changed since
    /// the open, place past the maps.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetClipRetargetMap(const maniGraph* graph, uint32_t clip);

    /// Returns a node's kind: with its inputs and the output
    /// node, what a debugger draws the graph's tree from. Nodes are in
    /// order, each after its inputs, subgraphs inlined.
    ///
    /// @param graph  An opened graph.
    /// @param node   The node.
    /// @return Its kind; 0 for a NULL graph or past the count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API maniGraphNodeKind maniGraph_GetNodeKind(const maniGraph* graph, uint32_t node);

    /// Returns how many inputs a node has (a machine's are its states, a
    /// one-shot's its base and shot).
    ///
    /// @param graph  An opened graph.
    /// @param node   The node.
    /// @return The count; 0 for a NULL graph, past the count, or for
    /// inputs the bytes, changed since the open, place past the inputs.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetNodeInputCount(const maniGraph* graph, uint32_t node);

    /// Returns a node's input by its place among the node's inputs.
    ///
    /// @param graph  An opened graph.
    /// @param node   The node.
    /// @param input  The place, below maniGraph_GetNodeInputCount.
    /// @return The input node; MANI_GRAPH_NONE for a NULL graph, past a
    /// count, or for a node the bytes, changed since the open, place past
    /// the nodes.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetNodeInput(const maniGraph* graph, uint32_t node, uint32_t input);

    /// Returns the node whose pose a graph gives: its last.
    ///
    /// @param graph  An opened graph.
    /// @return The output node; MANI_GRAPH_NONE for NULL.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetOutputNode(const maniGraph* graph);

    /// Returns a node's place in the source it was built from: the builder
    /// orders nodes after their inputs, so a file's node may sit elsewhere
    /// than its source's (and its JSON text's) place; subgraphs' nodes are
    /// numbered after the source's, as the builder's refusals name them.
    ///
    /// @param graph  An opened graph.
    /// @param node   The node.
    /// @return The place; MANI_GRAPH_NONE for a NULL graph or past the
    /// count.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraph_GetNodeSourcePlace(const maniGraph* graph, uint32_t node);

    // A graph bound to its skeleton and clips, in caller memory: shared by
    // every instance of the graph, read only.
    typedef struct maniGraphBinding maniGraphBinding;

    // An instance of a bound graph, in caller memory: its parameters and
    // the state of its nodes.
    typedef struct maniGraphInstance maniGraphInstance;

#define MANI_GRAPH_BINDING_ALIGNMENT  8u
#define MANI_GRAPH_INSTANCE_ALIGNMENT 8u

    /// Returns the bytes a binding of the graph needs.
    ///
    /// @param graph  An opened graph.
    /// @return The size; 0 for a NULL graph.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniGraph_GetBindingSize(const maniGraph* graph);

    // What a graph binds to: its skeleton, and opened clips, motion
    // databases, learned models, spring sets, retargeting maps and the
    // maps' source skeletons in any order (others ignored); each list may
    // be NULL when its count is 0.
    typedef struct maniGraphAssets
    {
        const maniSkeleton* skeleton;
        const maniClip* const* clips;
        const maniMotionDatabase* const* databases;
        const maniLearnedModel* const* models;
        const maniSpringSet* const* springSets;
        uint32_t clipCount;
        uint32_t databaseCount;
        uint32_t modelCount;
        uint32_t springSetCount;
        const maniRetargetMap* const* retargetMaps;
        const maniSkeleton* const* sourceSkeletons;
        uint32_t retargetMapCount;
        uint32_t sourceSkeletonCount;
        const maniMirrorMap* mirrorMap;
    } maniGraphAssets;

    /// Binds a graph to its assets: each map slot to the retargeting map
    /// of its identity among the maps, made for the graph's skeleton, and
    /// to the map's source skeleton among the source skeletons; each clip
    /// slot to the clip of its identity among the clips, of the graph's
    /// skeleton (or its map's source) and of the kind the slot was built
    /// with; each database slot to the database of its
    /// identity among the databases, of the graph's skeleton, whose clips
    /// are the slots the graph lists for it and whose channels take the
    /// graph's query parameters; each model slot to the learned model of
    /// its identity among the models, of the graph's skeleton; each
    /// spring set slot to the spring set of its identity among the sets,
    /// of the graph's skeleton; a graph's mirror map to the assets' mirror
    /// map, of its identity. The graph and its assets must outlive the
    /// binding.
    ///
    /// @param graph       An opened graph.
    /// @param assets      The skeleton the graph was built against, and
    ///                    the clips, databases, models, spring sets, maps,
    ///                    source skeletons and mirror map.
    /// @param memory      At least maniGraph_GetBindingSize bytes,
    ///                    MANI_GRAPH_BINDING_ALIGNMENT-aligned.
    /// @param size        The memory's size.
    /// @param bindingOut  Receives the binding.
    /// @param unboundOut  Receives the first slot left unbound on failure:
    ///                    a clip slot, the graph's clip count plus a
    ///                    database slot, the clip and database counts
    ///                    plus a model slot, the clip, database and
    ///                    model counts plus a spring set slot, or those
    ///                    and the spring set count plus a map slot, or
    ///                    those and the map count for the mirror map
    ///                    (MANI_NO_TRACK otherwise). May be NULL.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL or
    /// misaligned argument, a list NULL with a count, a skeleton that is
    /// not the graph's, a slot no asset binds, or clips whose root motion
    /// names different bones (a mapped clip's naming the target bone
    /// that follows its own alone, none refused); `mani_errorCapacity` when the memory is too
    /// small.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniResult maniBindGraph(const maniGraph* graph,
                                                     const maniGraphAssets* assets, void* memory,
                                                     size_t size, maniGraphBinding** bindingOut,
                                                     uint32_t* unboundOut);

    /// Returns the bytes an instance of a bound graph needs.
    ///
    /// @param binding  A binding.
    /// @return The size; 0 for a NULL binding.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniGraphBinding_GetInstanceSize(const maniGraphBinding* binding);

    /// Makes an instance in caller memory: parameters at their defaults,
    /// every playhead at 0, nothing weighed until the first update. The
    /// instance holds no pointer into itself, so a `memcpy` of its bytes
    /// is a copy.
    ///
    /// @param binding      A binding, which must outlive the instance.
    /// @param memory       At least maniGraphBinding_GetInstanceSize bytes,
    ///                     MANI_GRAPH_INSTANCE_ALIGNMENT-aligned.
    /// @param size         The memory's size.
    /// @param instanceOut  Receives the instance.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL or
    /// misaligned argument; `mani_errorCapacity` when the memory is too
    /// small.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniResult maniInitGraphInstance(const maniGraphBinding* binding,
                                                             void* memory, size_t size,
                                                             maniGraphInstance** instanceOut);

    /// Sets a parameter: bool and trigger 0 or 1 (b), int (i) and float
    /// (f[0]) clamped to their bounds, the vectors (f) finite, a
    /// quaternion (f) normalized.
    ///
    /// @param instance   An instance.
    /// @param parameter  The parameter.
    /// @param type       Its type, as the graph declares it.
    /// @param value      The value.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument, a
    /// parameter past the count, a type that is not the parameter's, or a
    /// value out of form (not finite, a bool past 1, a quaternion of zero
    /// length; nothing changed).
    /// @par Thread safety
    /// Safe from any thread; the instance is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_SetParameter(maniGraphInstance* instance,
                                                                      uint32_t parameter,
                                                                      maniGraphParameterType type,
                                                                      maniGraphValue value);

    /// Sets a pose parameter to a pose's local transforms (copied).
    ///
    /// @param instance   An instance.
    /// @param parameter  A parameter of type maniGraphParameterPose.
    /// @param pose       A pose of the graph's skeleton, not a difference.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument, a
    /// parameter past the count or of another type, a pose parameter past
    /// the poses the binding counted (one the bytes, changed since the
    /// bind, made a pose), or a pose of another skeleton or a difference
    /// (nothing changed).
    /// @par Thread safety
    /// Safe from any thread; the instance and pose are used by one
    /// thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_SetPose(maniGraphInstance* instance,
                                                                 uint32_t parameter,
                                                                 const maniPose* pose);

    /// Reads a pose parameter's local transforms into a pose.
    ///
    /// @param instance   An instance.
    /// @param parameter  A parameter of type maniGraphParameterPose.
    /// @param poseOut    A pose of the graph's skeleton; it becomes a pose
    ///                   (not a difference), its model not current.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument, a
    /// parameter past the count or of another type, a pose parameter past
    /// the poses the binding counted (one the bytes, changed since the
    /// bind, made a pose), or a pose of another skeleton.
    /// @par Thread safety
    /// Safe from any thread; the instance and pose are used by one
    /// thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_GetPose(const maniGraphInstance* instance,
                                                                 uint32_t parameter,
                                                                 maniPose* poseOut);

    /// Reads a parameter's value.
    ///
    /// @param instance   An instance.
    /// @param parameter  The parameter.
    /// @param valueOut   Receives the value.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument or
    /// a parameter past the count.
    /// @par Thread safety
    /// Safe from any thread; the instance is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_GetParameter(
        const maniGraphInstance* instance, uint32_t parameter, maniGraphValue* valueOut);

    // What a node of an instance did in its last update, read
    // from the state the update keeps. Fields a kind has no use for are
    // MANI_GRAPH_NONE (words) or 0 (numbers).
    typedef struct maniGraphNodeView
    {
        // The node's kind.
        maniGraphNodeKind kind;
        // Its share of the output after the last update (0 for a node not
        // reached, and for every node before the first update): a blend's
        // inputs their weights, normalized unless direct; a mask's first
        // input the largest of its mask's weights over the bones and its
        // second the largest of one minus them, so the two need not sum to
        // 1; an additive node's base its own share and each layer its
        // layer's weight times it. A node reached along several paths sums
        // their shares and may pass 1.
        float weight;
        // A clip node's playhead in its clip and a motion matching node's
        // in its entry's clip, in seconds.
        double time;
        // A select's chosen input; a machine's current state (during a
        // transition, the state it leads to; the states it fades out keep
        // their weights as nodes); a one-shot's phase (0 idle, 1 fading in,
        // 2 playing, 3 fading out); a motion matching node's entry
        // (MANI_GRAPH_NONE before it has one).
        uint32_t current;
        // A machine's transition under way, by its place in priority
        // order.
        uint32_t transition;
        // How far along: a machine's fade under way and an inertialize
        // node's easing, its elapsed time over its duration (1 for a
        // duration of 0); a one-shot's weight.
        float progress;
        // 1 when the node's data failed in the last update or an
        // evaluation after it: a learned node whose model gave a value past
        // the float range, which held its last finite state or gave the
        // neutral pose; else 0.
        uint32_t failed;
    } maniGraphNodeView;

    /// Reads what a node of an instance did in its last update, for a
    /// debugger: its share of the output, playhead, current state and
    /// transition under way, and whether its data failed. Reads only; the
    /// update keeps nothing more for it.
    ///
    /// @param instance  An instance.
    /// @param node      The node.
    /// @param viewOut   The view.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument or a
    /// node past the count.
    /// @par Thread safety
    /// Safe from any thread; the instance is used by one thread at a time.
    /// It reads what the last update left, so it runs between updates, on
    /// the thread that updates or after handing the instance over.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_InspectNode(
        const maniGraphInstance* instance, uint32_t node, maniGraphNodeView* viewOut);

    /// Writes an instance's state as bytes that hold no pointer, to be
    /// restored into any instance of the same graph: its parameters, its
    /// nodes' state, its state machines' and one-shots', and its pose
    /// parameters' locals (the skeleton's bones), with the graph's
    /// identity. Call it with a NULL buffer and capacity 0 to measure.
    ///
    /// @param instance  An instance.
    /// @param bytesOut  Receives the state: at least capacity bytes; may
    ///                  be NULL when capacity is 0.
    /// @param capacity  The bytes bytesOut holds.
    /// @param sizeOut   Receives the state's size in bytes. May be NULL.
    /// @return `mani_success`; `mani_errorCapacity` when capacity is
    /// smaller than the state, with the size still written and nothing
    /// else; `mani_errorInvalid` for a NULL instance or a NULL buffer with
    /// a positive capacity.
    /// @par Thread safety
    /// Safe from any thread; the instance is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_Save(const maniGraphInstance* instance,
                                                              void* bytesOut, size_t capacity,
                                                              size_t* sizeOut);

    /// Restores a saved state, checked as external bytes: the graph's
    /// identity, the size, every parameter in form, every node's, state
    /// machine's and one-shot's state finite and in range, and every pose
    /// parameter's locals finite with rotations of length 1 within a
    /// thousandth. The instance's
    /// cursors start over (they cache nothing a pose depends on).
    ///
    /// @param instance  An instance of the graph the state was saved from.
    /// @param bytes     The state.
    /// @param size      Its size in bytes.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL argument;
    /// `mani_errorVersion` for a state saved by a release of another ABI
    /// version (MANI_ABI_VERSION) or of another state format version;
    /// `mani_errorFormat` with the offset of the first byte found wrong
    /// (the instance unchanged in either case).
    /// @par Thread safety
    /// Safe from any thread; the instance is used by one thread at a time.
    MANI_NODISCARD MANI_API maniFileResult maniGraphInstance_Restore(maniGraphInstance* instance,
                                                                     const void* bytes,
                                                                     size_t size);

// An event fires only from a clip node weighed past this.
#define MANI_GRAPH_EVENT_THRESHOLD 1e-5f

    // What an event of an update tells.
    typedef int32_t maniGraphEventKind;
    enum
    {
        // An event of one moment was passed, or a learned node's model
        // raised one.
        maniGraphEventPassed = 0,
        // An event that lasts (maniClipEvent's duration) began.
        maniGraphEventBegin = 1,
        // An event that lasts ended: every begin gets its end, also when
        // the clip is left, sought or loses its weight.
        maniGraphEventEnd = 2,
    };

    // An event a clip node passed, began or ended in an update, or one a
    // learned node's model raised.
    typedef struct maniGraphEvent
    {
        // The clip node, its clip slot and the event's index in the clip;
        // for a learned node, MANI_NO_TRACK and the index in its model.
        uint32_t node;
        uint32_t clip;
        uint32_t event;
        int32_t payload;
        uint64_t nameHash;
        // The node's effective weight and the event's time in its clip
        // (a learned node's: its time since it began); for a begin or an
        // end, where in the clip it began or ended.
        float weight;
        float time;
        // 1 passed forward, -1 backward; 0 for a begin or an end the
        // playhead did not pass: the node was left, sought, moved to
        // another place by its sync group or a match, or gained or lost
        // its weight.
        int32_t direction;
        maniGraphEventKind kind;
    } maniGraphEvent;

    /// Moves an instance through time: shares each node's weight down from
    /// the output (normalized blends, masks by their largest bone weight,
    /// additive layers by their weights, the selected input), moves every
    /// clip node's playhead by the step times its speed and the time
    /// scales above it (a seek whose trigger is set moving its playheads to
    /// its time instead, and consuming the trigger), moves learned nodes'
    /// states (stepped, at most MANI_GRAPH_LEARNED_MAX_STEPS steps an
    /// update, and projected), lists the events clip nodes and
    /// learned nodes' models weighed past MANI_GRAPH_EVENT_THRESHOLD give
    /// in node order, a node's as its playhead comes by them (at one place
    /// begins, then moments, then ends), and blends the clips' and learned
    /// nodes' root motion by the weights the output gives it (masks by
    /// their weight at the root motion bone, additive layers none).
    ///
    /// @param instance       An instance.
    /// @param delta          The step in seconds, finite, either sign.
    /// @param eventsOut      Receives up to capacity events. May be NULL
    ///                       with a capacity of 0.
    /// @param capacity       The events eventsOut holds.
    /// @param eventCountOut  Receives the true count, which may pass the
    ///                       capacity (saturating at UINT32_MAX). May be NULL.
    ///                       Written on success and on mani_errorFormat.
    /// @param rootMotionOut  Receives the update's root motion. May be NULL.
    ///                       Written on success and on mani_errorFormat.
    /// @return `mani_success`; `mani_errorFormat` when a learned node's
    /// model gave a value past the float range, or a root velocity whose
    /// move over the step passes it: the update completed for
    /// every node, the failing nodes held their last finite state (or stay
    /// without one) and gave no root motion or events,
    /// maniGraphInstance_InspectNode names them, and the events and root motion
    /// written are valid and finite (no misuse is counted: the model is
    /// data); `mani_errorInvalid` for a NULL instance, eventsOut NULL with a
    /// capacity, or a step not finite (nothing changed).
    /// @par Thread safety
    /// Safe from any thread; the instance is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_Update(
        maniGraphInstance* instance, float delta, maniGraphEvent* eventsOut, uint32_t capacity,
        uint32_t* eventCountOut, maniRootMove* rootMotionOut);

    /// Lists the events that last now: those that began and have not ended
    /// by the last update, in node order. A program that restored a saved
    /// state, or whose buffer was too small for an update's events, learns
    /// here what is under way.
    ///
    /// @param instance   An instance.
    /// @param eventsOut  Receives up to capacity events, each a begin with
    ///                   direction 0 and the playhead as its time. May be
    ///                   NULL with a capacity of 0.
    /// @param capacity   The events eventsOut holds.
    /// @param countOut   Receives the true count, which may pass the
    ///                   capacity.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL instance or
    /// countOut, or eventsOut NULL with a capacity.
    /// @par Thread safety
    /// Safe from any thread; the instance is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult
    maniGraphInstance_GetLastingEvents(const maniGraphInstance* instance, maniGraphEvent* eventsOut,
                                       uint32_t capacity, uint32_t* countOut);

    // What a graph asks of its clips and they do not have.
    typedef int32_t maniGraphGapKind;
    enum
    {
        // A transition waits for an event that no clip beneath its state
        // has (from any state: beneath none), so it never fires by itself.
        maniGraphGapEvent = 0,
        // The clips of a sync group carry markers, but no name that all of
        // them have, or one does not repeat: the group keeps in step by
        // phase.
        maniGraphGapMarkers = 1,
        // A transition waits for its state to finish, and every clip
        // beneath the state repeats, so it never does.
        maniGraphGapFinish = 2,
    };

    typedef struct maniGraphGap
    {
        maniGraphGapKind kind;
        // A transition's state machine (its node), the state it
        // leaves (MANI_GRAPH_ANY_STATE for any) and the one it leads to;
        // MANI_GRAPH_NONE for markers.
        uint32_t node;
        uint32_t from;
        uint32_t to;
        // The markers' sync group; MANI_GRAPH_NONE for a transition.
        uint32_t syncGroup;
        uint32_t reserved;
        // The event's name; 0 for the others.
        uint64_t nameHash;
    } maniGraphGap;

    /// Lists what a graph asks of the clips bound to it and they do not
    /// have. None is an error, and the graph plays; but such a transition can
    /// never fire as written, and where no other leaves the state a
    /// character stays there. Ask when clips are paired with a graph, in a
    /// tool or as they are loaded, before a player sees it.
    ///
    /// @param binding   A binding.
    /// @param gapsOut   Receives up to capacity gaps: the transitions' in
    ///                  the file's order, then the sync groups'. May be
    ///                  NULL with a capacity of 0.
    /// @param capacity  The gaps gapsOut holds.
    /// @param countOut  Receives the true count, which may pass the
    ///                  capacity.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL binding or
    /// countOut, or gapsOut NULL with a capacity.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_NODISCARD MANI_API maniResult maniGraphBinding_GetGaps(const maniGraphBinding* binding,
                                                                maniGraphGap* gapsOut,
                                                                uint32_t capacity,
                                                                uint32_t* countOut);

    /// Lets an instance go on where another stands whose graph differs only
    /// in its clips (maniGraph_GetStructureIdentity): a sword's clips to a
    /// bow's, in the same states. Parameters, state machines and their
    /// transitions under way, one-shots, springs and pose parameters are as
    /// they were. A clip that both graphs hold in a slot plays on; another
    /// one stands as far through as the old one stood, by its share of the
    /// length. The instance left is not changed.
    ///
    /// Events that last in a clip left end, listed here in node order with
    /// direction 0; those the new clip stands in begin with the next update.
    /// A transition that waits for an event the new clips have not waits on:
    /// maniGraphBinding_GetGaps tells of one when the clips are paired.
    ///
    /// @param instance     The instance that goes on; what it held is lost.
    /// @param from         The instance it goes on from, another one.
    /// @param easeSeconds  How long the graph's inertialize nodes with weight ease
    ///                     the change, each over what it reads; 0 for a change
    ///                     at once, as in a graph without one.
    /// @param eventsOut    Receives up to capacity events. May be NULL with
    ///                     a capacity of 0.
    /// @param capacity     The events eventsOut holds.
    /// @param countOut     Receives the true count, which may pass the
    ///                     capacity. May be NULL.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL instance, one
    /// and the same, graphs that differ in more than their clips (a node, a
    /// parameter, a name, the skeleton, a motion database, a learned model,
    /// a spring set or a mirror map), seconds below 0 or not finite, or
    /// eventsOut NULL with a capacity (nothing changed).
    /// @par Thread safety
    /// Safe from any thread; each instance is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_Continue(
        maniGraphInstance* instance, const maniGraphInstance* from, float easeSeconds,
        maniGraphEvent* eventsOut, uint32_t capacity, uint32_t* countOut);

#define MANI_GRAPH_SCRATCH_ALIGNMENT 32u

    /// Returns the bytes of the scratch an evaluation of a bound graph's
    /// instances needs: a pose per slot, room for one node's layers and,
    /// with map slots, for carrying one clip's pose (two poses of the
    /// largest source skeleton, a pose of the graph's and the transfer's
    /// scratch).
    /// One scratch serves any number of instances, one at a time.
    ///
    /// @param binding  A binding.
    /// @return The size; 0 for a NULL binding.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniGraphBinding_GetScratchSize(const maniGraphBinding* binding);

    /// Writes an instance's pose as its last update weighed it: each node
    /// of weight above 0, in order, into its slot (a clip sampled at its
    /// playhead through its cursor; a learned node's model decompressed
    /// at its state, taking the hidden values its last update kept when
    /// the two states' bytes are equal: maniGraphInstance_Update writes that
    /// cache, the evaluation only reads it; blends, masks and additive
    /// layers by the blending functions over their weighed inputs; a
    /// select, time scale or seek passing its input on), then the
    /// output's. The rest pose before the first update.
    ///
    /// The pose's model matrices stay as last composed and are no longer
    /// current (maniPose_IsModelCurrent), so the last frame's can still be
    /// read; where the output has no weight yet, as before the first
    /// update, the pose is set to the rest with its matrices
    /// (maniPose_SetRest).
    ///
    /// @param instance  An instance.
    /// @param scratch   At least maniGraphBinding_GetScratchSize bytes,
    ///                  MANI_GRAPH_SCRATCH_ALIGNMENT-aligned, used by one
    ///                  thread at a time.
    /// @param size      The scratch's size.
    /// @param poseOut   A pose of the graph's skeleton.
    /// @return `mani_success`; `mani_errorFormat` when a learned node's
    /// model gave a value past the float range: the evaluation completed,
    /// that node gave the neutral pose, maniGraphInstance_InspectNode names it, and
    /// the pose written is valid and finite (no misuse is counted);
    /// `mani_errorInvalid` for a NULL or misaligned argument or a pose of
    /// another skeleton; `mani_errorCapacity` when the scratch is too
    /// small.
    /// @par Thread safety
    /// Safe from any thread; the instance, scratch and pose are used by
    /// one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_Evaluate(maniGraphInstance* instance,
                                                                  void* scratch, size_t size,
                                                                  maniPose* poseOut);

    // A subset plan: bones of a binding's skeleton to evaluate,
    // closed under what writing them reads; the caller's memory, made by
    // maniPlanGraphSubset.
    typedef struct maniGraphSubset maniGraphSubset;

    // A subset plan's memory alignment.
#define MANI_GRAPH_SUBSET_ALIGNMENT 8u

    /// Returns the bytes a subset plan of a binding takes, whatever its
    /// bones.
    ///
    /// @param binding  A binding.
    /// @return The size; 0 for a NULL binding.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniGraphBinding_GetSubsetSize(const maniGraphBinding* binding);

    /// Plans the evaluation of some bones (a server's hit-test bones, a
    /// distant crowd's level of detail): the bones listed, every ancestor
    /// of them, and every bone the graph's nodes read to write them, to a
    /// fixed point: under a mirror map each planned bone's partner; for an
    /// IK node writing a planned bone its chain; for a spring node its
    /// set's joints, tails, colliders' bones and centers; for a full-body
    /// node its paths from its top to its effectors. A node of these kinds
    /// writing no planned bone does not run under the plan. Made once,
    /// used by any instance of the binding.
    ///
    /// @param binding  A binding.
    /// @param bones    The bones, strictly increasing; may be NULL when
    ///                 count is 0.
    /// @param count    How many.
    /// @param memory   At least maniGraphBinding_GetSubsetSize bytes,
    ///                 MANI_GRAPH_SUBSET_ALIGNMENT-aligned.
    /// @param size     The memory's size.
    /// @param planOut  The plan, in memory.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL or misaligned
    /// argument, bones out of range or not increasing;
    /// `mani_errorCapacity` when the memory is too small.
    /// @par Thread safety
    /// Safe from any thread; the memory is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPlanGraphSubset(const maniGraphBinding* binding,
                                                           const uint32_t* bones, uint32_t count,
                                                           void* memory, size_t size,
                                                           maniGraphSubset** planOut);

    /// Returns the bones a plan evaluates and writes: the listed bones,
    /// their ancestors and what the graph's nodes read to write them,
    /// strictly increasing.
    ///
    /// @param plan      A plan.
    /// @param countOut  Their count; 0 for a NULL plan.
    /// @return The bones, in the plan's memory; NULL for a NULL plan.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const uint32_t* maniGraphSubset_GetBones(const maniGraphSubset* plan,
                                                      uint32_t* countOut);

    /// Writes the plan's bones (maniGraphSubset_GetBones: with the listed ones'
    /// ancestors, so their model pass is right) of an instance's pose as
    /// maniGraphInstance_Evaluate writes them, bit for bit, computing no more than
    /// the plan needs; every other bone is left as it was. A node of a
    /// kind that writes bones from others and writes no planned bone
    /// passes its input on (a spring set not stepped).
    ///
    /// An inertialization keeps the last output of every bone outside the
    /// plan. A jump in an update whose evaluation computes the bone again
    /// starts from that output, without speed; a bone that never had an
    /// output, and one that joins while a jump it was left out of is eased,
    /// takes its input as it is. A bone evaluated in each of the two updates
    /// before a jump has its speed, as in a whole evaluation. Of several
    /// evaluations in one update the first counts: it takes the jump, for
    /// the bones it computes, and a bone only a later one computes has no
    /// speed in the next update.
    ///
    /// A turn limit node steps the planned bones only, the others turning
    /// from what they last had when an evaluation next computes them.
    /// Retargeted clips are transferred whole.
    ///
    /// @param instance  An instance.
    /// @param plan      A plan of the instance's binding.
    /// @param scratch   As maniGraphInstance_Evaluate's.
    /// @param size      The scratch's size.
    /// @param pose      A pose of the graph's skeleton.
    /// @return As maniGraphInstance_Evaluate; `mani_errorInvalid` also for a NULL
    /// plan or one of another binding.
    /// @par Thread safety
    /// Safe from any thread; the instance, scratch and pose are used by
    /// one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniGraphInstance_EvaluateSubset(maniGraphInstance* instance,
                                                                        const maniGraphSubset* plan,
                                                                        void* scratch, size_t size,
                                                                        maniPose* pose);

    // A curves plan: float tracks of a binding's clips, by name, to blend
    // as the graph blends their poses; the caller's memory, made by
    // maniPlanGraphCurves.
    typedef struct maniGraphCurves maniGraphCurves;

    // A curves plan's memory alignment.
#define MANI_GRAPH_CURVES_ALIGNMENT 8u

    /// Returns the bytes a curves plan of a binding takes for a number of
    /// curves.
    ///
    /// @param binding  A binding.
    /// @param count    How many curves.
    /// @return The size; 0 for a NULL binding and a count whose size
    /// overflows.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniGraphBinding_GetCurvesSize(const maniGraphBinding* binding, uint32_t count);

    /// Plans the evaluation of curves: the float tracks of these names
    /// (a facial expression's weights, a material's or a light's field,
    /// any value a clip animates) in each clip the binding binds, found
    /// once. Made once, used by any instance of the binding; a clip without
    /// a track of a name gives that curve 0.
    ///
    /// @param binding    A binding.
    /// @param names      Each curve's name, its UTF-8 bytes; a name may be
    ///                   NULL when its length is 0. The array may be NULL
    ///                   when count is 0.
    /// @param lengths    Each name's length in bytes; may be NULL when
    ///                   count is 0.
    /// @param count      How many curves.
    /// @param memory     At least maniGraphBinding_GetCurvesSize bytes,
    ///                   MANI_GRAPH_CURVES_ALIGNMENT-aligned.
    /// @param size       The memory's size.
    /// @param curvesOut  The plan, in memory.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL or misaligned
    /// argument; `mani_errorCapacity` when the memory is too small, or when
    /// the curves' scratch would not fit a size_t.
    /// @par Thread safety
    /// Safe from any thread; the memory is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPlanGraphCurves(const maniGraphBinding* binding,
                                                           const char* const* names,
                                                           const size_t* lengths, uint32_t count,
                                                           void* memory, size_t size,
                                                           maniGraphCurves** curvesOut);

    /// Returns how many curves a plan evaluates.
    ///
    /// @param curves  A plan.
    /// @return The count; 0 for a NULL plan.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API uint32_t maniGraphCurves_GetCount(const maniGraphCurves* curves);

    /// Returns the scratch bytes maniGraphInstance_EvaluateCurves takes
    /// with a plan.
    ///
    /// @param curves  A plan.
    /// @return The size; 0 for a NULL plan or one of no curves.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API size_t maniGraphCurves_GetScratchSize(const maniGraphCurves* curves);

    /// Evaluates a plan's curves as the instance's last update left the
    /// graph, the values maniGraphInstance_Evaluate's pose goes with: each
    /// node of weight above 0, in order, a clip or matching node sampling
    /// its clip's tracks at its playhead as maniClip_SampleFloats does
    /// (a mapped clip's own tracks; a mirrored entry's as they are), and
    /// the rest from their inputs of weight above 0:
    /// - a blend, blend space or state machine: its inputs at the weights
    ///   its pose takes, in order, each times 1 / their total (of
    ///   MANI_BLEND_THRESHOLD when the total is under it), summed from 0;
    /// - a one-shot: the shot at its weight, then the base at 1 less it;
    /// - a mask: its inside input's, or its outside one's without it;
    /// - an additive node: its base's, then each layer's times its weight,
    ///   added in order;
    /// - a selector: its selected input's;
    /// - a learned or pose node: 0;
    /// - any other node: its input's.
    /// A node or input without values gives 0, as does a graph whose output
    /// has weight 0. The instance is not changed, so curves and the pose
    /// may be evaluated in either order.
    ///
    /// @param instance   An instance.
    /// @param curves     A plan of the instance's binding.
    /// @param scratch    At least maniGraphCurves_GetScratchSize bytes,
    ///                   4-byte aligned; may be NULL when that is 0.
    /// @param size       The scratch's size.
    /// @param valuesOut  A value per curve, in the plan's order; may be
    ///                   NULL for a plan of no curves.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL or misaligned
    /// argument or a plan of another binding; `mani_errorCapacity` when the
    /// scratch is too small.
    /// @par Thread safety
    /// Safe from any thread; the instance, scratch and values are used by
    /// one thread at a time.
    MANI_NODISCARD MANI_API maniResult
    maniGraphInstance_EvaluateCurves(maniGraphInstance* instance, const maniGraphCurves* curves,
                                     void* scratch, size_t size, float* valuesOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_ANIM_GRAPH_H
