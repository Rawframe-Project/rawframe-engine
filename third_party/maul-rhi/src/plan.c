// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The compile's plan: each resource's parts are mapped to the state their last use left them in, as
// disjoint boxes of mips, layers and planes, and each kept use makes barriers from the states it
// meets. Imported objects carry one state between frames, so the frame's end unifies theirs, an
// adopted image's to the state it rests in. The barriers are then put in the order they run. Once
// the declared resources are placed, the first use of one over memory used earlier in the frame is
// marked as aliasing, a buffer's gaining a barrier from the undefined state for it.

#include "device_core.h"
#include "invariant.h"
#include "outputs.h"
#include "plan_map.h"

#include "generated/out_copies.h"

MRHI_NODISCARD static bool IsTexture(const mrhiFrameResource* resource)
{
    return resource->kind == mrhiFrameTexture || resource->kind == mrhiImportedTexture ||
           resource->kind == mrhiSurfaceImage;
}

// The box a whole resource covers.
static mrhiBox WholeOf(const mrhiFrameResource* resource)
{
    mrhiBox box = {.mipCount = 1, .layerCount = 1, .planes = 1};
    const mrhiTextureDef* def = &resource->texture;
    if (IsTexture(resource))
    {
        box.mipCount = def->mipLevels;
        box.layerCount = def->kind == mrhi_texture3d ? 1 : def->depthOrLayers;
        box.planes = mrhiFormatPlanes(def->format);
    }
    return box;
}

// Where an imported object that is still live keeps the state frames
// leave it in, with where it keeps that it was unsealed there: NULL for a
// declared resource or a destroyed object.
static mrhiResourceState* CarriedState(mrhiDevice* device, const mrhiFrameResource* resource,
                                       bool** unsealedOut)
{
    if (resource->kind == mrhiImportedTexture &&
        mrhiPoolIsLive(&device->textures, resource->index1, resource->generation))
    {
        *unsealedOut = &device->textureSlots[resource->index1 - 1].unsealed;
        return &device->textureSlots[resource->index1 - 1].state;
    }
    if (resource->kind == mrhiImportedBuffer &&
        mrhiPoolIsLive(&device->buffers, resource->index1, resource->generation))
    {
        *unsealedOut = &device->bufferSlots[resource->index1 - 1].unsealed;
        return &device->bufferSlots[resource->index1 - 1].state;
    }
    return nullptr;
}

// The part of a resource a use covers, in the state it leaves it in.
static mrhiBox BoxOf(const mrhiFrameResource* resource, const mrhiFrameUse* use)
{
    uint32_t baseLayer = 0;
    uint32_t layerCount = 0;
    mrhiTrackedLayers(resource, use, &baseLayer, &layerCount);
    return (mrhiBox){
        .baseMip = use->baseMip,
        .mipCount = use->mipCount,
        .baseLayer = baseLayer,
        .layerCount = layerCount,
        .planes = use->planes,
        .state = use->state,
    };
}

// Forgets the kept passes a resource's last plan found.
static void ForgetPasses(mrhiFrameResource* resource)
{
    resource->firstPass = 0;
    resource->lastPass = 0;
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        resource->lastPassOf[c] = 0;
    }
}

// Whether a use in a pass makes the library's barriers: one of a pass of
// its own, which a texture's clear takes from the undefined state, or the
// first program use of a buffer the clear left in its state, after which it
// no longer is.
MRHI_NODISCARD static bool IsLibraryMove(bool* zeroState, const mrhiFramePass* pass)
{
    bool library = *zeroState && !pass->library;
    *zeroState = *zeroState && !library;
    return library || pass->library;
}

