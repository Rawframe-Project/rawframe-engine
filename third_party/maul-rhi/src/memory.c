// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The frame's memory and stores: declared resources are placed by
// lifetime, in first-use order, each at the lowest aligned offset clear
// of every placed resource whose kept passes it meets; and a target's
// store is kept only when something later reads it or the texture
// outlives the frame.

#include "device_core.h"
#include "invariant.h"
#include "outputs.h"

#include "generated/out_copies.h"

#include <stdckdint.h>

// Whether two resources' kept passes meet.
MRHI_NODISCARD static bool Meets(const mrhiFrameResource* a, const mrhiFrameResource* b)
{
    return a->firstPass <= b->lastPass && b->firstPass <= a->lastPass;
}

// Rounds an offset up to an alignment, a power of two: false when it
// overflows.
MRHI_NODISCARD static bool AlignUp(uint64_t offset, uint64_t alignment, uint64_t* out)
{
    uint64_t sum = 0;
    if (ckd_add(&sum, offset, alignment - 1))
    {
        return false;
    }
    *out = sum & ~(alignment - 1);
    return true;
}

// Whether two declared textures are of one shape, format and usage, and so
// take the same memory.
MRHI_NODISCARD static bool IsAlike(const mrhiTextureDef* a, const mrhiTextureDef* b)
{
    bool same = a->kind == b->kind && a->format == b->format && a->width == b->width &&
                a->height == b->height && a->depthOrLayers == b->depthOrLayers &&
                a->mipLevels == b->mipLevels && a->sampleCount == b->sampleCount &&
                a->usage == b->usage;
    for (uint32_t i = 0; same && i < MRHI_VIEW_FORMATS; ++i)
    {
        same = a->viewFormats[i] == b->viewFormats[i];
    }
    return same;
}

// What a declared texture takes. Asking costs a driver much, and frames
// declare the same textures in the same order, so the answers are kept and
// each is looked for from the one after the last. The driver is asked for
// what is not among them, which takes the place of the oldest.
static const mrhiMeasuredTexture* MeasureTexture(mrhiDevice* device, const mrhiTextureDef* def)
{
    uint32_t held = device->measuredCount < MRHI_MEASURED_TEXTURES ? device->measuredCount
                                                                   : MRHI_MEASURED_TEXTURES;
    uint32_t at = device->measuredAt;
    for (uint32_t i = 0; i < held; ++i)
    {
        at = at + 1 < held ? at + 1 : 0;
        if (IsAlike(&device->measured[at].def, def))
        {
            device->measuredAt = at;
            return &device->measured[at];
        }
    }
    at = device->measuredCount++ % MRHI_MEASURED_TEXTURES;
    device->measuredAt = at;
    mrhiMeasuredTexture* made = &device->measured[at];
    *made = (mrhiMeasuredTexture){.def = *def};
    device->driver.vtable->textureMemory(device->driver.self, def, &made->bytes, &made->alignment);
    return made;
}

// The bytes a declared resource takes with its derived usages, and their
// alignment.
static void Measure(mrhiDevice* device, const mrhiFrameResource* resource, uint64_t* bytesOut,
                    uint64_t* alignmentOut)
{
    if (resource->kind == mrhiFrameTexture)
    {
        mrhiTextureDef def = resource->texture;
        def.usage = resource->usage;
        const mrhiMeasuredTexture* measured = MeasureTexture(device, &def);
        *bytesOut = measured->bytes;
        *alignmentOut = measured->alignment;
        return;
    }
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = mrhiBufferAllocation(resource->size);
    def.usage = resource->usage;
    device->driver.vtable->bufferMemory(device->driver.self, &def, bytesOut, alignmentOut);
}

// Whether a range of the frame's memory is clear of every placed resource
// whose kept passes meet the resource's. Only an assertion calls it, which
// a release build compiles away.
MRHI_NODISCARD [[maybe_unused]] static bool ClearOfOthers(const mrhiDevice* device,
                                                          const mrhiFrameResource* resource,
                                                          uint64_t offset, uint64_t end)
{
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        const mrhiFrameResource* other = &device->frameResources[i];
        if (other->placed && Meets(resource, other) && other->memoryOffset < end &&
            offset < other->memoryOffset + other->memoryBytes)
        {
            return false;
        }
    }
    return true;
}

