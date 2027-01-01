// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// One glTF animation as a clip of one skeleton: channels
// bound by bone name, keys moved into the output's basis, morph weights
// and pointer channels split into float tracks, the placement above the
// root composed in on request, and the whole built by the clip builder,
// whose refusals come back naming the channel.

#include "arena.h"
#include "builder.h"
#include "clip_build.h"
#include "clip_file.h"
#include "clip_grid_error.h"
#include "clip_shell.h"
#include "decompose.h"
#include "fpenv.h"
#include "gltf_animation.h"
#include "gltf_basis.h"
#include "gltf_document.h"
#include "gltf_layout.h"
#include "gltf_names.h"
#include "gltf_node.h"
#include "gltf_property.h"
#include "gltf_rest.h"
#include "json.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/build.h"
#include "maul-anim/clip.h"
#include "maul-anim/import.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <float.h>
#include <math.h>
#include <string.h>

// What the rate is raised for when the keys lie on none, in the metres of
// glTF.
static const double kError = 0.001;
enum
{
    kHighestRate = 240,
    // The keys after 0 that speak for a rate few use: fewer meet one by
    // chance.
    kEnoughKeys = 8,
    // The samples of bones a rate is measured over: a few seconds of work.
    // A small file can name a clip of any length.
    kMostMeasured = 1 << 22,
    // The steps from the scene to the root, samples times nodes, a folded
    // clip may take: one node moves for as many samples as a clip may have.
    kMostComposed = MANI_MAX_SAMPLES
};

// A channel the clip holds, or one above the root it composes in.
typedef struct Bound
{
    maniGltfChannel c;
    uint32_t index;
    // The bone of a TRS channel, or MANI_NO_BONE.
    uint32_t bone;
    bool placement;
    float* times;
    float* values;
} Bound;

// A node on the way from the scene to the root's bone: its rest, and its
// channels as a run of the build's links.
typedef struct Step
{
    maniTransform rest;
    uint32_t first;
    uint32_t count;
} Step;

typedef struct Build
{
    maniArena arena;
    const maniGltf* gltf;
    const maniSkeleton* skeleton;
    const maniGltfOptions* options;
    uint32_t animation;
    Bound* bound;
    uint32_t boundCount;
    // The node whose name is the skeleton's root bone's.
    uint32_t rootNode;
    // Where the skeleton stands at rest, the identity where it is folded in.
    maniAffine above;
    // Once the root's track is folded: what the outermost nodes without a
    // channel come to, then the steps from the first with one to the root,
    // and the channels the steps name.
    maniAffine still;
    Step* steps;
    uint32_t stepCount;
    uint32_t* links;
    float duration;
    float rate;
    maniBoneTrackSource* tracks;
    uint32_t* trackChannel;
    uint32_t trackCount;
    maniFloatTrackSource* floats;
    uint32_t* floatChannel;
    uint32_t floatCount;
} Build;

static maniImportResult Capacity(void)
{
    return (maniImportResult){mani_errorCapacity, maniImportReasonNone, 0, 0};
}

static uint32_t NodeBone(const Build* b, uint32_t node)
{
    return maniGltfNodeBone(b->gltf, b->skeleton, node);
}

// The first node named as the skeleton's root bone.
static uint32_t RootNode(const Build* b)
{
    size_t length = 0;
    const char* root = maniSkeleton_GetBoneName(b->skeleton, 0, &length);
    for (uint32_t v = 0; v < b->gltf->nodeCount; ++v)
    {
        size_t n = 0;
        const char* name = maniGltfNodeName(b->gltf, v, &n);
        if (n == length && memcmp(name, root, n) == 0)
        {
            return v;
        }
    }
    return MANI_JSON_NONE;
}

MANI_NODISCARD static bool IsAncestor(const maniGltf* gltf, uint32_t ancestor, uint32_t node)
{
    for (uint32_t v = gltf->nodeParents[node]; v != MANI_JSON_NONE; v = gltf->nodeParents[v])
    {
        if (v == ancestor)
        {
            return true;
        }
    }
    return false;
}

