// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Inertialize nodes' words: a node's data words read and
// checked on open, and its block in an instance (flags, clocks, the
// pending request, its last two outputs and the capture) read, written,
// reset and checked when a saved state restores it.

#ifndef MAUL_ANIM_SRC_GRAPH_INERTIA_H
#define MAUL_ANIM_SRC_GRAPH_INERTIA_H

#include "graph_file.h"
#include "pose_memory.h"
#include "vecmath.h"

#include "maul-anim/graph.h"

#include <stdbool.h>
#include <stdint.h>

// A node's data words.
enum
{
    maniGraphInertiaTrigger = 0,
    maniGraphInertiaMethod = 1,
    maniGraphInertiaDurationScalar = 2,
    maniGraphInertiaStopTime = 4,
    maniGraphInertiaGlideTime = 5,
    maniGraphInertiaMaxSpeed = 6,
    maniGraphInertiaBlock = 7,
};

// A block's header words, and its flags.
enum
{
    maniGraphInertiaFlags = 0,
    maniGraphInertiaSerial = 1,
    maniGraphInertiaStep = 2,
    maniGraphInertiaElapsed = 3,
    maniGraphInertiaDuration = 4,
    maniGraphInertiaPending = 5,
    maniGraphInertiaLastSerial = 6,
    maniGraphInertiaLastStep = 7,
    maniGraphInertiaPrevSerial = 8,
};

enum
{
    maniGraphInertiaActive = 1,
    maniGraphInertiaLastKept = 2,
    maniGraphInertiaPrevKept = 4,
    // The last output in the second history, the one before in the first.
    maniGraphInertiaLastSecond = 8,
};

// A block: the header's ten words (flags, its update count, this
// update's step, the elapsed and requested seconds, the pending request,
// +inf for none, the last output's count and step, the one before's
// count, a zero word; binary32 for seconds), two histories laid out as a
// pose's locals (groups of eight bones, each component of the eight
// together), so keeping an output is one copy, then each bone's capture.
// Inertialization's per channel (translation, rotation, scale): a unit
// direction or axis, the offset's magnitude or angle, its speed and its
// duration (18 words). Dead blending's: the last output (10), its speeds
// per axis (translation, the rotation's scaled axis-angle, the scale's
// logarithm: 9), the seconds they last (9) and the input's rotation as last
// blended to, whose sign says by which side (4).
#define MANI_GRAPH_INERTIA_HEADER 10u
#define MANI_GRAPH_INERTIA_HISTORY(bones)                                                          \
    (((bones) + MANI_POSE_GROUP_BONES - 1u) / MANI_POSE_GROUP_BONES * MANI_POSE_GROUP_BONES *      \
     MANI_POSE_COMPONENTS)
#define MANI_GRAPH_INERTIA_CAPTURE_WORDS(method) ((method) != 0 ? 32u : 18u)
#define MANI_GRAPH_INERTIA_BLOCK(bones, method)                                                    \
    (MANI_GRAPH_INERTIA_HEADER + 2u * MANI_GRAPH_INERTIA_HISTORY(bones) +                          \
     MANI_GRAPH_INERTIA_CAPTURE_WORDS(method) * (bones))

// An inertialize node as its words give it, and the bones a subset plans
// (list NULL for every bone). Captures, easing and the kept output touch
// only those: the others of their groups are not computed, and hold in a
// pose whatever the caller's scratch did.
typedef struct maniGraphInertia
{
    uint32_t bones;
    uint32_t method;
    float stopTime;
    float glideTime;
    float maxSpeed;
    const uint32_t* list;
    uint32_t listed;
} maniGraphInertia;

// The fastest dead blending lets a bone turn and change its scale; anything
// faster is a jump between two poses (a key that pops, a cut), not a
// motion to carry on, and has no speed. Per second, so that a motion meets
// the same limit at any step. Turning: 80 radians, over 12 turns; in the
// clips measured bones turn at up to 58. Scale: a factor of e^10, a
// judgement, as only one of the clips animates scale, by e^1.1.
#define MANI_GRAPH_MOST_TURN 80.0f
#define MANI_GRAPH_MOST_LOG  10.0f

// The fastest it lets a bone move: the node's maxSpeed, as the unit is the
// host's, or where it names none a speed that keeps the pose a number.
float maniGraphMostLength(const maniGraphInertia* node);

