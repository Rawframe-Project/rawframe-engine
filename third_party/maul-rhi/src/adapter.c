// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Adapter requests: the adapter table keeps the ids of adapters found
// again and retires the others, and the listing orders them by the
// request's preference.

#include "capabilities_core.h"
#include "chain.h"
#include "instance_core.h"
#include "invariant.h"
#include "label.h"
#include "outputs.h"

#include "generated/out_copies.h"

#define ADAPTER_REQUEST_DEF_COOKIE 0x6D726172u

mrhiAdapterRequestDef mrhiDefaultAdapterRequestDef(void)
{
    mrhiAdapterRequestDef def = {0};
    def.cookie = ADAPTER_REQUEST_DEF_COOKIE;
    def.preference = mrhi_powerDefault;
    def.allowSoftware = true;
    def.limits = mrhiDefaultLimits();
    return def;
}

// Where an adapter kind ranks under a preference; lower is better.
static int Rank(mrhiAdapterKind kind, mrhiPowerPreference preference)
{
    static const int high[] = {3, 0, 1, 2, 4};
    static const int low[] = {3, 1, 0, 2, 4};
    if ((uint32_t)kind > mrhi_adapterSoftware || preference == mrhi_powerDefault)
    {
        return 0;
    }
    return preference == mrhi_powerHigh ? high[kind] : low[kind];
}

// Orders the adapters found by the preference, keeping the driver's order
// among equals.
static void SortFound(mrhiInstance* instance, size_t count, mrhiPowerPreference preference)
{
    mrhiDriverAdapter* found = instance->found;
    for (size_t i = 1; i < count; ++i)
    {
        const mrhiDriverAdapter adapter = found[i];
        int rank = Rank(adapter.info.kind, preference);
        size_t j = i;
        while (j > 0 && Rank(found[j - 1].info.kind, preference) > rank)
        {
            found[j] = found[j - 1];
            --j;
        }
        found[j] = adapter;
    }
}

// The slot of the adapter a handle names: limits.adapters when none has it.
static uint32_t SlotOf(const mrhiInstance* instance, uint64_t handle)
{
    uint32_t slot = 0;
    while (slot < instance->limits.adapters &&
           !(instance->slots[slot].inUse && instance->slots[slot].adapter.handle == handle))
    {
        ++slot;
    }
    return slot;
}

static uint32_t FreeSlot(const mrhiInstance* instance)
{
    uint32_t slot = 0;
    while (slot < instance->limits.adapters && instance->slots[slot].inUse)
    {
        ++slot;
    }
    return slot;
}

// Rebuilds the table and the listing from what the driver found. An
// adapter below the floor limits is left out, and its features are
// masked to what its API can grant. The driver's order is kept for
// equal ranks; more adapters than the limit is a capacity outcome, with
// the first ones kept.
mrhiFormatCaps mrhiAdapterFormatCaps(const mrhiInstance* instance, const mrhiDriverAdapter* adapter,
                                     mrhiFormat format)
{
    mrhiFormatCaps caps = {0};
    if (instance->driver.vtable != nullptr && mrhiFormatFamilyGranted(format, &adapter->features))
    {
        instance->driver.vtable->getFormatCaps(instance->driver.self, adapter->handle, format,
                                               &caps);
    }
    return caps;
}

// What an adapter lacks of the floor, or 0: the floor limits with alignments
// that are powers of two, and the floor capabilities of every format.
static mrhiLeftOutReason LacksOf(const mrhiInstance* instance, const mrhiDriverAdapter* adapter)
{
    mrhiLimits floor = mrhiDefaultLimits();
    if (!mrhiLimitsWithin(&floor, &adapter->limits) || !mrhiAlignmentsValid(&adapter->limits))
    {
        return mrhi_leftOutLimit;
    }
    for (size_t i = 0; i < MRHI_KNOWN_FORMATS; ++i)
    {
        mrhiFormatCaps least = mrhiFloorFormatCaps(mrhiKnownFormats[i]);
        mrhiFormatCaps caps = mrhiAdapterFormatCaps(instance, adapter, mrhiKnownFormats[i]);
        if (!mrhiFormatCapsWithin(&least, &caps))
        {
            return mrhi_leftOutFormat;
        }
    }
    return 0;
}

