// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The map a resource is planned with (plan_map.h).

#include "plan_map.h"

#include "invariant.h"

bool mrhiStateWrites(mrhiResourceState state)
{
    return state == mrhi_stateStorageWrite || state == mrhi_stateStorageReadWrite ||
           state == mrhi_stateCopyDestination || state == mrhi_stateColorTarget ||
           state == mrhi_stateResolve || state == mrhi_stateDepthTarget ||
           state == mrhi_stateQueryResolve;
}

// Whether going from one state to another needs a barrier: a texture
// leaving the undefined state, any change of state, or a write after a
// write. A buffer read in a second state after a first takes one too:
// the barrier into the first made the last write visible to that state's
// reads only, and a later write must wait for the reads of both.
MRHI_NODISCARD static bool NeedsBarrier(mrhiResourceState before, mrhiResourceState after,
                                        bool texture)
{
    if (before == mrhi_stateUndefined)
    {
        return texture;
    }
    return before != after || mrhiStateWrites(after);
}

bool mrhiMeetBoxes(const mrhiBox* a, const mrhiBox* b, mrhiBox* out)
{
    uint32_t mipStart = a->baseMip > b->baseMip ? a->baseMip : b->baseMip;
    uint32_t mipEnd = a->baseMip + a->mipCount < b->baseMip + b->mipCount
                          ? a->baseMip + a->mipCount
                          : b->baseMip + b->mipCount;
    uint32_t layerStart = a->baseLayer > b->baseLayer ? a->baseLayer : b->baseLayer;
    uint32_t layerEnd = a->baseLayer + a->layerCount < b->baseLayer + b->layerCount
                            ? a->baseLayer + a->layerCount
                            : b->baseLayer + b->layerCount;
    *out = *a;
    out->baseMip = mipStart;
    out->mipCount = mipEnd - mipStart;
    out->baseLayer = layerStart;
    out->layerCount = layerEnd - layerStart;
    out->planes = a->planes & b->planes;
    return mipStart < mipEnd && layerStart < layerEnd && out->planes != 0;
}

// The texture range of a box, with its planes as an aspect.
static mrhiTextureRange RangeOf(const mrhiBox* box, uint8_t planes)
{
    mrhiTextureAspect aspect = mrhi_aspectAll;
    if (box->planes != planes)
    {
        aspect = box->planes == 1 ? mrhi_aspectDepthOnly : mrhi_aspectStencilOnly;
    }
    return (mrhiTextureRange){box->baseMip, box->mipCount, box->baseLayer, box->layerCount, aspect};
}

static uint64_t Volume(const mrhiBox* box)
{
    return (uint64_t)box->mipCount * box->layerCount * (uint64_t)__builtin_popcount(box->planes);
}

mrhiPlanMap mrhiStartMap(mrhiDevice* device, uint32_t resource, bool texture, const mrhiBox* whole)
{
    uint32_t half = device->frameBoxLimit / 2;
    mrhiPlanMap map = {
        .device = device,
        .resource = resource,
        .planes = whole->planes,
        .texture = texture,
        .boxes = device->frameBoxes,
        .next = device->frameBoxes + half,
        .count = 1,
        .half = half,
        .volume = Volume(whole),
    };
    map.boxes[0] = *whole;
    return map;
}

// Whether the map's boxes still cover the whole exactly once: each move
// splits boxes and replaces a part, so their volumes always sum to the
// whole's, and none is empty. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool CoversWhole(const mrhiPlanMap* map)
{
    uint64_t sum = 0;
    for (uint32_t i = 0; i < map->count; ++i)
    {
        uint64_t volume = Volume(&map->boxes[i]);
        if (volume == 0)
        {
            return false;
        }
        sum += volume;
    }
    return sum == map->volume;
}

static void Push(mrhiPlanMap* map, mrhiBox box)
{
    // Each half holds the most boxes a resource's uses cut it into.
    MRHI_ASSERT(map->nextCount < map->half);
    map->next[map->nextCount++] = box;
}

bool mrhiIsBarrierBudgetFull(const mrhiDevice* device)
{
    return device->frameBarrierCount - device->frameLibraryBarriers ==
           device->budgets.frameBarriers;
}

static void Emit(mrhiPlanMap* map, uint32_t pass, const mrhiBox* part, mrhiResourceState after)
{
    mrhiDevice* device = map->device;
    // A barrier at the frame's end only joins other states; any other
    // comes before a kept pass.
    MRHI_ASSERT(pass != 0 || part->state != after);
    MRHI_ASSERT(pass == 0 || device->framePasses[pass - 1].kept);
    MRHI_ASSERT(part->mipCount > 0 && part->layerCount > 0 && part->planes != 0);
    if (map->library ? device->frameBarrierCount == device->frameBarrierLimit
                     : mrhiIsBarrierBudgetFull(device))
    {
        map->full = mrhi_diagnosticFrameBarriers;
        return;
    }
    device->frameLibraryBarriers += map->library ? 1 : 0;
    uint32_t serial = device->frameSerial;
    device->frameBarriers[device->frameBarrierCount++] = (mrhiBarrier){
        .pass = {pass, pass == 0 ? 0 : serial},
        .resource = {map->resource, serial},
        .range = RangeOf(part, map->planes),
        .before = part->state,
        .after = after,
    };
}

