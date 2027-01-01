// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A graph file's view: every section checked once as hostile
// input, then read in place.

#include "maul-anim/graph.h"

#include "bytes.h"
#include "container.h"
#include "fpenv.h"
#include "graph_file.h"
#include "graph_nodes.h"
#include "invariant.h"
#include "text.h"

#include "maul-anim/base.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

uint32_t maniGraphDataWords(uint32_t kind, uint32_t inputCount)
{
    switch (kind)
    {
    case maniGraphNodeClip:
        return MANI_GRAPH_CLIP_WORDS;
    case maniGraphNodeBlend:
        return 1 + 2 * inputCount;
    case maniGraphNodeMask:
        return MANI_GRAPH_MASK_WORDS;
    case maniGraphNodeAdditive:
        return inputCount > 0 ? 2 * (inputCount - 1) : 0;
    case maniGraphNodeSelect:
        return MANI_GRAPH_SELECT_WORDS;
    case maniGraphNodeTimeScale:
        return MANI_GRAPH_TIME_SCALE_WORDS;
    case maniGraphNodeSeek:
        return MANI_GRAPH_SEEK_WORDS;
    case maniGraphNodePose:
        return MANI_GRAPH_POSE_WORDS;
    case maniGraphNodeInertialize:
        return MANI_GRAPH_INERTIA_WORDS;
    case maniGraphNodeSpring:
        return MANI_GRAPH_SPRING_WORDS;
    case maniGraphNodeTurnLimit:
        return MANI_GRAPH_TURN_WORDS;
    case maniGraphNodeTwoBone:
        return MANI_GRAPH_TWO_BONE_WORDS;
    case maniGraphNodeAim:
        return MANI_GRAPH_AIM_WORDS;
    case maniGraphNodeFeet:
        return MANI_GRAPH_FEET_WORDS;
    case maniGraphNodeModify:
        return MANI_GRAPH_MODIFY_WORDS;
    case maniGraphNodeFootLock:
        return MANI_GRAPH_FOOT_LOCK_WORDS;
    case maniGraphNodeBlendSpace1D:
    case maniGraphNodeBlendSpaceBands:
        return MANI_GRAPH_SPACE_WORDS + 2 * inputCount;
    case maniGraphNodeBlendSpaceTriangles:
        return inputCount >= 3 ? MANI_GRAPH_SPACE_WORDS + 2 * inputCount +
                                     3 * MANI_GRAPH_MAX_TRIANGLES(inputCount)
                               : 0;
    default:
        return 0;
    }
}

uint32_t maniGraphInputRange(uint32_t kind, uint32_t* minOut)
{
    switch (kind)
    {
    case maniGraphNodeClip:
    case maniGraphNodeMatch:
    case maniGraphNodeLearned:
    case maniGraphNodePose:
        *minOut = 0;
        return 0;
    case maniGraphNodeMask:
    case maniGraphNodeOneShot:
        *minOut = 2;
        return 2;
    case maniGraphNodeAdditive:
        *minOut = 2;
        return MANI_MAX_GRAPH_INPUTS;
    case maniGraphNodeBlend:
    case maniGraphNodeSelect:
        *minOut = 1;
        return MANI_MAX_GRAPH_INPUTS;
    case maniGraphNodeTimeScale:
    case maniGraphNodeSeek:
    case maniGraphNodeMirror:
    case maniGraphNodeInertialize:
    case maniGraphNodeSpring:
    case maniGraphNodeTurnLimit:
    case maniGraphNodeTwoBone:
    case maniGraphNodeAim:
    case maniGraphNodeCcd:
    case maniGraphNodeFabrik:
    case maniGraphNodeBodyXpbd:
    case maniGraphNodeBodySdls:
    case maniGraphNodeFeet:
    case maniGraphNodeModify:
    case maniGraphNodeFootLock:
        *minOut = 1;
        return 1;
    case maniGraphNodeBlendSpace1D:
    case maniGraphNodeBlendSpaceBands:
        *minOut = 1;
        return MANI_MAX_GRAPH_SPACE_POINTS;
    case maniGraphNodeBlendSpaceTriangles:
        *minOut = 3;
        return MANI_MAX_GRAPH_SPACE_POINTS;
    case maniGraphNodeMachine:
        *minOut = 1;
        return MANI_MAX_GRAPH_INPUTS;
    default:
        *minOut = 1;
        return 0;
    }
}