// Plans one resource over its uses in the kept passes, then its end: an
// imported object's parts all move to its last use's state. As resources
// are planned by slot, each use also takes the next place in its pass's
// order by resource, which frameCounts counts. Returns the code of the
// limit it found full, 0 for none.
static mrhiDiagnosticCode PlanResource(mrhiDevice* device, uint32_t slot)
{
    mrhiFrameResource* resource = &device->frameResources[slot - 1];
    mrhiBox whole = WholeOf(resource);
    // A declared resource begins undefined.
    whole.state = resource->initialState;
    mrhiPlanMap map = mrhiStartMap(device, slot, IsTexture(resource), &whole);
    ForgetPasses(resource);
    resource->finalState = whole.state;
    bool targetsOnly = true;
    // The first program use of a buffer the clear left in its state.
    bool zeroState = resource->zeroState;
    for (uint32_t at = resource->firstUse; at != 0 && map.full == 0;)
    {
        const mrhiFrameUse* use = &device->frameUses[at - 1];
        uint32_t p = use->pass;
        const mrhiFramePass* pass = &device->framePasses[p];
        device->frameUsePlaces[pass->firstUse + device->frameCounts[p]++] =
            (mrhiUsePlace){.resource = slot, .use = at - 1 - pass->firstUse};
        at = use->next;
        if (!pass->kept)
        {
            continue;
        }
        resource->firstState = resource->firstPass == 0 ? use->state : resource->firstState;
        resource->firstPass = resource->firstPass == 0 ? p + 1 : resource->firstPass;
        resource->lastPass = p + 1;
        resource->lastPassOf[pass->runs] = p + 1;
        resource->finalState = use->state;
        bool target = use->use == mrhiUseColorTarget || use->use == mrhiUseDepthTarget;
        targetsOnly = targetsOnly && target && use->writes && !use->reads;
        mrhiBox cut = BoxOf(resource, use);
        // The pass's checks keep every use inside its resource.
        MRHI_ASSERT(cut.baseMip + cut.mipCount <= whole.mipCount &&
                    cut.baseLayer + cut.layerCount <= whole.layerCount &&
                    (cut.planes & ~whole.planes) == 0);
        map.library = IsLibraryMove(&zeroState, pass);
        mrhiMoveInMap(&map, p + 1, cut);
        map.library = false;
    }
    // WebGPU's transient attachments are one 2D layer of one mip without
    // view formats.
    resource->transient = resource->kind == mrhiFrameTexture && resource->firstPass != 0 &&
                          targetsOnly && mrhiIsTransientShape(&resource->texture);
    // A surface image ends ready to present, a sealed object sealed, and
    // an imported object otherwise in its last use's state.
    if (resource->kind == mrhiSurfaceImage)
    {
        resource->finalState = mrhi_statePresent;
    }
    if (resource->seal)
    {
        resource->finalState = mrhi_stateSealed;
    }
    if (resource->resting != mrhi_stateUndefined)
    {
        resource->finalState = resource->resting;
    }
    if (mrhiOutlivesFrame(resource))
    {
        whole.state = resource->finalState;
        mrhiMoveInMap(&map, 0, whole);
    }
    return map.full;
}

// Whether the barriers are in the order they run: by pass, the frame's
// end last. Only an assertion calls it.
MRHI_NODISCARD [[maybe_unused]] static bool InRunOrder(const mrhiDevice* device)
{
    uint32_t last = 1;
    for (uint32_t i = 0; i < device->frameBarrierCount; ++i)
    {
        uint32_t pass = device->frameBarriers[i].pass.index1;
        uint32_t rank = pass == 0 ? UINT32_MAX : pass;
        if (rank < last)
        {
            return false;
        }
        last = rank;
    }
    return true;
}

// Puts the barriers in the order they run: by pass, the frame's end last,
// each pass's in the order they were made.
static void Sort(mrhiDevice* device)
{
    uint32_t buckets = device->framePassCount + 2;
    uint32_t* counts = device->frameCounts;
    for (uint32_t i = 0; i < buckets; ++i)
    {
        counts[i] = 0;
    }
    const mrhiBarrier* barriers = device->frameBarriers;
    for (uint32_t i = 0; i < device->frameBarrierCount; ++i)
    {
        uint32_t pass = barriers[i].pass.index1;
        MRHI_ASSERT(pass <= device->framePassCount);
        ++counts[pass == 0 ? buckets - 1 : pass];
    }
    uint32_t start = 0;
    for (uint32_t i = 0; i < buckets; ++i)
    {
        uint32_t count = counts[i];
        counts[i] = start;
        start += count;
    }
    for (uint32_t i = 0; i < device->frameBarrierCount; ++i)
    {
        uint32_t pass = barriers[i].pass.index1;
        device->frameBarrierScratch[counts[pass == 0 ? buckets - 1 : pass]++] = barriers[i];
    }
    for (uint32_t i = 0; i < device->frameBarrierCount; ++i)
    {
        device->frameBarriers[i] = device->frameBarrierScratch[i];
    }
    MRHI_ASSERT(InRunOrder(device));
}