// Whether an adapter presents to the search's surface, if it names one.
MRHI_NODISCARD static bool Presents(const mrhiInstance* instance, const mrhiPending* search,
                                    const mrhiDriverAdapter* adapter)
{
    if (search->compatibleSurface.index1 == 0)
    {
        return true;
    }
    mrhiSurfaceCaps caps;
    mrhiSurfaceCapsOf(instance, mrhiFindSurface(instance, search->compatibleSurface),
                      adapter->handle, &caps);
    return caps.presentable;
}

// Puts what a driver says an adapter is into what the contract promises: a
// kind it lists, and texts within their room up to the first byte that is
// not well-formed UTF-8.
static void Mend(const mrhiInstance* instance, mrhiAdapterInfo* info)
{
    if (instance->external)
    {
        info->driver = mrhi_driverExternal;
    }
    if ((uint32_t)info->kind > mrhi_adapterSoftware)
    {
        info->kind = mrhi_adapterUnknown;
    }
    size_t room =
        info->nameLength <= MRHI_ADAPTER_NAME_BYTES ? info->nameLength : MRHI_ADAPTER_NAME_BYTES;
    info->nameLength = mrhiValidTextLength(info->name, room);
    room = info->driverVersionLength <= MRHI_ADAPTER_DRIVER_VERSION_BYTES
               ? info->driverVersionLength
               : MRHI_ADAPTER_DRIVER_VERSION_BYTES;
    info->driverVersionLength = mrhiValidTextLength(info->driverVersion, room);
}

// Puts an adapter's facts into what the contract promises, then tells
// whether it suits the search. One below the floor is told of among those
// left out, unless the search excludes it for being software.
MRHI_NODISCARD static bool Suits(mrhiInstance* instance, const mrhiPending* search,
                                 mrhiDriverAdapter* adapter)
{
    Mend(instance, &adapter->info);
    mrhiMaskFeatures(&adapter->features, adapter->info.driver);
    // What the build leaves out, whatever driver the program brings.
    mrhiFeatures* features = &adapter->features;
    features->presentTiming = features->presentTiming && MRHI_PRESENT_TIMES;
    features->presentTimingTarget = features->presentTimingTarget && MRHI_PRESENT_TIMES;
    features->bindlessSampling = features->bindlessSampling && MRHI_HEAPS;
    features->bindlessHeterogeneous = features->bindlessHeterogeneous && MRHI_HEAPS;
    features->sharedTextures = features->sharedTextures && MRHI_SHARED_TEXTURES;
    if (!search->allowSoftware && adapter->info.kind == mrhi_adapterSoftware)
    {
        return false;
    }
    mrhiLeftOutReason lacks = LacksOf(instance, adapter);
    if (lacks != 0)
    {
        mrhiLeaveOut(&instance->leftOut, &adapter->info, lacks, 0);
        return false;
    }
    return mrhiFeaturesWithin(&search->features, &adapter->features) &&
           mrhiLimitsWithin(&search->limits, &adapter->limits) &&
           Presents(instance, search, adapter);
}

// What a search asks of the driver. One adapter past the room tells that
// there are more than the instance keeps.
static mrhiDriverSearch AskedOf(const mrhiInstance* instance, const mrhiPending* search)
{
    const uint32_t room = instance->limits.adapters;
    return (mrhiDriverSearch){
        .preference = search->preference,
        .allowSoftware = search->allowSoftware,
        .most = search->maxAdapters <= room ? search->maxAdapters : room + 1,
    };
}