// A node carrying a skin whose joints are all bones of the skeleton.
MANI_NODISCARD static bool SkinsInto(const Build* b, uint32_t node)
{
    int64_t skin = -1;
    uint32_t value = maniJsonFind(&b->gltf->json, b->gltf->nodeValues[node], "skin", 4);
    if (b->gltf->skinCount == 0 ||
        !maniJsonInteger(&b->gltf->json, value, 0, (int64_t)b->gltf->skinCount - 1, &skin))
    {
        return false;
    }
    uint32_t count = 0;
    uint32_t element = maniGltfSkinJoints(b->gltf, (uint32_t)skin, &count) + 1;
    for (uint32_t j = 0; j < count; ++j)
    {
        if (NodeBone(b, maniGltfJointNode(b->gltf, element)) == MANI_NO_BONE)
        {
            return false;
        }
        element = b->gltf->json.values[element].next;
    }
    return true;
}

// Whether the clip holds a channel, or composes it in as placement.
static void Classify(const Build* b, Bound* x)
{
    x->bone = MANI_NO_BONE;
    x->placement = false;
    switch (x->c.target)
    {
    case maniGltfTargetTranslation:
    case maniGltfTargetRotation:
    case maniGltfTargetScale:
        x->bone = NodeBone(b, x->c.node);
        x->placement = x->bone == MANI_NO_BONE && b->options->foldPlacement != 0 &&
                       b->rootNode != MANI_JSON_NONE && IsAncestor(b->gltf, x->c.node, b->rootNode);
        return;
    default:
        return;
    }
}

MANI_NODISCARD static bool Kept(const Build* b, const Bound* x)
{
    switch (x->c.target)
    {
    case maniGltfTargetTranslation:
    case maniGltfTargetRotation:
    case maniGltfTargetScale:
        return x->bone != MANI_NO_BONE || x->placement;
    case maniGltfTargetWeights:
        return NodeBone(b, x->c.node) != MANI_NO_BONE || SkinsInto(b, x->c.node);
    case maniGltfTargetPointer:
        return true;
    default:
        return false;
    }
}

// The values of a TRS channel, keys and tangents alike, in the output's
// basis.
static void ToBasis(const Build* b, Bound* x)
{
    size_t parts = x->c.interpolation == maniInterpolationCubicSpline ? 3 : 1;
    size_t vectors = parts * x->c.keys;
    if (x->c.target == maniGltfTargetRotation)
    {
        maniGltfBasisQuats(b->options, x->values, vectors);
    }
    else
    {
        maniGltfBasisVectors(b->options, x->values, vectors,
                             x->c.target == maniGltfTargetTranslation);
    }
}

static size_t OutputFloats(const maniGltf* gltf, const maniGltfChannel* c)
{
    const maniGltfAccessor* a = &gltf->accessors[c->output];
    return (size_t)a->count * a->rows * a->columns;
}

// Every channel's keys (for the duration), and the kept ones' values.
static maniImportResult ReadChannels(Build* b)
{
    // The open read and checked every channel.
    const maniGltfChannel* channels = b->gltf->channels + b->gltf->channelStarts[b->animation];
    uint32_t count =
        b->gltf->channelStarts[b->animation + 1] - b->gltf->channelStarts[b->animation];
    b->bound = maniArenaTake(&b->arena, count, sizeof(Bound));
    if (b->bound == NULL)
    {
        return Capacity();
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        Bound x = {.index = i, .c = channels[i]};
        if (x.c.target == maniGltfTargetIgnored)
        {
            continue;
        }
        x.times = maniArenaTake(&b->arena, x.c.keys, sizeof(float));
        maniImportResult r =
            x.times != NULL ? maniGltfReadFloats(b->gltf, x.c.input, x.times) : Capacity();
        if (r.result != mani_success)
        {
            return r;
        }
        float last = x.times[x.c.keys - 1];
        b->duration = last > b->duration ? last : b->duration;
        Classify(b, &x);
        if (!Kept(b, &x))
        {
            continue;
        }
        x.values = maniArenaTake(&b->arena, OutputFloats(b->gltf, &x.c), sizeof(float));
        r = x.values != NULL ? maniGltfReadFloats(b->gltf, x.c.output, x.values) : Capacity();
        if (r.result != mani_success)
        {
            return r;
        }
        if (x.c.target <= maniGltfTargetScale)
        {
            ToBasis(b, &x);
        }
        b->bound[b->boundCount++] = x;
    }
    return maniImportSuccess();
}