// Whether a barrier before a pass after one, up to another, meets a part
// of a resource. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool BarrierMeets(const mrhiDevice* device, uint32_t after,
                                                         uint32_t upTo, uint32_t slot,
                                                         const mrhiBox* part)
{
    uint8_t planes = WholeOf(&device->frameResources[slot - 1]).planes;
    for (uint32_t i = 0; i < device->frameBarrierCount; ++i)
    {
        const mrhiBarrier* barrier = &device->frameBarriers[i];
        const mrhiTextureRange* range = &barrier->range;
        uint8_t covered = range->aspect == mrhi_aspectAll         ? planes
                          : range->aspect == mrhi_aspectDepthOnly ? 1
                                                                  : 2;
        mrhiBox box = {
            .baseMip = range->baseMip,
            .mipCount = range->mipCount,
            .baseLayer = range->baseLayer,
            .layerCount = range->layerCount,
            .planes = covered,
            .state = barrier->after,
        };
        mrhiBox common;
        uint32_t pass = barrier->pass.index1;
        if (pass > after && pass <= upTo && barrier->resource.index1 == slot &&
            mrhiMeetBoxes(&box, part, &common))
        {
            return true;
        }
    }
    return false;
}

// The first use in a kept pass from a linked one on (an index plus one):
// NULL for none. Only assertions call it.
[[maybe_unused]] static const mrhiFrameUse* KeptUse(const mrhiDevice* device, uint32_t at)
{
    while (at != 0 && !device->framePasses[device->frameUses[at - 1].pass].kept)
    {
        at = device->frameUses[at - 1].next;
    }
    return at == 0 ? nullptr : &device->frameUses[at - 1];
}

// Whether two uses of one part race without a barrier between them:
// either writes, or a texture changes state. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool
Races(const mrhiFrameResource* resource, const mrhiFrameUse* first, const mrhiFrameUse* second)
{
    return mrhiStateWrites(first->state) || mrhiStateWrites(second->state) ||
           (IsTexture(resource) && first->state != second->state);
}

// Whether no hazard was planned: for every two kept uses of a part of a
// resource in different passes that race, a barrier before a pass after
// the first, up to the second, meets the part they share. It checks the
// barriers against the uses alone, apart from how the maps found them,
// at the cost of every pair of a resource's uses. Only an assertion calls
// it.
MRHI_NODISCARD [[maybe_unused]] static bool IsHazardFree(const mrhiDevice* device)
{
    for (uint32_t slot = 1; slot <= device->frameResourceCount; ++slot)
    {
        const mrhiFrameResource* resource = &device->frameResources[slot - 1];
        for (const mrhiFrameUse* second = KeptUse(device, resource->firstUse); second != nullptr;
             second = KeptUse(device, second->next))
        {
            mrhiBox box = BoxOf(resource, second);
            for (const mrhiFrameUse* first = KeptUse(device, resource->firstUse);
                 first->pass < second->pass; first = KeptUse(device, first->next))
            {
                mrhiBox earlierBox = BoxOf(resource, first);
                mrhiBox shared;
                if (mrhiMeetBoxes(&earlierBox, &box, &shared) && Races(resource, first, second) &&
                    !BarrierMeets(device, first->pass + 1, second->pass + 1, slot, &shared))
                {
                    return false;
                }
            }
        }
    }
    return true;
}

mrhiResult mrhiPlan(mrhiDevice* device)
{
    device->frameBarrierCount = 0;
    device->frameLibraryBarriers = 0;
    for (uint32_t p = 0; p < device->framePassCount; ++p)
    {
        for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
        {
            device->framePasses[p].waitFor[c] = 0;
        }
        device->frameCounts[p] = 0;
    }
    for (uint32_t slot = 1; slot <= device->frameResourceCount; ++slot)
    {
        mrhiDiagnosticCode full = PlanResource(device, slot);
        if (full != 0)
        {
            return mrhiDeviceFull(device, full);
        }
        mrhiFollowHeapReaders(device, &device->frameResources[slot - 1]);
    }
    Sort(device);
    MRHI_ASSERT(IsHazardFree(device));
    return mrhi_success;
}

// Whether another placed resource used memory a placed resource takes, in
// kept passes before its first: one placed before it, as placement goes by
// first pass.
MRHI_NODISCARD static bool UsedBefore(const mrhiFrameResource* other,
                                      const mrhiFrameResource* resource)
{
    return other->placed && other->lastPass < resource->firstPass &&
           other->memoryOffset < resource->memoryOffset + resource->memoryBytes &&
           resource->memoryOffset < other->memoryOffset + other->memoryBytes;
}