// Adds the parts of a box outside another, in the box's state: before
// and after its mips, then before and after its layers within those
// mips, then its other planes within both.
static void PushRest(mrhiPlanMap* map, const mrhiBox* box, const mrhiBox* cut,
                     const mrhiBox* middle)
{
    uint32_t cutMipEnd = cut->baseMip + cut->mipCount;
    uint32_t boxMipEnd = box->baseMip + box->mipCount;
    uint32_t cutLayerEnd = cut->baseLayer + cut->layerCount;
    uint32_t boxLayerEnd = box->baseLayer + box->layerCount;
    mrhiBox part = *box;
    if (box->baseMip < cut->baseMip)
    {
        part.mipCount = cut->baseMip - box->baseMip;
        Push(map, part);
    }
    if (boxMipEnd > cutMipEnd)
    {
        part.baseMip = cutMipEnd;
        part.mipCount = boxMipEnd - cutMipEnd;
        Push(map, part);
    }
    part = *box;
    part.baseMip = middle->baseMip;
    part.mipCount = middle->mipCount;
    if (box->baseLayer < cut->baseLayer)
    {
        part.layerCount = cut->baseLayer - box->baseLayer;
        Push(map, part);
    }
    if (boxLayerEnd > cutLayerEnd)
    {
        part.baseLayer = cutLayerEnd;
        part.layerCount = boxLayerEnd - cutLayerEnd;
        Push(map, part);
    }
    part = *middle;
    part.planes = (uint8_t)(box->planes & ~cut->planes);
    if (part.planes != 0)
    {
        Push(map, part);
    }
}

// Makes the next map the current one.
static void Swap(mrhiPlanMap* map)
{
    mrhiBox* boxes = map->boxes;
    map->boxes = map->next;
    map->next = boxes;
    map->count = map->nextCount;
    map->nextCount = 0;
}

void mrhiFollowPasses(mrhiFramePass* pass, const uint32_t* passes)
{
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        if (c != (uint32_t)pass->runs && passes[c] > pass->waitFor[c])
        {
            pass->waitFor[c] = passes[c];
        }
    }
}

// Joins a part's tracking into the box a use leaves: by class, the later
// of each, which over-orders a pass at worst, never under-orders it.
static void Join(mrhiBox* into, const mrhiBox* part)
{
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        into->users[c] = part->users[c] > into->users[c] ? part->users[c] : into->users[c];
        into->setters[c] =
            part->setters[c] > into->setters[c] ? part->setters[c] : into->setters[c];
    }
}

// Whether a part is the whole resource, and the map holds it in one box.
MRHI_NODISCARD static bool IsAllOf(const mrhiPlanMap* map, const mrhiBox* cut)
{
    return map->count == 1 && cut->mipCount == map->boxes[0].mipCount &&
           cut->layerCount == map->boxes[0].layerCount && cut->planes == map->boxes[0].planes;
}

// Moves the one box of a map to a state, as mrhiMoveInMap does a part. Most uses are
// of a whole resource, so this is worth a way of its own, which changes the
// box where it is.
static void MoveAll(mrhiPlanMap* map, mrhiFramePass* framePass, uint32_t pass,
                    mrhiResourceState after)
{
    mrhiBox* box = &map->boxes[0];
    bool needed = pass == 0 ? box->state != after : NeedsBarrier(box->state, after, map->texture);
    if (needed)
    {
        Emit(map, pass, box, after);
    }
    if (framePass != nullptr)
    {
        mrhiFollowPasses(framePass, needed ? box->users : box->setters);
        if (needed || mrhiStateWrites(after))
        {
            for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
            {
                box->users[c] = 0;
                box->setters[c] = 0;
            }
            box->setters[framePass->runs] = pass;
        }
        box->users[framePass->runs] = pass;
    }
    box->state = after;
    MRHI_ASSERT(map->full != 0 || CoversWhole(map));
}

void mrhiMoveInMap(mrhiPlanMap* map, uint32_t pass, mrhiBox cut)
{
    mrhiFramePass* framePass = pass == 0 ? nullptr : &map->device->framePasses[pass - 1];
    if (IsAllOf(map, &cut))
    {
        MoveAll(map, framePass, pass, cut.state);
        return;
    }
    bool sets = false;
    for (uint32_t i = 0; i < map->count; ++i)
    {
        const mrhiBox* box = &map->boxes[i];
        mrhiBox part;
        if (!mrhiMeetBoxes(box, &cut, &part))
        {
            Push(map, *box);
            continue;
        }
        bool needed =
            pass == 0 ? box->state != cut.state : NeedsBarrier(box->state, cut.state, map->texture);
        if (needed)
        {
            Emit(map, pass, &part, cut.state);
        }
        if (framePass != nullptr)
        {
            mrhiFollowPasses(framePass, needed ? box->users : box->setters);
            bool set = needed || mrhiStateWrites(cut.state);
            sets = sets || set;
            if (!set)
            {
                Join(&cut, box);
            }
        }
        PushRest(map, box, &cut, &part);
    }
    if (framePass != nullptr)
    {
        cut.users[framePass->runs] = pass;
        cut.setters[framePass->runs] = sets ? pass : cut.setters[framePass->runs];
    }
    Push(map, cut);
    Swap(map);
    MRHI_ASSERT(map->full != 0 || CoversWhole(map));
}