uint64_t maniGraphComputeIdentity(const uint8_t* const* sections, const uint64_t* sizes)
{
    uint64_t hash = MANI_HASH_INIT;
    for (uint32_t i = 0; i < MANI_GRAPH_SECTIONS; ++i)
    {
        hash = maniHashBytes(hash, sections[i], sizes[i]);
    }
    return hash;
}

// The identity of a graph without its clips: every section but the maps
// that carry them, the header but its count of maps (its last word), and
// of a clip slot its name and flags.
static uint64_t StructureOf(const uint8_t* const* sections, const uint64_t* sizes)
{
    uint64_t hash = maniHashBytes(MANI_HASH_INIT, sections[0], MANI_GRAPH_HEADER_SIZE - 4u);
    for (uint32_t tag = maniGraphTagParameters; tag <= MANI_GRAPH_SECTIONS; ++tag)
    {
        if (tag != maniGraphTagClips && tag != maniGraphTagMaps)
        {
            hash = maniHashBytes(hash, sections[tag - 1u], sizes[tag - 1u]);
        }
    }
    for (uint64_t at = 0; at < sizes[maniGraphTagClips - 1]; at += MANI_GRAPH_CLIP_SIZE)
    {
        hash = maniHashBytes(hash, sections[maniGraphTagClips - 1] + at + 8, 20);
    }
    return hash;
}

static maniFileResult Fail(uint64_t offset)
{
    return (maniFileResult){mani_errorFormat, 0, offset};
}

static const maniFileResult kOk = {mani_success, 0, 0};

typedef struct Sections
{
    const uint8_t* data[MANI_GRAPH_SECTIONS];
    uint64_t sizes[MANI_GRAPH_SECTIONS];
    uint64_t at[MANI_GRAPH_SECTIONS];
    // Where each one's size is in the table; the section count for an
    // absent one.
    uint64_t entry[MANI_GRAPH_SECTIONS];
} Sections;

static const uint8_t kEmpty = 0;

static maniFileResult LoadSections(const maniContainer* c, Sections* s)
{
    for (uint32_t i = 0; i < MANI_GRAPH_SECTIONS; ++i)
    {
        s->data[i] = &kEmpty;
        s->sizes[i] = 0;
        s->at[i] = 0;
        s->entry[i] = 12;
    }
    for (uint32_t i = 0; i < c->sectionCount; ++i)
    {
        uint64_t entryAt = MANI_CONTAINER_HEADER_SIZE + (uint64_t)i * MANI_CONTAINER_ENTRY_SIZE;
        const uint8_t* entry = c->bytes + entryAt;
        uint32_t tag = maniLoadU32(entry);
        // The container keeps tags from 1 to the last.
        MANI_ASSERT(tag >= 1 && tag <= MANI_GRAPH_SECTIONS);
        uint64_t size = maniLoadU64(entry + 16);
        // The container refuses an empty entry: an empty section is left out.
        MANI_ASSERT(size > 0);
        uint64_t offset = maniLoadU64(entry + 8);
        // maniOpenContainer took only sections inside the file.
        MANI_ASSERT(offset <= c->size && size <= c->size - offset);
        s->data[tag - 1] = c->bytes + offset;
        s->sizes[tag - 1] = size;
        s->at[tag - 1] = offset;
        s->entry[tag - 1] = entryAt + 16;
    }
    return kOk;
}

static float LoadF32(const uint8_t* p)
{
    float v = 0.0f;
    memcpy(&v, p, sizeof v);
    return v;
}