// Whether a placed resource takes memory that another placed resource
// used in kept passes before its first.
MRHI_NODISCARD static bool Aliases(const mrhiDevice* device, const mrhiFrameResource* resource)
{
    for (const mrhiFrameResource* other = &device->frameResources[device->framePlaced - 1];
         other != resource; other = &device->frameResources[other->nextPlaced - 1])
    {
        if (UsedBefore(other, resource))
        {
            return true;
        }
    }
    return false;
}

// Orders every kept pass using a placed resource after the other classes'
// last passes that used the memory it takes before it: their uses and its
// meet in the same bytes, even where it reads what it never wrote.
static void FollowAliased(mrhiDevice* device, uint32_t slot)
{
    const mrhiFrameResource* resource = &device->frameResources[slot - 1];
    uint32_t after[MRHI_PASS_CLASSES] = {0};
    for (const mrhiFrameResource* other = &device->frameResources[device->framePlaced - 1];
         other != resource; other = &device->frameResources[other->nextPlaced - 1])
    {
        for (uint32_t c = 0; c < MRHI_PASS_CLASSES && UsedBefore(other, resource); ++c)
        {
            after[c] = other->lastPassOf[c] > after[c] ? other->lastPassOf[c] : after[c];
        }
    }
    for (uint32_t at = resource->firstUse; at != 0; at = device->frameUses[at - 1].next)
    {
        mrhiFramePass* pass = &device->framePasses[device->frameUses[at - 1].pass];
        if (pass->kept)
        {
            mrhiFollowPasses(pass, after);
        }
    }
}

mrhiResult mrhiPlanAliasing(mrhiDevice* device)
{
    uint32_t serial = device->frameSerial;
    uint32_t planned = device->frameBarrierCount;
    for (uint32_t slot = 1; slot <= device->frameResourceCount; ++slot)
    {
        const mrhiFrameResource* resource = &device->frameResources[slot - 1];
        if (!resource->placed || !Aliases(device, resource))
        {
            continue;
        }
        // Only a resource a kept pass uses is placed.
        MRHI_ASSERT(resource->firstPass != 0);
        FollowAliased(device, slot);
        bool marked = false;
        for (uint32_t i = 0; i < planned; ++i)
        {
            mrhiBarrier* barrier = &device->frameBarriers[i];
            if (barrier->resource.index1 == slot && barrier->pass.index1 == resource->firstPass &&
                barrier->before == mrhi_stateUndefined)
            {
                barrier->aliasing = true;
                marked = true;
            }
        }
        // A texture's first use always has barriers from the undefined
        // state; a buffer's gets one.
        if (marked)
        {
            continue;
        }
        if (mrhiIsBarrierBudgetFull(device))
        {
            return mrhiDeviceFull(device, mrhi_diagnosticFrameBarriers);
        }
        device->frameBarriers[device->frameBarrierCount++] = (mrhiBarrier){
            .pass = {resource->firstPass, serial},
            .resource = {slot, serial},
            .range = {0, 1, 0, 1, mrhi_aspectAll},
            .before = mrhi_stateUndefined,
            .after = resource->firstState,
            .aliasing = true,
        };
    }
    if (device->frameBarrierCount > planned)
    {
        Sort(device);
    }
    return mrhi_success;
}

// Whether a kept pass follows an earlier kept pass, through waits and
// class order. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool Follows(const mrhiDevice* device, uint32_t later,
                                                    uint32_t earlier)
{
    const mrhiFramePass* first = &device->framePasses[earlier - 1];
    return device->framePasses[later - 1].follows[first->runs] >= earlier;
}

// Whether a kept pass uses a resource. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool Uses(const mrhiDevice* device, uint32_t pass,
                                                 uint32_t slot)
{
    const mrhiFrameUse* use = KeptUse(device, device->frameResources[slot - 1].firstUse);
    while (use != nullptr && use->pass + 1 < pass)
    {
        use = KeptUse(device, use->next);
    }
    return use != nullptr && use->pass + 1 == pass;
}