// Places one resource: the lowest aligned offset past the placed ones it
// meets, all before it in the list, taken in offset order. False when the
// offsets overflow.
MRHI_NODISCARD static bool PlaceOne(mrhiDevice* device, mrhiFrameResource* resource, uint64_t bytes,
                                    uint64_t alignment)
{
    uint32_t* order = device->frameOrder;
    uint32_t count = 0;
    uint32_t next = 0;
    for (uint32_t slot = device->framePlaced; &device->frameResources[slot - 1] != resource;
         slot = next)
    {
        const mrhiFrameResource* other = &device->frameResources[slot - 1];
        next = other->nextPlaced;
        if (!other->placed || !Meets(resource, other))
        {
            continue;
        }
        // Insertion keeps them in offset order.
        uint32_t at = count++;
        while (at > 0 && device->frameResources[order[at - 1]].memoryOffset > other->memoryOffset)
        {
            order[at] = order[at - 1];
            --at;
        }
        order[at] = slot - 1;
    }
    uint64_t offset = 0;
    uint64_t end = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const mrhiFrameResource* other = &device->frameResources[order[i]];
        if (ckd_add(&end, offset, bytes))
        {
            return false;
        }
        if (end <= other->memoryOffset)
        {
            break;
        }
        // What a new resource meets all meet each other, so they are apart
        // in memory and their ends rise with their offsets.
        if (!AlignUp(other->memoryOffset + other->memoryBytes, alignment, &offset))
        {
            return false;
        }
    }
    if (ckd_add(&end, offset, bytes))
    {
        return false;
    }
    MRHI_ASSERT(ClearOfOthers(device, resource, offset, end));
    resource->placed = true;
    resource->memoryOffset = offset;
    resource->memoryBytes = bytes;
    device->frameMemory = end > device->frameMemory ? end : device->frameMemory;
    return true;
}

// Lists the declared resources kept passes use, unplaced, by the program's
// first pass and then by slot, so that fills change no order: a list for
// each first pass, filled from the last slot back, then joined from the
// last pass back.
static void ListDeclared(mrhiDevice* device)
{
    uint32_t* heads = device->frameCounts;
    for (uint32_t pass = 0; pass <= device->framePassCount; ++pass)
    {
        heads[pass] = 0;
    }
    for (uint32_t slot = device->frameResourceCount; slot > 0; --slot)
    {
        mrhiFrameResource* resource = &device->frameResources[slot - 1];
        resource->placed = false;
        resource->memoryOffset = 0;
        resource->memoryBytes = 0;
        bool declared = resource->kind == mrhiFrameTexture || resource->kind == mrhiFrameBuffer;
        if (declared && resource->firstPass != 0)
        {
            // A filled one is used first by the library's pass before the
            // program's, which must not put it before the others of that.
            uint32_t first = resource->firstPass + (resource->fill != mrhi_transientFillNone);
            resource->nextPlaced = heads[first];
            heads[first] = slot;
        }
    }
    device->framePlaced = 0;
    for (uint32_t pass = device->framePassCount; pass > 0; --pass)
    {
        uint32_t last = heads[pass];
        while (last != 0 && device->frameResources[last - 1].nextPlaced != 0)
        {
            last = device->frameResources[last - 1].nextPlaced;
        }
        if (last != 0)
        {
            device->frameResources[last - 1].nextPlaced = device->framePlaced;
            device->framePlaced = heads[pass];
        }
    }
}