// The header's counts, each within its limit; the offset of the first
// wrong one.
static maniFileResult CheckHeader(const Sections* s, maniGraph* g)
{
    if (s->sizes[0] != MANI_GRAPH_HEADER_SIZE)
    {
        return Fail(s->entry[0]);
    }
    const uint8_t* h = s->data[0];
    uint64_t at = s->at[0];
    uint32_t counts[14];
    for (uint32_t k = 0; k < 14; ++k)
    {
        counts[k] = maniLoadU32(h + 8 + 4 * k);
    }
    // Bones, parameters, nodes, inputs, data words, clips, sync groups,
    // masks, slots, databases, database clips, models, spring sets and
    // maps.
    const uint32_t lows[14] = {1, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0};
    const uint32_t highs[14] = {MANI_MAX_BONES,
                                MANI_MAX_GRAPH_PARAMETERS,
                                MANI_MAX_GRAPH_NODES,
                                MANI_MAX_GRAPH_NODES * MANI_MAX_GRAPH_INPUTS,
                                UINT32_MAX,
                                MANI_MAX_GRAPH_CLIPS,
                                MANI_MAX_GRAPH_SYNC_GROUPS,
                                MANI_MAX_GRAPH_NODES,
                                MANI_MAX_GRAPH_NODES,
                                MANI_MAX_GRAPH_DATABASES,
                                MANI_MAX_GRAPH_DATABASES * MANI_MAX_GRAPH_CLIPS,
                                MANI_MAX_GRAPH_MODELS,
                                MANI_MAX_GRAPH_SPRING_SETS,
                                MANI_MAX_GRAPH_RETARGET_MAPS};
    for (uint32_t k = 0; k < 14; ++k)
    {
        if (counts[k] < lows[k] || counts[k] > highs[k])
        {
            return Fail(at + 8 + 4 * k);
        }
    }
    memset(g, 0, sizeof *g);
    g->skeletonIdentity = maniLoadU64(h);
    g->skeletonBoneCount = counts[0];
    g->parameterCount = counts[1];
    g->nodeCount = counts[2];
    g->inputCount = counts[3];
    g->dataWords = counts[4];
    g->clipCount = counts[5];
    g->syncGroupCount = counts[6];
    g->maskCount = counts[7];
    g->slotCount = counts[8];
    g->databaseCount = counts[9];
    g->databaseClipCount = counts[10];
    g->modelCount = counts[11];
    g->springSetCount = counts[12];
    g->mapCount = counts[13];
    return kOk;
}

// Every section of the size the header's counts give.
static maniFileResult CheckSizes(const Sections* s, maniGraph* g)
{
    // Sections 2 to 10, then 12 to 14; the names' size is free, the
    // mirror's below.
    const uint64_t sizes[MANI_GRAPH_SECTIONS - 3] = {
        (uint64_t)g->parameterCount * MANI_GRAPH_PARAMETER_SIZE,
        (uint64_t)g->nodeCount * MANI_GRAPH_NODE_SIZE,
        4 * (uint64_t)g->inputCount,
        4 * (uint64_t)g->dataWords,
        (uint64_t)g->clipCount * MANI_GRAPH_CLIP_SIZE,
        (uint64_t)g->syncGroupCount * MANI_GRAPH_SYNC_GROUP_SIZE,
        4 * (uint64_t)g->maskCount * g->skeletonBoneCount,
        (uint64_t)g->databaseCount * MANI_GRAPH_DATABASE_SIZE,
        4 * (uint64_t)g->databaseClipCount,
        (uint64_t)g->modelCount * MANI_GRAPH_MODEL_SIZE,
        (uint64_t)g->springSetCount * MANI_GRAPH_SPRING_SET_SIZE,
        (uint64_t)g->mapCount * MANI_GRAPH_MAP_SIZE,
    };
    for (uint32_t k = 0; k < MANI_GRAPH_SECTIONS - 3; ++k)
    {
        uint32_t section = k < 9 ? k + 1 : k + 2;
        MANI_ASSERT(section < MANI_GRAPH_SECTIONS - 1 && section != 10);
        if (s->sizes[section] != sizes[k])
        {
            return Fail(s->entry[section]);
        }
    }
    g->parameters = s->data[1];
    g->nodes = s->data[2];
    g->inputs = s->data[3];
    g->data = s->data[4];
    g->clips = s->data[5];
    g->syncGroups = s->data[6];
    g->maskWeights = s->data[7];
    g->databases = s->data[8];
    g->databaseClips = s->data[9];
    g->names = s->data[10];
    g->namesSize = s->sizes[10];
    g->models = s->data[11];
    g->springSets = s->data[12];
    g->maps = s->data[13];
    // The mirror map's identity, not 0, or nothing.
    if (s->sizes[14] != 0 && s->sizes[14] != 8)
    {
        return Fail(s->entry[14]);
    }
    g->mirrorMapIdentity = s->sizes[14] != 0 ? maniLoadU64(s->data[14]) : 0;
    if (s->sizes[14] != 0 && g->mirrorMapIdentity == 0)
    {
        return Fail(s->at[14]);
    }
    return kOk;
}