static maniChannelSource Source(const Bound* x)
{
    return (maniChannelSource){x->times, x->values, x->c.keys, x->c.interpolation};
}

// One track per bone with a channel; the track's first channel for
// refusals.
static maniImportResult BoneTracks(Build* b)
{
    uint32_t bones = maniSkeleton_GetBoneCount(b->skeleton);
    uint32_t* trackOf = maniArenaTake(&b->arena, bones, sizeof(uint32_t));
    // One spare: folding may add a root track no channel made.
    b->tracks = maniArenaTake(&b->arena, (size_t)b->boundCount + 1, sizeof(maniBoneTrackSource));
    b->trackChannel = maniArenaTake(&b->arena, (size_t)b->boundCount + 1, sizeof(uint32_t));
    if (trackOf == NULL || b->tracks == NULL || b->trackChannel == NULL)
    {
        return Capacity();
    }
    for (uint32_t i = 0; i < b->boundCount; ++i)
    {
        const Bound* x = &b->bound[i];
        if (x->bone == MANI_NO_BONE)
        {
            continue;
        }
        if (trackOf[x->bone] == 0)
        {
            b->tracks[b->trackCount].bone = x->bone;
            b->trackChannel[b->trackCount] = x->index;
            trackOf[x->bone] = ++b->trackCount;
        }
        maniBoneTrackSource* t = &b->tracks[trackOf[x->bone] - 1];
        maniChannelSource* slot = x->c.target == maniGltfTargetTranslation ? &t->translation
                                  : x->c.target == maniGltfTargetRotation  ? &t->rotation
                                                                           : &t->scale;
        *slot = Source(x);
    }
    return maniImportSuccess();
}

// A step's local transform at a time: its rest where nothing animates it.
static maniTransform LocalAt(const Build* b, const Step* step, double time)
{
    maniTransform out = step->rest;
    for (uint32_t i = 0; i < step->count; ++i)
    {
        const Bound* x = &b->bound[b->links[step->first + i]];
        maniChannelSource source = Source(x);
        double v[4];
        maniEvaluateChannel(&source, x->c.target == maniGltfTargetRotation ? 4 : 3, time, v);
        if (x->c.target == maniGltfTargetTranslation)
        {
            out.translation = (maniVec3){(float)v[0], (float)v[1], (float)v[2]};
        }
        else if (x->c.target == maniGltfTargetRotation)
        {
            out.rotation = (maniQuat){(float)v[0], (float)v[1], (float)v[2], (float)v[3]};
        }
        else
        {
            out.scale = (maniVec3){(float)v[0], (float)v[1], (float)v[2]};
        }
    }
    return out;
}

static maniAffine AffineOf(const maniTransform* t)
{
    return maniAffineFromTrs(t->translation, t->rotation, t->scale);
}

// A refusal at a channel of the animation.
static maniImportResult ChannelFail(const Build* b, maniImportReason reason, uint32_t channel)
{
    uint32_t channels = 0;
    uint32_t value = maniGltfAnimationChannels(b->gltf, b->animation, &channels) + 1;
    for (uint32_t i = 0; i < channel; ++i)
    {
        value = b->gltf->json.values[value].next;
    }
    return maniImportFail(reason, maniGltfOffset(&b->gltf->g, value), channel);
}

// The channel a folded root track answers for: the root's own, or the
// first above it.
static uint32_t FoldChannel(const Build* b)
{
    for (uint32_t i = 0; i < b->boundCount; ++i)
    {
        if (b->bound[i].bone == 0 || b->bound[i].placement)
        {
            return b->bound[i].index;
        }
    }
    return 0;
}

// The root with the placement above it, at a time.
static maniAffine ComposedAt(const Build* b, double time)
{
    maniAffine out = b->still;
    for (uint32_t i = 0; i < b->stepCount; ++i)
    {
        maniTransform local = LocalAt(b, &b->steps[i], time);
        maniAffine a = AffineOf(&local);
        out = maniAffineMul(&out, &a);
    }
    return out;
}