// Whether every two kept uses of a part of a resource follow one another,
// whatever their classes, when they race or a barrier before the earlier
// sets the part's state for the later: apart from how the maps found the
// waits, at the cost of every pair of a resource's uses. Only assertions
// call it.
MRHI_NODISCARD [[maybe_unused]] static bool RacesFollow(const mrhiDevice* device)
{
    for (uint32_t slot = 1; slot <= device->frameResourceCount; ++slot)
    {
        const mrhiFrameResource* resource = &device->frameResources[slot - 1];
        for (const mrhiFrameUse* second = KeptUse(device, resource->firstUse); second != nullptr;
             second = KeptUse(device, second->next))
        {
            mrhiBox box = BoxOf(resource, second);
            for (const mrhiFrameUse* first = KeptUse(device, resource->firstUse);
                 first->pass < second->pass; first = KeptUse(device, first->next))
            {
                uint32_t p = first->pass;
                mrhiBox earlierBox = BoxOf(resource, first);
                mrhiBox shared;
                bool ordered = !mrhiMeetBoxes(&earlierBox, &box, &shared) ||
                               Follows(device, second->pass + 1, p + 1);
                if (!ordered && (Races(resource, first, second) ||
                                 BarrierMeets(device, p, p + 1, slot, &shared)))
                {
                    return false;
                }
            }
        }
    }
    return true;
}