// A name's offset and length (at entry) inside the names, UTF-8, not
// empty, with the hash at hashAt.
MANI_NODISCARD static bool NameValid(const maniGraph* g, const uint8_t* entry,
                                     const uint8_t* hashAt)
{
    uint64_t offset = maniLoadU32(entry);
    uint64_t length = maniLoadU32(entry + 4);
    if (length == 0 || offset > g->namesSize || length > g->namesSize - offset)
    {
        return false;
    }
    const uint8_t* name = g->names + offset;
    return maniValidUtf8(name, (size_t)length) &&
           maniHashBytes(MANI_HASH_INIT, name, length) == maniLoadU64(hashAt);
}

MANI_NODISCARD static bool Finite(const uint8_t* p)
{
    return (maniLoadU32(p) & 0x7F800000u) != 0x7F800000u;
}

// The words of a value its type uses: none for a pose.
static uint32_t UsedWords(uint32_t type)
{
    return type == maniGraphParameterVec2   ? 2u
           : type == maniGraphParameterVec3 ? 3u
           : type == maniGraphParameterQuat ? 4u
           : type == maniGraphParameterPose ? 0u
                                            : 1u;
}

// A parameter's default and bounds in form, its unused bytes zero.
MANI_NODISCARD static bool ValueValid(uint32_t type, bool bounded, const uint8_t* v)
{
    uint32_t used = UsedWords(type);
    for (uint32_t k = used; k < 4; ++k)
    {
        bool zero = maniLoadU32(v + 4 * k) == 0;
        if (!zero)
        {
            return false;
        }
    }
    bool zeroBounds = maniLoadU32(v + 16) == 0 && maniLoadU32(v + 20) == 0;
    if (type == maniGraphParameterBool || type == maniGraphParameterTrigger)
    {
        return maniLoadU32(v) <= 1u && zeroBounds;
    }
    if (type == maniGraphParameterInt)
    {
        int32_t d = (int32_t)maniLoadU32(v);
        int32_t low = (int32_t)maniLoadU32(v + 16);
        int32_t high = (int32_t)maniLoadU32(v + 20);
        return bounded ? low <= high && d >= low && d <= high : zeroBounds;
    }
    double length = 0.0;
    for (uint32_t k = 0; k < used; ++k)
    {
        float f = LoadF32(v + 4 * k);
        length += (double)f * (double)f;
        if (!Finite(v + 4 * k))
        {
            return false;
        }
    }
    if (type == maniGraphParameterQuat && fabs(length - 1.0) > 1e-5)
    {
        return false;
    }
    if (type != maniGraphParameterFloat || !bounded)
    {
        return zeroBounds;
    }
    float d = LoadF32(v);
    float low = LoadF32(v + 16);
    float high = LoadF32(v + 20);
    return Finite(v + 16) && Finite(v + 20) && low <= high && d >= low && d <= high;
}