// Lists each step's channels, in the animation's order.
static maniImportResult LinkSteps(Build* b, Step* steps, uint32_t count)
{
    // A node's step and one, 0 for a node off the way.
    uint32_t* at = maniArenaTake(&b->arena, b->gltf->nodeCount, sizeof(uint32_t));
    b->links = maniArenaTake(&b->arena, b->boundCount, sizeof(uint32_t));
    if (at == NULL || b->links == NULL)
    {
        return Capacity();
    }
    memset(at, 0, b->gltf->nodeCount * sizeof(uint32_t));
    uint32_t v = b->rootNode;
    for (uint32_t k = count; k > 0; v = b->gltf->nodeParents[v])
    {
        at[v] = k--;
    }
    for (int pass = 0; pass < 2; ++pass)
    {
        for (uint32_t i = 0; i < b->boundCount; ++i)
        {
            const maniGltfChannel* c = &b->bound[i].c;
            if (c->target > maniGltfTargetScale || at[c->node] == 0)
            {
                continue;
            }
            Step* step = &steps[at[c->node] - 1];
            if (pass == 1)
            {
                b->links[step->first + step->count] = i;
            }
            step->count += 1;
        }
        uint32_t first = 0;
        for (uint32_t k = 0; pass == 0 && k < count; ++k)
        {
            steps[k].first = first;
            first += steps[k].count;
            steps[k].count = 0;
        }
    }
    return maniImportSuccess();
}

// The way from the scene to the root's bone, read once for every sample.
static maniImportResult ReadSteps(Build* b)
{
    uint32_t count = b->gltf->hierarchy.depths[b->rootNode] + 1;
    Step* steps = maniArenaTake(&b->arena, count, sizeof(Step));
    if (steps == NULL)
    {
        return Capacity();
    }
    memset(steps, 0, count * sizeof(Step));
    maniImportResult r = LinkSteps(b, steps, count);
    uint32_t v = b->rootNode;
    for (uint32_t k = count; r.result == mani_success && k-- > 0; v = b->gltf->nodeParents[v])
    {
        r = maniGltfNodeRest(b->gltf, v, b->options, &steps[k].rest);
    }
    b->still = maniGltfIdentityAffine();
    uint32_t still = 0;
    for (; r.result == mani_success && still < count && steps[still].count == 0; ++still)
    {
        maniAffine a = AffineOf(&steps[still].rest);
        b->still = maniAffineMul(&b->still, &a);
    }
    b->steps = steps + still;
    b->stepCount = count - still;
    return r;
}

// The root's track replaced by the placement composed in, sampled on the
// clip's grid with linear keys the clip reproduces at its samples.
static maniImportResult FoldRoot(Build* b, uint32_t samples)
{
    if ((uint64_t)samples * b->stepCount > kMostComposed)
    {
        return maniImportFail(maniImportReasonBuild, 0, maniBuildReasonTiming);
    }
    float* times = maniArenaTake(&b->arena, samples, sizeof(float));
    float* t = maniArenaTake(&b->arena, (size_t)samples * 3, sizeof(float));
    float* q = maniArenaTake(&b->arena, (size_t)samples * 4, sizeof(float));
    float* s = maniArenaTake(&b->arena, (size_t)samples * 3, sizeof(float));
    if (times == NULL || t == NULL || q == NULL || s == NULL)
    {
        return Capacity();
    }
    maniImportResult r = maniImportSuccess();
    for (uint32_t k = 0; r.result == mani_success && k < samples; ++k)
    {
        double time = maniClipSampleTime(k, samples, b->rate, b->duration);
        maniAffine composed = ComposedAt(b, time);
        maniTransform d;
        // Shear from a non-uniform scale above a turning child cannot be
        // a track: refused rather than dropped.
        if (!maniDecomposeExact(&composed, &d))
        {
            r = ChannelFail(b, maniImportReasonMatrix, FoldChannel(b));
        }
        times[k] = (float)time;
        memcpy(t + 3 * (size_t)k, &d.translation, sizeof d.translation);
        memcpy(q + 4 * (size_t)k, &d.rotation, sizeof d.rotation);
        memcpy(s + 3 * (size_t)k, &d.scale, sizeof d.scale);
    }
    maniBoneTrackSource* root = NULL;
    for (uint32_t i = 0; i < b->trackCount; ++i)
    {
        root = b->tracks[i].bone == 0 ? &b->tracks[i] : root;
    }
    if (root == NULL)
    {
        root = &b->tracks[b->trackCount];
        b->trackChannel[b->trackCount++] = FoldChannel(b);
        root->bone = 0;
    }
    root->translation = (maniChannelSource){times, t, samples, maniInterpolationLinear};
    root->rotation = (maniChannelSource){times, q, samples, maniInterpolationLinear};
    root->scale = (maniChannelSource){times, s, samples, maniInterpolationLinear};
    return r;
}