// The count of the bones evaluated, and the k-th of them.
static inline uint32_t maniGraphInertiaBones(const maniGraphInertia* node)
{
    return node->list != NULL ? node->listed : node->bones;
}

static inline uint32_t maniGraphInertiaBone(const maniGraphInertia* node, uint32_t k)
{
    return node->list != NULL ? node->list[k] : k;
}

// The node whose data words begin at data, of g's bones.
maniGraphInertia maniGraphInertiaOf(const maniGraph* g, uint32_t data);

float maniGraphInertiaGet(const uint32_t* block, uint32_t at);
void maniGraphInertiaSet(uint32_t* block, uint32_t at, float value);

// A bone's ten components: translation, rotation, scale.
typedef struct maniGraphTrs
{
    maniVec3 t;
    maniQuat r;
    maniVec3 s;
} maniGraphTrs;

// A bone's transform read from or written to its pose slot (a group's
// lane), kept in a block at word at (ten words), or held in a history
// whose first word is at (bone b's lane).
maniGraphTrs maniGraphTrsRead(const float* slot);
void maniGraphTrsWrite(float* slot, maniGraphTrs x);
maniGraphTrs maniGraphTrsKept(const uint32_t* block, uint32_t at);
void maniGraphTrsKeep(uint32_t* block, uint32_t at, maniGraphTrs x);
maniGraphTrs maniGraphTrsHeld(const uint32_t* block, uint32_t at, uint32_t b);
void maniGraphTrsHold(uint32_t* block, uint32_t at, uint32_t b, maniGraphTrs x);

// Whether a kept output or a dead blending's capture is none: all zero,
// whose rotation no output has.
MANI_NODISCARD static inline bool maniGraphTrsNone(maniGraphTrs x)
{
    return x.r.x == 0.0f && x.r.y == 0.0f && x.r.z == 0.0f && x.r.w == 0.0f;
}

// Bone b's last output and the one before it, the last again where it has
// no speed to take from the two; false when it never had an output.
MANI_NODISCARD bool maniGraphInertiaOutputs(const uint32_t* block, const maniGraphInertia* node,
                                            uint32_t b, maniGraphTrs* last, maniGraphTrs* before);

// Whether bone b, in a walk of the bones from 0 with *k at 0, is one of
// those evaluated.
MANI_NODISCARD static inline bool maniGraphInertiaTakes(const maniGraphInertia* node, uint32_t b,
                                                        uint32_t* k)
{
    if (node->list == NULL)
    {
        return true;
    }
    bool takes = *k < node->listed && node->list[*k] == b;
    *k += takes ? 1u : 0u;
    return takes;
}

// The first word of the history holding the last output (last true) or
// the one before, as the flags say.
static inline uint32_t maniGraphInertiaHistory(const uint32_t* block, uint32_t bones, bool last)
{
    bool second = (block[maniGraphInertiaFlags] & maniGraphInertiaLastSecond) != 0;
    return MANI_GRAPH_INERTIA_HEADER + (second == last ? MANI_GRAPH_INERTIA_HISTORY(bones) : 0u);
}

// Bone b's capture's first word.
static inline uint32_t maniGraphInertiaCapture(const maniGraphInertia* node, uint32_t b)
{
    return MANI_GRAPH_INERTIA_HEADER + 2u * MANI_GRAPH_INERTIA_HISTORY(node->bones) +
           MANI_GRAPH_INERTIA_CAPTURE_WORDS(node->method) * b;
}

// Nothing kept, nothing pending, inactive, its count at 0.
void maniGraphResetInertia(uint32_t* block, const maniGraphInertia* node);

// The first wrong word of a saved block of the node (little-endian words
// at bytes), or UINT32_MAX.
uint32_t maniGraphSavedInertiaValid(const uint8_t* bytes, const maniGraphInertia* node);

// The first wrong of a node's carry settings (stop 0, glide 1, greatest
// speed 2) or UINT32_MAX: dead blending's times in carry_blend.h's ranges
// and its speed finite and not negative, inertialization's all 0.
uint32_t maniGraphCarryValid(const maniGraphInertia* node);

// The first wrong data word of the inertialize node whose words begin at
// data and whose block starts at block, or UINT32_MAX.
uint32_t maniGraphInertiaValid(const maniGraph* g, uint32_t data, uint32_t block);

#endif // MAUL_ANIM_SRC_GRAPH_INERTIA_H