static maniFileResult CheckParameters(const maniGraph* g, uint64_t at)
{
    for (uint32_t i = 0; i < g->parameterCount; ++i)
    {
        const uint8_t* e = g->parameters + (size_t)i * MANI_GRAPH_PARAMETER_SIZE;
        uint64_t here = at + (uint64_t)i * MANI_GRAPH_PARAMETER_SIZE;
        uint32_t type = maniLoadU32(e);
        uint32_t flags = maniLoadU32(e + 4);
        bool number = type == maniGraphParameterInt || type == maniGraphParameterFloat;
        if ((uint32_t)type > maniGraphParameterPose)
        {
            return Fail(here);
        }
        if (flags > (number ? MANI_GRAPH_BOUNDED : 0u))
        {
            return Fail(here + 4);
        }
        if (!NameValid(g, e + 8, e + 16))
        {
            return Fail(here + 8);
        }
        if (!ValueValid(type, flags != 0, e + 24))
        {
            return Fail(here + 24);
        }
    }
    return kOk;
}

static maniFileResult CheckClips(const maniGraph* g, uint64_t at)
{
    for (uint32_t i = 0; i < g->clipCount; ++i)
    {
        const uint8_t* e = g->clips + (size_t)i * MANI_GRAPH_CLIP_SIZE;
        uint64_t here = at + (uint64_t)i * MANI_GRAPH_CLIP_SIZE;
        if (!NameValid(g, e + 16, e + 8))
        {
            return Fail(here + 16);
        }
        if (maniLoadU32(e + 24) > MANI_GRAPH_DIFFERENCE)
        {
            return Fail(here + 24);
        }
        uint32_t map = maniLoadU32(e + 28);
        if (map != MANI_GRAPH_NO_MAP && map >= g->mapCount)
        {
            return Fail(here + 28);
        }
    }
    return kOk;
}

// Each map once.
static maniFileResult CheckMaps(const maniGraph* g, uint64_t at)
{
    for (uint32_t i = 0; i < g->mapCount; ++i)
    {
        uint64_t identity = maniLoadU64(g->maps + (size_t)i * MANI_GRAPH_MAP_SIZE);
        for (uint32_t k = 0; k < i; ++k)
        {
            if (maniLoadU64(g->maps + (size_t)k * MANI_GRAPH_MAP_SIZE) == identity)
            {
                return Fail(at + (uint64_t)i * MANI_GRAPH_MAP_SIZE);
            }
        }
    }
    return kOk;
}

static maniFileResult CheckSyncGroups(const maniGraph* g, uint64_t at)
{
    for (uint32_t i = 0; i < g->syncGroupCount; ++i)
    {
        const uint8_t* e = g->syncGroups + (size_t)i * MANI_GRAPH_SYNC_GROUP_SIZE;
        uint64_t here = at + (uint64_t)i * MANI_GRAPH_SYNC_GROUP_SIZE;
        if (!NameValid(g, e + 8, e))
        {
            return Fail(here + 8);
        }
        if (maniLoadU32(e + 16) > 1u || maniLoadU32(e + 20) != 0)
        {
            return Fail(here + 16);
        }
    }
    return kOk;
}

static maniFileResult CheckMaskWeights(const maniGraph* g, uint64_t at)
{
    uint64_t n = (uint64_t)g->maskCount * g->skeletonBoneCount;
    for (uint64_t k = 0; k < n; ++k)
    {
        float w = LoadF32(g->maskWeights + 4 * k);
        if (!(w >= 0.0f && w <= 1.0f))
        {
            return Fail(at + 4 * k);
        }
    }
    return kOk;
}