// Whether folding changes the root: a channel above it, or the root
// animated under a placement that is not the identity.
MANI_NODISCARD static bool NeedsFold(const Build* b, const maniAffine* placement)
{
    if (b->options->foldPlacement == 0 || b->rootNode == MANI_JSON_NONE)
    {
        return false;
    }
    bool rootAnimated = false;
    for (uint32_t i = 0; i < b->boundCount; ++i)
    {
        if (b->bound[i].placement)
        {
            return true;
        }
        rootAnimated = rootAnimated || b->bound[i].bone == 0;
    }
    maniAffine identity = maniGltfIdentityAffine();
    bool isIdentity = true;
    for (uint32_t i = 0; i < 12; ++i)
    {
        isIdentity = isIdentity && placement->m[i] == identity.m[i];
    }
    return rootAnimated && !isIdentity;
}

// Decimal digits of n after a slash: "/12".
static size_t SlashNumber(char* out, uint32_t n)
{
    char digits[10];
    size_t count = 0;
    do
    {
        digits[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n != 0);
    out[0] = '/';
    for (size_t i = 0; i < count; ++i)
    {
        out[1 + i] = digits[count - 1 - i];
    }
    return count + 1;
}

// The node's mesh's extras.targetNames, if it has one for every target;
// MANI_JSON_NONE otherwise.
static uint32_t TargetNames(const maniGltf* gltf, uint32_t node, uint32_t targets)
{
    int64_t mesh = -1;
    uint32_t index = maniJsonFind(&gltf->json, gltf->nodeValues[node], "mesh", 4);
    if (!maniJsonInteger(&gltf->json, index, 0, (int64_t)gltf->meshCount - 1, &mesh))
    {
        return MANI_JSON_NONE;
    }
    return maniGltfTargetNames(gltf, (uint32_t)mesh, targets);
}

// Float track k of a channel of `width` components: its keys, as the
// clip builder takes them (in-tangent, value, out-tangent for a cubic).
static float* Component(Build* b, const Bound* x, uint32_t k, uint32_t width)
{
    bool cubic = x->c.interpolation == maniInterpolationCubicSpline;
    size_t parts = cubic ? 3 : 1;
    float* out = maniArenaTake(&b->arena, parts * x->c.keys, sizeof(float));
    for (size_t key = 0; out != NULL && key < x->c.keys; ++key)
    {
        for (size_t p = 0; p < parts; ++p)
        {
            out[key * parts + p] = x->values[(key * parts + p) * width + k];
        }
    }
    return out;
}

// One float track: name and keys.
static maniImportResult AddFloat(Build* b, const Bound* x, const char* name, size_t length,
                                 float* values)
{
    if (values == NULL)
    {
        return Capacity();
    }
    b->floats[b->floatCount] =
        (maniFloatTrackSource){name, length, {x->times, values, x->c.keys, x->c.interpolation}};
    b->floatChannel[b->floatCount++] = x->index;
    return maniImportSuccess();
}

static maniImportResult WeightTracks(Build* b, const Bound* x)
{
    size_t nodeLength = 0;
    const char* node = maniGltfNodeName(b->gltf, x->c.node, &nodeLength);
    uint32_t names = TargetNames(b->gltf, x->c.node, x->c.width);
    uint32_t element = names != MANI_JSON_NONE ? names + 1 : MANI_JSON_NONE;
    maniImportResult r = maniImportSuccess();
    for (uint32_t k = 0; r.result == mani_success && k < x->c.width; ++k)
    {
        size_t target = element != MANI_JSON_NONE ? b->gltf->json.values[element].length : 0;
        char* name = maniArenaTake(&b->arena, nodeLength + target + 12, 1);
        if (name == NULL)
        {
            return Capacity();
        }
        memcpy(name, node, nodeLength);
        size_t length = nodeLength;
        if (element != MANI_JSON_NONE)
        {
            name[length++] = '/';
            length +=
                maniJsonStringDecode(&b->gltf->json, element, (uint8_t*)name + length, target);
            element = b->gltf->json.values[element].next;
        }
        else
        {
            length += SlashNumber(name + length, k);
        }
        r = AddFloat(b, x, name, length, Component(b, x, k, x->c.width));
    }
    return r;
}

static maniImportResult PointerTracks(Build* b, const Bound* x)
{
    size_t raw = b->gltf->json.values[x->c.pointer].length;
    maniImportResult r = maniImportSuccess();
    for (uint32_t k = 0; r.result == mani_success && k < x->c.width; ++k)
    {
        char* name = maniArenaTake(&b->arena, raw + 12, 1);
        if (name == NULL)
        {
            return Capacity();
        }
        size_t length = maniJsonStringDecode(&b->gltf->json, x->c.pointer, (uint8_t*)name, raw);
        length += x->c.width > 1 ? SlashNumber(name + length, k) : 0;
        r = AddFloat(b, x, name, length, Component(b, x, k, x->c.width));
    }
    return r;
}

static maniImportResult FloatTracks(Build* b)
{
    size_t total = 0;
    for (uint32_t i = 0; i < b->boundCount; ++i)
    {
        bool isFloat = b->bound[i].c.target >= maniGltfTargetWeights;
        total += isFloat ? b->bound[i].c.width : 0;
    }
    b->floats = maniArenaTake(&b->arena, total, sizeof(maniFloatTrackSource));
    b->floatChannel = maniArenaTake(&b->arena, total, sizeof(uint32_t));
    if (b->floats == NULL || b->floatChannel == NULL)
    {
        return Capacity();
    }
    maniImportResult r = maniImportSuccess();
    for (uint32_t i = 0; r.result == mani_success && i < b->boundCount; ++i)
    {
        const Bound* x = &b->bound[i];
        r = x->c.target == maniGltfTargetWeights   ? WeightTracks(b, x)
            : x->c.target == maniGltfTargetPointer ? PointerTracks(b, x)
                                                   : r;
    }
    return r;
}

// The clip builder's refusal as the import's: keys and values as Data on
// the channel, repeated float names as Name, the rest as Build.
static maniImportResult FromBuild(const Build* b, maniBuildResult r)
{
    if (r.result == mani_success || r.result == mani_errorCapacity)
    {
        return (maniImportResult){r.result, maniImportReasonNone, 0, 0};
    }
    uint32_t list = r.reason & 0xF00u;
    uint32_t reason = r.reason & 0xFFu;
    bool floats = list == maniBuildReasonFloatTrack;
    bool onTrack = (list == 0 || floats) && reason != maniBuildReasonTiming &&
                   reason != maniBuildReasonKind && reason != maniBuildReasonCount &&
                   reason != maniBuildReasonRootMotion;
    uint32_t channel = floats && r.item < b->floatCount    ? b->floatChannel[r.item]
                       : !floats && r.item < b->trackCount ? b->trackChannel[r.item]
                                                           : 0;
    if (!onTrack)
    {
        return maniImportFail(maniImportReasonBuild, 0, r.reason);
    }
    bool name = floats && reason == maniBuildReasonTrack;
    return ChannelFail(b, name ? maniImportReasonName : maniImportReasonData, channel);
}

static maniClipSource BoneSource(const Build* b)
{
    return (maniClipSource){.skeleton = b->skeleton,
                            .boneTracks = b->tracks,
                            .boneTrackCount = b->trackCount,
                            .sampleRate = b->rate,
                            .duration = b->duration};
}

static maniShellMatrix Wide(const maniAffine* a)
{
    maniShellMatrix out;
    for (int k = 0; k < 12; ++k)
    {
        out.m[k] = (double)a->m[k];
    }
    return out;
}

static void RootAt(const void* context, double time, maniShellMatrix* out)
{
    // Folding the root refused what cannot be composed.
    maniAffine composed = ComposedAt(context, time);
    *out = Wide(&composed);
}

// How far the bones stray at the build's rate, up to enough; none for keys
// the clip builder refuses, which names them itself.
static maniImportResult Stray(Build* b, double enough, maniGridError* out)
{
    *out = (maniGridError){0.0, 0.0, 0};
    maniClipSource source = BoneSource(b);
    maniClipTiming timing;
    uint32_t* seen =
        maniArenaTake(&b->arena, maniSkeleton_GetBoneCount(b->skeleton), sizeof(uint32_t));
    if (seen == NULL)
    {
        return Capacity();
    }
    if (maniCheckClipSource(&source, seen, &timing).result != mani_success)
    {
        return maniImportSuccess();
    }
    const maniGridPlace place = {Wide(&b->above), b->stepCount > 0 ? RootAt : NULL, b};
    return maniMeasureGrid(&b->arena, &source, timing.sampleCount, &place, enough, out)
               ? maniImportSuccess()
               : Capacity();
}

// The bone tracks at the build's rate, the root's folded where asked.
static maniImportResult AtRate(Build* b, bool fold)
{
    uint32_t samples = 0;
    if (!fold)
    {
        return maniImportSuccess();
    }
    return maniClipSampleCountFor(b->duration, b->rate, &samples)
               ? FoldRoot(b, samples)
               : maniImportFail(maniImportReasonBuild, 0, maniBuildReasonTiming);
}

// Whether every key lies within slack seconds of a frame of a rate; a
// thousandth of a frame and the rounding of its time to binary32 are
// always allowed.
MANI_NODISCARD static bool KeysLieOn(const Build* b, double rate, double slack)
{
    for (uint32_t i = 0; i < b->boundCount; ++i)
    {
        for (uint32_t k = 0; k < b->bound[i].c.keys; ++k)
        {
            double frame = (double)b->bound[i].times[k] * rate;
            if (fabs(frame - floor(frame + 0.5)) > 0.001 + slack * rate + frame * 0x1p-21)
            {
                return false;
            }
        }
    }
    return true;
}

// The most keys after 0 a channel has.
static uint32_t KeysThatSpeak(const Build* b)
{
    uint32_t most = 0;
    for (uint32_t i = 0; i < b->boundCount; ++i)
    {
        const Bound* x = &b->bound[i];
        uint32_t keys = x->c.keys - (x->times[0] == 0.0f ? 1u : 0u);
        most = keys > most ? keys : most;
    }
    return most;
}

// The rate the keys were made at, as far as they show it: one of those in
// use, else with enough keys any whole one; 0 for none.
static float KeyRate(const Build* b, double slack)
{
    static const double kUsual[12] = {30.0,
                                      24.0,
                                      25.0,
                                      60.0,
                                      50.0,
                                      48.0,
                                      120.0,
                                      24000.0 / 1001.0,
                                      30000.0 / 1001.0,
                                      48000.0 / 1001.0,
                                      60000.0 / 1001.0,
                                      120000.0 / 1001.0};
    for (uint32_t i = 0; i < 12; ++i)
    {
        if (KeysLieOn(b, kUsual[i], slack))
        {
            return (float)kUsual[i];
        }
    }
    for (int rate = 24; rate <= kHighestRate && KeysThatSpeak(b) >= kEnoughKeys; ++rate)
    {
        if (KeysLieOn(b, (double)rate, slack))
        {
            return (float)rate;
        }
    }
    return 0.0f;
}

// Whether the bones may be measured at a rate.
MANI_NODISCARD static bool Measurable(const Build* b, int rate)
{
    uint32_t samples = 0;
    return maniClipSampleCountFor(b->duration, (float)rate, &samples) &&
           (uint64_t)samples * ((uint64_t)b->trackCount + b->stepCount) <= kMostMeasured;
}

// The rate when none is asked for: the keys' own, also of times written in
// whole milliseconds, or for keys without one the first of 30 and its
// doubles at which no bone strays too far.
static maniImportResult ChooseRate(Build* b, bool fold)
{
    float own = KeyRate(b, 0.0);
    own = own > 0.0f ? own : KeyRate(b, 0.0005);
    b->rate = own > 0.0f ? own : 30.0f;
    maniImportResult r = AtRate(b, fold);
    if (own > 0.0f)
    {
        return r;
    }
    for (int rate = 30; r.result == mani_success && rate < kHighestRate && Measurable(b, rate);
         rate *= 2)
    {
        maniGridError stray;
        r = Stray(b, kError, &stray);
        if (r.result != mani_success || stray.error <= kError || !Measurable(b, 2 * rate))
        {
            break;
        }
        b->rate = (float)(2 * rate);
        r = AtRate(b, fold);
    }
    return r;
}

static maniImportResult Run(maniBuilder* builder, Build* b, const maniImportClipOptions* clip)
{
    maniImportResult r = ReadChannels(b);
    if (r.result == mani_success)
    {
        r = BoneTracks(b);
    }
    bool fold = false;
    maniAffine placement = maniGltfIdentityAffine();
    if (r.result == mani_success && b->rootNode != MANI_JSON_NONE)
    {
        r = maniGltfPlacement(b->gltf, b->rootNode, b->options, &placement);
    }
    if (r.result == mani_success)
    {
        fold = NeedsFold(b, &placement);
        b->above = b->options->foldPlacement == 0 ? placement : maniGltfIdentityAffine();
        r = fold ? ReadSteps(b) : r;
    }
    if (r.result == mani_success)
    {
        r = b->rate > 0.0f ? AtRate(b, fold) : ChooseRate(b, fold);
    }
    if (r.result == mani_success)
    {
        r = FloatTracks(b);
    }
    if (r.result != mani_success)
    {
        return r;
    }
    maniClipSource source = BoneSource(b);
    source.floatTracks = b->floats;
    source.floatTrackCount = b->floatCount;
    maniApplyImportClipOptions(clip, &source);
    return FromBuild(b, maniBuildClip(builder, &source));
}

static MANI_NOINLINE maniImportResult GltfBuildClipWork(maniBuilder* builder, const maniGltf* gltf,
                                                        uint32_t animation,
                                                        const maniSkeleton* skeleton,
                                                        const maniGltfOptions* options,
                                                        const maniImportClipOptions* clipOptions,
                                                        maniGltfClipReport* reportOut)
{
    if (maniBuilderCalledBack(builder))
    {
        return (maniImportResult){mani_errorBusy, maniImportReasonNone, 0, 0};
    }
    if (reportOut != NULL)
    {
        memset(reportOut, 0, sizeof *reportOut);
    }
    if (builder == NULL)
    {
        return (maniImportResult){mani_errorInvalid, maniImportReasonNone, 0, 0};
    }
    if (gltf == NULL || !maniSkeletonValid(skeleton) || options == NULL ||
        !maniGltfOptionsValid(options) || clipOptions == NULL ||
        !maniImportClipOptionsValid(clipOptions, skeleton) || animation >= gltf->animationCount)
    {
        maniBuilderMisuse(builder);
        return (maniImportResult){mani_errorInvalid, maniImportReasonNone, 0, 0};
    }
    Build b = {.arena = maniArenaMake(&gltf->allocator),
               .gltf = gltf,
               .skeleton = skeleton,
               .options = options,
               .animation = animation,
               .rate = clipOptions->sampleRate};
    b.rootNode = RootNode(&b);
    maniImportResult r = Run(builder, &b, clipOptions);
    maniGridError stray = {0.0, 0.0, 0};
    if (r.result == mani_success && reportOut != NULL)
    {
        r = Stray(&b, HUGE_VAL, &stray);
    }
    maniArenaRelease(&b.arena);
    if (r.result == mani_success && reportOut != NULL)
    {
        double error = stray.error < (double)FLT_MAX ? stray.error : (double)FLT_MAX;
        *reportOut =
            (maniGltfClipReport){b.boundCount, b.rate, (float)error, (float)stray.time, stray.bone};
    }
    return r;
}

maniImportResult maniBuildGltfClip(maniBuilder* builder, const maniGltf* gltf, uint32_t animation,
                                   const maniSkeleton* skeleton, const maniGltfOptions* options,
                                   const maniImportClipOptions* clipOptions,
                                   maniGltfClipReport* reportOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniImportResult result =
        GltfBuildClipWork(builder, gltf, animation, skeleton, options, clipOptions, reportOut);
    maniFloatEnvLeave(env);
    return result;
}