mrhiResult mrhiPlace(mrhiDevice* device)
{
    device->frameMemory = 0;
    ListDeclared(device);
    uint32_t next = 0;
    for (uint32_t slot = device->framePlaced; slot != 0; slot = next)
    {
        mrhiFrameResource* resource = &device->frameResources[slot - 1];
        next = resource->nextPlaced;
        uint64_t bytes = 0;
        uint64_t alignment = 1;
        Measure(device, resource, &bytes, &alignment);
        // An alignment of zero, or one not a power of two, would place
        // resources over each other, and a size of all ones is how D3D12
        // tells of an error: the driver has failed.
        bool good = bytes != UINT64_MAX && alignment != 0 && (alignment & (alignment - 1)) == 0;
        if (bytes > 0 && (!good || !PlaceOne(device, resource, bytes, alignment)))
        {
            // It is asked again for the next frame, as it may fail once.
            device->measuredCount = 0;
            return good ? mrhi_errorCapacity : mrhi_errorPlatform;
        }
    }
    return mrhi_success;
}

// Whether a kept pass after a use's own reads the part it covers.
MRHI_NODISCARD static bool ReadLater(const mrhiDevice* device, const mrhiFrameUse* part,
                                     uint8_t planes)
{
    const mrhiFrameResource* resource = &device->frameResources[part->resource - 1];
    uint32_t partBase = 0;
    uint32_t partCount = 0;
    mrhiTrackedLayers(resource, part, &partBase, &partCount);
    for (uint32_t at = part->next; at != 0; at = device->frameUses[at - 1].next)
    {
        const mrhiFrameUse* use = &device->frameUses[at - 1];
        uint32_t useBase = 0;
        uint32_t useCount = 0;
        mrhiTrackedLayers(resource, use, &useBase, &useCount);
        bool meets = (use->planes & planes) != 0 && use->baseMip < part->baseMip + part->mipCount &&
                     part->baseMip < use->baseMip + use->mipCount &&
                     useBase < partBase + partCount && partBase < useBase + useCount;
        if (meets && use->reads && use->pass > part->pass && device->framePasses[use->pass].kept)
        {
            return true;
        }
    }
    return false;
}

// A target's store: its own, kept only when the texture outlives the
// frame or a later kept pass reads the part.
static mrhiStoreOp Store(const mrhiDevice* device, const mrhiFrameUse* use, mrhiStoreOp asked,
                         uint8_t planes)
{
    const mrhiFrameResource* resource = &device->frameResources[use->resource - 1];
    bool kept = mrhiOutlivesFrame(resource) || ReadLater(device, use, planes);
    return asked == mrhi_storeKeep && kept ? mrhi_storeKeep : mrhi_storeDiscard;
}

void mrhiDeriveStores(mrhiDevice* device)
{
    for (uint32_t p = 0; p < device->framePassCount; ++p)
    {
        mrhiFramePass* pass = &device->framePasses[p];
        const mrhiFrameUse* uses = &device->frameUses[pass->firstUse];
        // A location without a target stores nothing; the uses skip it.
        for (uint32_t c = 0; c < MRHI_MAX_COLOR_TARGETS; ++c)
        {
            pass->colorStores[c] = mrhi_storeDiscard;
        }
        uint32_t color = 0;
        for (uint32_t i = 0; i < pass->useCount; ++i)
        {
            if (uses[i].use == mrhiUseColorTarget)
            {
                while (pass->colorTargets[color].resource.index1 == 0)
                {
                    ++color;
                }
                pass->colorStores[color] =
                    Store(device, &uses[i], pass->colorTargets[color].store, 1);
                ++color;
            }
            else if (uses[i].use == mrhiUseDepthTarget)
            {
                pass->depthStore = Store(device, &uses[i], pass->depthTarget.depthStore, 1);
                pass->stencilStore = Store(device, &uses[i], pass->depthTarget.stencilStore, 2);
            }
        }
    }
}

mrhiResult mrhiPass_GetPlan(mrhiDevice* device, mrhiPassId pass, mrhiPassPlan* planOut)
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
    const mrhiFramePass* planned = mrhiFindPass(device, pass);
    if (planned == nullptr)
    {
        return mrhi_errorStale;
    }
    mrhiPassPlan plan = {
        .kept = planned->kept,
        .depthStore = planned->depthStore,
        .stencilStore = planned->stencilStore,
    };
    for (uint32_t i = 0; i < MRHI_MAX_COLOR_TARGETS; ++i)
    {
        plan.colorStores[i] = planned->colorStores[i];
    }
    mrhiOutPassPlan(planOut, &plan);
    return mrhi_success;
}