// Every database's name, its clips following the one before's (one at
// least), each a clip slot giving poses.
static maniFileResult CheckDatabases(const maniGraph* g, uint64_t at, uint64_t clipsAt)
{
    uint32_t next = 0;
    for (uint32_t i = 0; i < g->databaseCount; ++i)
    {
        const uint8_t* e = g->databases + (size_t)i * MANI_GRAPH_DATABASE_SIZE;
        uint64_t here = at + (uint64_t)i * MANI_GRAPH_DATABASE_SIZE;
        uint32_t count = maniLoadU32(e + 28);
        if (!NameValid(g, e + 16, e + 8))
        {
            return Fail(here + 16);
        }
        if (maniLoadU32(e + 24) != next)
        {
            return Fail(here + 24);
        }
        if (count == 0 || count > g->databaseClipCount - next)
        {
            return Fail(here + 28);
        }
        next += count;
        MANI_ASSERT(next <= g->databaseClipCount);
    }
    if (next != g->databaseClipCount)
    {
        return Fail(clipsAt);
    }
    for (uint32_t k = 0; k < g->databaseClipCount; ++k)
    {
        uint32_t slot = maniLoadU32(g->databaseClips + 4 * (size_t)k);
        if (slot >= g->clipCount ||
            maniLoadU32(g->clips + (size_t)slot * MANI_GRAPH_CLIP_SIZE + 24) != 0)
        {
            return Fail(clipsAt + 4 * (uint64_t)k);
        }
    }
    return kOk;
}

// Every model's and spring set's name: entries of size bytes from at.
static maniFileResult CheckSlotNames(const maniGraph* g, const uint8_t* entries, uint32_t count,
                                     uint32_t size, uint64_t at)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint8_t* e = entries + (size_t)i * size;
        if (!NameValid(g, e + 16, e + 8))
        {
            return Fail(at + (uint64_t)i * size + 16);
        }
    }
    return kOk;
}

static MANI_NOINLINE maniFileResult OpenGraphWork(const void* bytes, size_t size, void* out)
{
    maniGraph* graphOut = out;
    if (graphOut == NULL)
    {
        return (maniFileResult){mani_errorInvalid, 0, 0};
    }
    maniContainer c;
    maniFileResult r = maniOpenContainer(bytes, size, maniKindGraph, MANI_GRAPH_FORMAT_VERSION,
                                         MANI_GRAPH_SECTIONS, &c);
    if (r.result != mani_success)
    {
        return r;
    }
    Sections s;
    maniGraph g;
    r = LoadSections(&c, &s);
    r = r.result == mani_success ? CheckHeader(&s, &g) : r;
    r = r.result == mani_success ? CheckSizes(&s, &g) : r;
    r = r.result == mani_success ? CheckParameters(&g, s.at[1]) : r;
    r = r.result == mani_success ? CheckClips(&g, s.at[5]) : r;
    r = r.result == mani_success ? CheckMaps(&g, s.at[13]) : r;
    r = r.result == mani_success ? CheckSyncGroups(&g, s.at[6]) : r;
    r = r.result == mani_success ? CheckMaskWeights(&g, s.at[7]) : r;
    r = r.result == mani_success ? CheckDatabases(&g, s.at[8], s.at[9]) : r;
    r = r.result == mani_success
            ? CheckSlotNames(&g, g.models, g.modelCount, MANI_GRAPH_MODEL_SIZE, s.at[11])
            : r;
    r = r.result == mani_success ? CheckSlotNames(&g, g.springSets, g.springSetCount,
                                                  MANI_GRAPH_SPRING_SET_SIZE, s.at[12])
                                 : r;
    r = r.result == mani_success
            ? maniCheckGraphNodes(&g, s.at[2], s.at[3], s.at[4], &g.machineWords)
            : r;
    if (r.result != mani_success)
    {
        return r;
    }
    if (maniGraphComputeIdentity(s.data, s.sizes) != c.identity)
    {
        return Fail(40);
    }
    g.identity = c.identity;
    g.structure = StructureOf(s.data, s.sizes);
    *graphOut = g;
    return kOk;
}

maniFileResult maniOpenGraph(const void* bytes, size_t size, maniGraph* graphOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniFileResult result = maniContainerOpenTagged(bytes, size, graphOut, OpenGraphWork);
    maniFloatEnvLeave(env);
    return result;
}

uint64_t maniGraph_GetIdentity(const maniGraph* graph)
{
    return graph != NULL ? graph->identity : 0;
}