// Holds what a driver told of the adapters it left out to the contract: no
// more than there is room for, no software one the search excludes, each with
// a reason it lists.
static void TrustLeftOut(mrhiInstance* instance, bool allowSoftware)
{
    mrhiDriverLeftOut* leftOut = &instance->leftOut;
    leftOut->count =
        leftOut->count <= MRHI_MAX_LEFT_OUT_ADAPTERS ? leftOut->count : MRHI_MAX_LEFT_OUT_ADAPTERS;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < leftOut->count; ++i)
    {
        mrhiLeftOutAdapter* adapter = &leftOut->adapters[i];
        Mend(instance, &adapter->info);
        if (!allowSoftware && adapter->info.kind == mrhi_adapterSoftware)
        {
            continue;
        }
        if (adapter->reason < mrhi_leftOutOpen || adapter->reason > mrhi_leftOutLimit)
        {
            adapter->reason = mrhi_leftOutOpen;
        }
        leftOut->adapters[kept++] = *adapter;
    }
    leftOut->count = kept;
}

// Fills the instance's found adapters with those that suit the search,
// best first and no more than it asks for: how many, and whether some that
// the instance has no room for may belong among them.
static size_t Gather(mrhiInstance* instance, const mrhiPending* search, bool* fullOut)
{
    *fullOut = false;
    if (instance->driver.vtable == nullptr)
    {
        return 0;
    }
    const uint32_t room = instance->limits.adapters;
    const uint32_t wanted = search->maxAdapters;
    mrhiDriverSearch asked = AskedOf(instance, search);
    for (;;)
    {
        instance->leftOut.count = 0;
        size_t total = instance->driver.vtable->getAdapters(
            instance->driver.self, &asked, instance->found, room, &instance->leftOut);
        TrustLeftOut(instance, search->allowSoftware);
        size_t count = total < room ? total : room;
        size_t kept = 0;
        for (size_t i = 0; i < count; ++i)
        {
            if (Suits(instance, search, &instance->found[i]))
            {
                instance->found[kept++] = instance->found[i];
            }
        }
        // A driver that found as many as it was asked for may know more, in
        // place of those that did not suit. One past the room tells that
        // there are some.
        if (kept < wanted && total == asked.most && asked.most <= room)
        {
            const uint32_t missing = wanted - (uint32_t)kept;
            asked.most = missing <= room - asked.most ? asked.most + missing : room + 1;
            continue;
        }
        SortFound(instance, kept, search->preference);
        // One that was not read may be better than those kept, unless the
        // driver's own order is the one asked for.
        *fullOut = total > room &&
                   (wanted == 0 || kept < wanted || search->preference != mrhi_powerDefault);
        return wanted > 0 && kept > wanted ? wanted : kept;
    }
}

// Lists the first count adapters found, each in the slot it had or a free
// one, and makes the ids of all others stale.
static void PlaceFound(mrhiInstance* instance, size_t count)
{
    const uint32_t slots = instance->limits.adapters;
    for (uint32_t i = 0; i < slots; ++i)
    {
        instance->slots[i].seen = false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        uint32_t slot = SlotOf(instance, instance->found[i].handle);
        if (slot < slots)
        {
            instance->slots[slot].seen = true;
        }
    }
    // The adapters gone leave their slots first: only then is there one
    // for each adapter found.
    for (uint32_t i = 0; i < slots; ++i)
    {
        if (instance->slots[i].inUse && !instance->slots[i].seen)
        {
            instance->slots[i].inUse = false;
            ++instance->slots[i].generation;
        }
    }
    instance->listed = 0;
    for (size_t i = 0; i < count; ++i)
    {
        uint32_t slot = SlotOf(instance, instance->found[i].handle);
        slot = slot < slots ? slot : FreeSlot(instance);
        MRHI_ASSERT(slot < slots);
        instance->slots[slot].inUse = true;
        instance->slots[slot].adapter = instance->found[i];
        instance->listing[instance->listed++] = slot;
    }
}

mrhiResult mrhiRefreshAdapters(mrhiInstance* instance, const mrhiPending* search)
{
    // A surface that ended before the answer leaves no adapter to list.
    bool ended = search->compatibleSurface.index1 != 0 &&
                 mrhiFindSurface(instance, search->compatibleSurface) == 0;
    bool full = false;
    instance->leftOut.count = 0;
    PlaceFound(instance, ended ? 0 : Gather(instance, search, &full));
    if (ended)
    {
        return mrhi_errorStale;
    }
    return full ? mrhi_errorCapacity : mrhi_success;
}