// Whether every kept use of a placed resource follows every kept use of
// the resources that used its memory before it. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool MemoryFollows(const mrhiDevice* device)
{
    for (uint32_t r = 1; r <= device->frameResourceCount; ++r)
    {
        const mrhiFrameResource* resource = &device->frameResources[r - 1];
        for (uint32_t o = 1; o <= device->frameResourceCount && resource->placed; ++o)
        {
            const mrhiFrameResource* other = &device->frameResources[o - 1];
            for (uint32_t p = other->firstPass; UsedBefore(other, resource) && p <= other->lastPass;
                 ++p)
            {
                for (uint32_t q = resource->firstPass;
                     q <= resource->lastPass && Uses(device, p, o); ++q)
                {
                    if (Uses(device, q, r) && !Follows(device, q, p))
                    {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

// Whether every kept pass follows the native passes before it and is
// followed by those after it. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool NativesFollow(const mrhiDevice* device)
{
    for (uint32_t n = 1; n <= device->framePassCount; ++n)
    {
        const mrhiFramePass* native = &device->framePasses[n - 1];
        for (uint32_t x = 1; x <= device->framePassCount && native->kept && native->native; ++x)
        {
            bool ordered = x == n || !device->framePasses[x - 1].kept ||
                           (x < n ? Follows(device, n, x) : Follows(device, x, n));
            if (!ordered)
            {
                return false;
            }
        }
    }
    return true;
}

// Whether a pass declares a query resolve access, so that it may resolve
// queries.
MRHI_NODISCARD static bool MayResolve(const mrhiDevice* device, const mrhiFramePass* pass)
{
    for (uint32_t i = 0; i < pass->useCount; ++i)
    {
        if (device->frameUses[pass->firstUse + i].state == mrhi_stateQueryResolve)
        {
            return true;
        }
    }
    return false;
}

// Whether every kept pass that may resolve queries follows every kept
// timed pass before it, and every kept timed pass follows every kept pass
// before it that may resolve. Only assertions call it.
MRHI_NODISCARD [[maybe_unused]] static bool TimestampsFollow(const mrhiDevice* device)
{
    for (uint32_t q = 2; q <= device->framePassCount; ++q)
    {
        const mrhiFramePass* later = &device->framePasses[q - 1];
        for (uint32_t p = 1; p < q && later->kept; ++p)
        {
            const mrhiFramePass* earlier = &device->framePasses[p - 1];
            bool meet =
                earlier->kept && ((earlier->timestampSet != 0 && MayResolve(device, later)) ||
                                  (MayResolve(device, earlier) && later->timestampSet != 0));
            if (meet && !Follows(device, q, p))
            {
                return false;
            }
        }
    }
    return true;
}

// Finds the passes a kept pass follows: those its class's previous pass
// follows, those each pass it waits for follows, and itself.
static void FindFollows(mrhiDevice* device, uint32_t index, uint32_t previous)
{
    mrhiFramePass* pass = &device->framePasses[index - 1];
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        pass->follows[c] = previous == 0 ? 0 : device->framePasses[previous - 1].follows[c];
    }
    for (uint32_t w = 0; w < MRHI_PASS_CLASSES; ++w)
    {
        const uint32_t* waited =
            pass->waitFor[w] == 0 ? nullptr : device->framePasses[pass->waitFor[w] - 1].follows;
        for (uint32_t c = 0; c < MRHI_PASS_CLASSES && waited != nullptr; ++c)
        {
            pass->follows[c] = waited[c] > pass->follows[c] ? waited[c] : pass->follows[c];
        }
    }
    pass->follows[pass->runs] = index;
}

void mrhiOrderPasses(mrhiDevice* device)
{
    uint32_t latest[MRHI_PASS_CLASSES] = {0};
    uint32_t natives[MRHI_PASS_CLASSES] = {0};
    uint32_t timed[MRHI_PASS_CLASSES] = {0};
    uint32_t resolving[MRHI_PASS_CLASSES] = {0};
    for (uint32_t p = 0; p < device->framePassCount; ++p)
    {
        mrhiFramePass* pass = &device->framePasses[p];
        if (!pass->kept)
        {
            continue;
        }
        // A resolve is recorded after the compile, so a pass that may
        // resolve follows every class's timed passes before it, and a
        // timed pass follows the passes before it that may resolve: a
        // query reads as written when an earlier pass in the frame's order
        // wrote it, on every queue.
        bool resolves = MayResolve(device, pass);
        if (resolves)
        {
            mrhiFollowPasses(pass, timed);
        }
        if (pass->timestampSet != 0)
        {
            mrhiFollowPasses(pass, resolving);
        }
        // A native pass follows every class's passes before it, and every
        // class's passes after it follow it: the program's commands may
        // reach past what it declares.
        mrhiFollowPasses(pass, natives);
        if (pass->native)
        {
            mrhiFollowPasses(pass, latest);
            natives[pass->runs] = p + 1;
        }
        FindFollows(device, p + 1, latest[pass->runs]);
        latest[pass->runs] = p + 1;
        timed[pass->runs] = pass->timestampSet != 0 ? p + 1 : timed[pass->runs];
        resolving[pass->runs] = resolves ? p + 1 : resolving[pass->runs];
    }
    MRHI_ASSERT(RacesFollow(device));
    MRHI_ASSERT(MemoryFollows(device));
    MRHI_ASSERT(NativesFollow(device));
    MRHI_ASSERT(TimestampsFollow(device));
}

void mrhiApplyFinalStates(mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        const mrhiFrameResource* resource = &device->frameResources[i];
        bool* unsealed = nullptr;
        mrhiResourceState* carried = CarriedState(device, resource, &unsealed);
        if (carried != nullptr)
        {
            *carried = resource->finalState;
            *unsealed = !resource->sealed && !resource->seal;
        }
    }
}

static mrhiResult ListBarriers(mrhiDevice* device, mrhiBarrier* barriers, size_t capacity,
                               size_t* countOut)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (countOut == nullptr || (barriers == nullptr && capacity > 0))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    if (!device->frameOpen || !device->frameCompiled)
    {
        return mrhi_errorState;
    }
    size_t count = device->frameBarrierCount;
    for (size_t i = 0; i < count && i < capacity; ++i)
    {
        mrhiOutBarrier(&barriers[i], &device->frameBarriers[i]);
    }
    *countOut = count;
    return mrhi_success;
}

mrhiResult mrhiDevice_GetFrameBarriers(mrhiDevice* device, mrhiBarrier* barriersOut,
                                       size_t capacity, size_t* countOut)
{
    return mrhiClearFailed(ListBarriers(device, barriersOut, capacity, countOut), barriersOut,
                           capacity * sizeof(mrhiBarrier), countOut);
}

mrhiResult mrhiResource_GetPlan(mrhiDevice* device, mrhiResourceId resource,
                                mrhiResourcePlan* planOut)
{
    mrhiClearOutput(planOut, sizeof(*planOut));
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (planOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    if (!device->frameOpen || !device->frameCompiled)
    {
        return mrhi_errorState;
    }
    if (resource.generation != device->frameSerial || resource.index1 == 0 ||
        resource.index1 > device->frameResourceCount)
    {
        return mrhi_errorStale;
    }
    const mrhiFrameResource* planned = &device->frameResources[resource.index1 - 1];
    uint32_t serial = device->frameSerial;
    bool buffer = planned->kind == mrhiFrameBuffer || planned->kind == mrhiImportedBuffer;
    const mrhiResourcePlan plan = {
        .bufferUsage = buffer ? planned->usage : 0,
        .textureUsage = buffer ? 0 : planned->usage,
        .transient = planned->transient,
        .firstPass = {planned->firstPass, planned->firstPass == 0 ? 0 : serial},
        .lastPass = {planned->lastPass, planned->lastPass == 0 ? 0 : serial},
        .memoryOffset = planned->memoryOffset,
        .memoryBytes = planned->memoryBytes,
        .fill = planned->fill,
    };
    mrhiOutResourcePlan(planOut, &plan);
    return mrhi_success;
}