uint64_t maniGraph_GetStructureIdentity(const maniGraph* graph)
{
    return graph != NULL ? graph->structure : 0;
}

uint64_t maniGraph_GetSkeletonIdentity(const maniGraph* graph)
{
    return graph != NULL ? graph->skeletonIdentity : 0;
}

uint32_t maniGraph_GetNodeCount(const maniGraph* graph)
{
    return graph != NULL ? graph->nodeCount : 0;
}

uint32_t maniGraph_GetParameterCount(const maniGraph* graph)
{
    return graph != NULL ? graph->parameterCount : 0;
}

// A record's name; NULL with a length of 0 for a span past the names
// (opening took only names inside them, but the bytes stay in the
// caller's hands).
static const char* EntryName(const maniGraph* graph, const uint8_t* entry, size_t* lengthOut)
{
    uint32_t at = maniLoadU32(entry);
    uint32_t length = maniLoadU32(entry + 4);
    bool inside = (uint64_t)at + length <= graph->namesSize;
    if (lengthOut != NULL)
    {
        *lengthOut = inside ? length : 0u;
    }
    return inside ? (const char*)(graph->names + at) : NULL;
}

uint32_t maniGraph_FindParameter(const maniGraph* graph, const char* name, size_t length)
{
    if (graph == NULL || (name == NULL && length > 0))
    {
        return MANI_NO_PARAMETER;
    }
    uint64_t hash = maniHashBytes(MANI_HASH_INIT, (const uint8_t*)name, length);
    for (uint32_t i = 0; i < graph->parameterCount; ++i)
    {
        const uint8_t* e = graph->parameters + (size_t)i * MANI_GRAPH_PARAMETER_SIZE;
        size_t found = 0;
        const char* text = EntryName(graph, e + 8, &found);
        if (text != NULL && maniLoadU64(e + 16) == hash && found == length &&
            (length == 0 || memcmp(text, name, length) == 0))
        {
            return i;
        }
    }
    return MANI_NO_PARAMETER;
}

maniResult maniGraph_GetParameterType(const maniGraph* graph, uint32_t parameter,
                                      maniGraphParameterType* typeOut)
{
    if (graph == NULL || typeOut == NULL || parameter >= graph->parameterCount)
    {
        return mani_errorInvalid;
    }
    *typeOut = maniLoadU32(graph->parameters + (size_t)parameter * MANI_GRAPH_PARAMETER_SIZE);
    return mani_success;
}

const char* maniGraph_GetParameterName(const maniGraph* graph, uint32_t parameter,
                                       size_t* lengthOut)
{
    if (graph == NULL || parameter >= graph->parameterCount)
    {
        if (lengthOut != NULL)
        {
            *lengthOut = 0;
        }
        return NULL;
    }
    return EntryName(graph, graph->parameters + (size_t)parameter * MANI_GRAPH_PARAMETER_SIZE + 8,
                     lengthOut);
}

uint32_t maniGraph_GetClipCount(const maniGraph* graph)
{
    return graph != NULL ? graph->clipCount : 0;
}

uint64_t maniGraph_GetClipIdentity(const maniGraph* graph, uint32_t clip)
{
    if (graph == NULL || clip >= graph->clipCount)
    {
        return 0;
    }
    return maniLoadU64(graph->clips + (size_t)clip * MANI_GRAPH_CLIP_SIZE);
}

const char* maniGraph_GetClipName(const maniGraph* graph, uint32_t clip, size_t* lengthOut)
{
    if (graph == NULL || clip >= graph->clipCount)
    {
        if (lengthOut != NULL)
        {
            *lengthOut = 0;
        }
        return NULL;
    }
    return EntryName(graph, graph->clips + (size_t)clip * MANI_GRAPH_CLIP_SIZE + 16, lengthOut);
}

uint32_t maniGraph_GetDatabaseCount(const maniGraph* graph)
{
    return graph != NULL ? graph->databaseCount : 0;
}