// Whether a program may ask for the limits, as for a device.
MRHI_NODISCARD static bool LimitsAskable(const mrhiLimits* limits)
{
    const mrhiLimits floor = mrhiDefaultLimits();
    return mrhiLimitsWithin(&floor, limits) && mrhiAlignmentsValid(limits);
}

mrhiResult mrhiInstance_RequestAdapters(mrhiInstance* instance, const mrhiAdapterRequestDef* def,
                                        mrhiRequestId* requestOut)
{
    if (requestOut != nullptr)
    {
        *requestOut = (mrhiRequestId){0};
    }
    if (instance == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (instance->allocatorGuard.busy)
    {
        return mrhiInstanceBusy(instance);
    }
    if (def == nullptr || requestOut == nullptr || def->cookie != ADAPTER_REQUEST_DEF_COOKIE ||
        (uint32_t)def->preference > mrhi_powerHigh || !LimitsAskable(&def->limits))
    {
        return mrhiMisuse(instance, mrhi_diagnosticAdapterRequestDef);
    }
    mrhiResult chain = mrhiCheckChain(def->next, nullptr, 0, instance->limits.chainDepth);
    if (chain != mrhi_success)
    {
        return chain == mrhi_errorInvalid ? mrhiMisuse(instance, mrhi_diagnosticDefHeader) : chain;
    }
    if (def->compatibleSurface.index1 != 0 &&
        mrhiFindSurface(instance, def->compatibleSurface) == 0)
    {
        return mrhi_errorStale;
    }
    if (!mrhiHasRoomForAnswer(instance))
    {
        return mrhi_errorCapacity;
    }
    uint32_t request = mrhiNextRequest(instance);
    const mrhiPending search = {
        .request = request,
        .kind = mrhiPendingAdapters,
        .preference = def->preference,
        .allowSoftware = def->allowSoftware,
        .compatibleSurface = def->compatibleSurface,
        .features = def->features,
        .limits = def->limits,
        .maxAdapters = def->maxAdapters,
    };
    if (instance->driver.vtable != nullptr)
    {
        const mrhiDriverSearch asked = AskedOf(instance, &search);
        mrhiResult status =
            instance->driver.vtable->requestAdapters(instance->driver.self, &asked, request);
        if (status != mrhi_success)
        {
            return status;
        }
    }
    mrhiAddPending(instance, search);
    if (instance->driver.vtable == nullptr)
    {
        mrhiAnswerNow(instance, request, mrhi_success);
    }
    *requestOut = (mrhiRequestId){request, 1};
    return mrhi_success;
}

static mrhiResult ListAdapters(mrhiInstance* instance, mrhiAdapterId* adapters, size_t capacity,
                               size_t* countOut)
{
    if (instance == nullptr || countOut == nullptr || (adapters == nullptr && capacity > 0))
    {
        return instance == nullptr ? mrhi_errorInvalid
                                   : mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    for (uint32_t i = 0; i < instance->listed && i < capacity; ++i)
    {
        uint32_t slot = instance->listing[i];
        adapters[i] = (mrhiAdapterId){slot + 1, instance->slots[slot].generation};
    }
    *countOut = instance->listed;
    return mrhi_success;
}

mrhiResult mrhiInstance_GetAdapters(mrhiInstance* instance, mrhiAdapterId* adaptersOut,
                                    size_t capacity, size_t* countOut)
{
    return mrhiClearFailed(ListAdapters(instance, adaptersOut, capacity, countOut), adaptersOut,
                           capacity * sizeof(mrhiAdapterId), countOut);
}

static mrhiResult ListLeftOut(mrhiInstance* instance, mrhiLeftOutAdapter* adapters, size_t capacity,
                              size_t* countOut)
{
    if (instance == nullptr || countOut == nullptr || (adapters == nullptr && capacity > 0))
    {
        return instance == nullptr ? mrhi_errorInvalid
                                   : mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    for (uint32_t i = 0; i < instance->leftOut.count && i < capacity; ++i)
    {
        mrhiOutLeftOutAdapter(&adapters[i], &instance->leftOut.adapters[i]);
    }
    *countOut = instance->leftOut.count;
    return mrhi_success;
}

mrhiResult mrhiInstance_GetLeftOutAdapters(mrhiInstance* instance, mrhiLeftOutAdapter* adaptersOut,
                                           size_t capacity, size_t* countOut)
{
    return mrhiClearFailed(ListLeftOut(instance, adaptersOut, capacity, countOut), adaptersOut,
                           capacity * sizeof(mrhiLeftOutAdapter), countOut);
}

const mrhiDriverAdapter* mrhiFindAdapter(const mrhiInstance* instance, mrhiAdapterId adapter)
{
    uint32_t slot = adapter.index1 - 1;
    if (adapter.index1 == 0 || slot >= instance->limits.adapters || !instance->slots[slot].inUse ||
        instance->slots[slot].generation != adapter.generation)
    {
        return nullptr;
    }
    return &instance->slots[slot].adapter;
}

mrhiResult mrhiAdapter_GetInfo(mrhiInstance* instance, mrhiAdapterId adapter,
                               mrhiAdapterInfo* infoOut)
{
    mrhiClearOutput(infoOut, sizeof(*infoOut));
    if (instance == nullptr || infoOut == nullptr)
    {
        return instance == nullptr ? mrhi_errorInvalid
                                   : mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    const mrhiDriverAdapter* found = mrhiFindAdapter(instance, adapter);
    if (found == nullptr)
    {
        return mrhi_errorStale;
    }
    mrhiOutAdapterInfo(infoOut, &found->info);
    return mrhi_success;
}

mrhiResult mrhiAdapter_GetFeatures(mrhiInstance* instance, mrhiAdapterId adapter,
                                   mrhiFeatures* featuresOut)
{
    mrhiClearOutput(featuresOut, sizeof(*featuresOut));
    if (instance == nullptr || featuresOut == nullptr)
    {
        return instance == nullptr ? mrhi_errorInvalid
                                   : mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    const mrhiDriverAdapter* found = mrhiFindAdapter(instance, adapter);
    if (found == nullptr)
    {
        return mrhi_errorStale;
    }
    mrhiOutFeatures(featuresOut, &found->features);
    return mrhi_success;
}

mrhiResult mrhiAdapter_GetLimits(mrhiInstance* instance, mrhiAdapterId adapter,
                                 mrhiLimits* limitsOut)
{
    mrhiClearOutput(limitsOut, sizeof(*limitsOut));
    if (instance == nullptr || limitsOut == nullptr)
    {
        return instance == nullptr ? mrhi_errorInvalid
                                   : mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    const mrhiDriverAdapter* found = mrhiFindAdapter(instance, adapter);
    if (found == nullptr)
    {
        return mrhi_errorStale;
    }
    mrhiOutLimits(limitsOut, &found->limits);
    return mrhi_success;
}

mrhiResult mrhiAdapter_GetFormatCaps(mrhiInstance* instance, mrhiAdapterId adapter,
                                     mrhiFormat format, mrhiFormatCaps* capsOut)
{
    mrhiClearOutput(capsOut, sizeof(*capsOut));
    if (instance == nullptr || capsOut == nullptr || !mrhiIsFormatKnown(format))
    {
        return instance == nullptr ? mrhi_errorInvalid
                                   : mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    const mrhiDriverAdapter* found = mrhiFindAdapter(instance, adapter);
    if (found == nullptr)
    {
        return mrhi_errorStale;
    }
    const mrhiFormatCaps caps = mrhiAdapterFormatCaps(instance, found, format);
    mrhiOutFormatCaps(capsOut, &caps);
    return mrhi_success;
}