uint64_t maniGraph_GetDatabaseIdentity(const maniGraph* graph, uint32_t database)
{
    if (graph == NULL || database >= graph->databaseCount)
    {
        return 0;
    }
    return maniLoadU64(graph->databases + (size_t)database * MANI_GRAPH_DATABASE_SIZE);
}

const char* maniGraph_GetDatabaseName(const maniGraph* graph, uint32_t database, size_t* lengthOut)
{
    if (graph == NULL || database >= graph->databaseCount)
    {
        if (lengthOut != NULL)
        {
            *lengthOut = 0;
        }
        return NULL;
    }
    return EntryName(graph, graph->databases + (size_t)database * MANI_GRAPH_DATABASE_SIZE + 16,
                     lengthOut);
}

uint32_t maniGraph_GetModelCount(const maniGraph* graph)
{
    return graph != NULL ? graph->modelCount : 0;
}

uint64_t maniGraph_GetModelIdentity(const maniGraph* graph, uint32_t model)
{
    if (graph == NULL || model >= graph->modelCount)
    {
        return 0;
    }
    return maniLoadU64(graph->models + (size_t)model * MANI_GRAPH_MODEL_SIZE);
}

const char* maniGraph_GetModelName(const maniGraph* graph, uint32_t model, size_t* lengthOut)
{
    if (graph == NULL || model >= graph->modelCount)
    {
        if (lengthOut != NULL)
        {
            *lengthOut = 0;
        }
        return NULL;
    }
    return EntryName(graph, graph->models + (size_t)model * MANI_GRAPH_MODEL_SIZE + 16, lengthOut);
}

uint32_t maniGraph_GetSpringSetCount(const maniGraph* graph)
{
    return graph != NULL ? graph->springSetCount : 0;
}

uint64_t maniGraph_GetSpringSetIdentity(const maniGraph* graph, uint32_t slot)
{
    if (graph == NULL || slot >= graph->springSetCount)
    {
        return 0;
    }
    return maniLoadU64(graph->springSets + (size_t)slot * MANI_GRAPH_SPRING_SET_SIZE);
}

const char* maniGraph_GetSpringSetName(const maniGraph* graph, uint32_t slot, size_t* lengthOut)
{
    if (graph == NULL || slot >= graph->springSetCount)
    {
        if (lengthOut != NULL)
        {
            *lengthOut = 0;
        }
        return NULL;
    }
    return EntryName(graph, graph->springSets + (size_t)slot * MANI_GRAPH_SPRING_SET_SIZE + 16,
                     lengthOut);
}

uint32_t maniGraph_GetRetargetMapCount(const maniGraph* graph)
{
    return graph != NULL ? graph->mapCount : 0;
}

uint64_t maniGraph_GetRetargetMapIdentity(const maniGraph* graph, uint32_t slot)
{
    if (graph == NULL || slot >= graph->mapCount)
    {
        return 0;
    }
    return maniLoadU64(graph->maps + (size_t)slot * MANI_GRAPH_MAP_SIZE);
}

uint64_t maniGraph_GetMirrorMapIdentity(const maniGraph* graph)
{
    return graph != NULL ? graph->mirrorMapIdentity : 0;
}

uint64_t maniGraph_GetRetargetMapSourceIdentity(const maniGraph* graph, uint32_t slot)
{
    if (graph == NULL || slot >= graph->mapCount)
    {
        return 0;
    }
    return maniLoadU64(graph->maps + (size_t)slot * MANI_GRAPH_MAP_SIZE + 8);
}

uint32_t maniGraph_GetClipRetargetMap(const maniGraph* graph, uint32_t clip)
{
    if (graph == NULL || clip >= graph->clipCount)
    {
        return MANI_NO_TRACK;
    }
    // Opening took only a clip's map slot within the maps; one past them
    // (the bytes changed since) is none.
    uint32_t map = maniLoadU32(graph->clips + (size_t)clip * MANI_GRAPH_CLIP_SIZE + 28);
    return map < graph->mapCount ? map : MANI_NO_TRACK;
}
