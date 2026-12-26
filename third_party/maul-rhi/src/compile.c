// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The frame's compile: passes are culled from the frame's outputs
// backwards, at the granularity of whole resources, the kept ones are
// planned, and the usages they make of each declared texture are
// checked against its format. Declaration order stays execution
// order. The frame's first pass is the library's own: it clears each
// buffer and texture no frame has run with yet, the first time a frame
// imports it, so that every backend's new object reads as zeros. A
// texture of one mip and layer whose first use clears it whole as a
// target is left out, since nothing could see its zeros. A device made
// with fillTransients has another library pass before each of the
// program's (fill.c).

#include "capabilities_core.h"
#include "device_core.h"
#include "encoder_core.h"
#include "invariant.h"
#include "label.h"
#include "outputs.h"

#include <string.h>

// The library's first pass's label, which debuggers show.
static const char s_zeroLabel[] = "maul-rhi: zero new objects";

void mrhiBeginZeroPass(mrhiDevice* device)
{
    device->framePasses[0] = (mrhiFramePass){
        .passClass = mrhi_passTransfer,
        .runs = mrhi_passTransfer,
        .library = true,
        .firstUse = device->budgets.frameAccesses,
        .labelLength = MAUL_RHI_LABELS ? (uint32_t)(sizeof(s_zeroLabel) - 1) : 0,
    };
    if (MAUL_RHI_LABELS)
    {
        memcpy(device->frameLabels, s_zeroLabel, sizeof(s_zeroLabel) - 1);
    }
    device->framePassCount = MRHI_LIBRARY_PASSES;
}

mrhiFrameUse mrhiWholeCopy(const mrhiDevice* device, uint32_t slot)
{
    const mrhiFrameResource* object = &device->frameResources[slot - 1];
    const mrhiTextureDef* def = &object->texture;
    bool texture = object->kind == mrhiImportedTexture || object->kind == mrhiFrameTexture;
    return (mrhiFrameUse){
        .resource = slot,
        .use = mrhi_accessCopyDestination,
        .state = mrhi_stateCopyDestination,
        .planes = texture ? mrhiFormatPlanes(def->format) : 1,
        .writes = true,
        .mipCount = texture ? def->mipLevels : 1,
        .layerCount = texture && def->kind != mrhi_texture3d ? def->depthOrLayers : 1,
    };
}

void mrhiZeroOnFirstUse(mrhiDevice* device, uint32_t resource)
{
    mrhiFramePass* pass = &device->framePasses[0];
    // A frame imports each object once, so its fresh ones fit.
    MRHI_ASSERT(pass->useCount < device->budgets.frameResources);
    uint32_t use = pass->firstUse + pass->useCount++;
    device->frameUses[use] = mrhiWholeCopy(device, resource);
    mrhiLinkUse(device, use, 0);
}

bool mrhiClearsWhole(const mrhiDevice* device, const mrhiFramePass* pass, uint32_t slot)
{
    const mrhiTextureDef* def = &device->frameResources[slot - 1].texture;
    if (def->mipLevels != 1 || def->depthOrLayers != 1 || def->kind == mrhi_texture3d)
    {
        return false;
    }
    // A pass uses a target's one subresource in no other way, as its uses'
    // scope allows.
    for (uint32_t c = 0; c < pass->colorTargetCount; ++c)
    {
        const mrhiColorTarget* color = &pass->colorTargets[c];
        if (color->resource.index1 == slot)
        {
            return color->load == mrhi_loadClear && color->store == mrhi_storeKeep;
        }
    }
    const mrhiDepthTarget* depth = &pass->depthTarget;
    return depth->resource.index1 == slot && !depth->readOnly &&
           depth->depthLoad == mrhi_loadClear && depth->depthStore == mrhi_storeKeep &&
           (!mrhiFormatHasStencil(def->format) ||
            (depth->stencilLoad == mrhi_loadClear && depth->stencilStore == mrhi_storeKeep));
}

// Leaves out of the first pass the textures whose first use clears them
// whole anyway, and out of their linked uses. Those it keeps move up the
// table, where their resources' links follow them.
static void ElideZeroes(mrhiDevice* device)
{
    mrhiFramePass* pass = &device->framePasses[0];
    mrhiFrameUse* uses = &device->frameUses[pass->firstUse];
    uint32_t count = 0;
    for (uint32_t i = 0; i < pass->useCount; ++i)
    {
        mrhiFrameResource* resource = &device->frameResources[uses[i].resource - 1];
        // The first use in the program's passes is linked after the
        // library's.
        const mrhiFramePass* first =
            uses[i].next == 0 ? nullptr
                              : &device->framePasses[device->frameUses[uses[i].next - 1].pass];
        if (resource->kind == mrhiImportedTexture && first != nullptr &&
            mrhiClearsWhole(device, first, uses[i].resource))
        {
            resource->firstUse = uses[i].next;
            continue;
        }
        uses[count] = uses[i];
        resource->firstUse = pass->firstUse + ++count;
        resource->lastUse = uses[i].next == 0 ? resource->firstUse : resource->lastUse;
    }
    pass->useCount = count;
}

// Records the library's clears once the compile kept their passes, from
// the start of the arena, which holds a chunk for each
// MRHI_CHUNK_COMMANDS of the frameResources clears past the program's
// chunks, and one more for each pass that may fill. Then the program's
// passes may take their own frameCommandBytes past them.
static void RecordClears(mrhiDevice* device)
{
    uint32_t passes = device->fillTransients ? device->framePassCount : MRHI_LIBRARY_PASSES;
    for (uint32_t p = 0; p < passes; ++p)
    {
        mrhiFramePass* pass = &device->framePasses[p];
        for (uint32_t i = 0; pass->library && pass->kept && i < pass->useCount; ++i)
        {
            uint32_t object = device->frameUses[pass->firstUse + i].resource;
            const mrhiFrameResource* resource = &device->frameResources[object - 1];
            bool texture = resource->kind == mrhiImportedTexture;
            const mrhiCommand command =
                resource->fill != mrhi_transientFillNone
                    ? mrhiFillOf(device, object)
                    : (mrhiCommand){
                          .type = texture ? mrhiCommandClearTexture : mrhiCommandClearBuffer,
                          .a = object,
                          .d = texture ? 0 : mrhiBufferAllocation(resource->size),
                      };
            mrhiCommand* record = mrhiTakeCommands(device, pass, (mrhiCommandType)command.type, 1);
            MRHI_ASSERT(record != nullptr);
            record[0] = command;
        }
    }
    device->frameChunkLimit = device->frameProgramChunks +
                              atomic_load_explicit(&device->frameChunksTaken, memory_order_relaxed);
}

void mrhiMarkZeroed(mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        const mrhiFrameResource* resource = &device->frameResources[i];
        // An object destroyed while the frame was open may have given its
        // slot to a new one, which is still fresh.
        if (resource->kind == mrhiImportedTexture &&
            mrhiPoolIsLive(&device->textures, resource->index1, resource->generation))
        {
            // Zeroed, or cleared whole by its first use.
            device->textureSlots[resource->index1 - 1].fresh = false;
        }
        if (resource->kind != mrhiImportedBuffer ||
            !mrhiPoolIsLive(&device->buffers, resource->index1, resource->generation))
        {
            continue;
        }
        mrhiBufferSlot* slot = &device->bufferSlots[resource->index1 - 1];
        // A fresh buffer the frame imported was cleared in it.
        slot->fresh = false;
        slot->zeroState = resource->zeroState && resource->lastPass <= MRHI_LIBRARY_PASSES &&
                          resource->finalState == mrhi_stateCopyDestination;
    }
}

// Culls the passes from the last: a pass is kept when it never culls, or
// writes an imported resource or one a kept pass after it reads. A kept
// pass needs what it reads, and gives each resource its usages.
static void Cull(mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        device->frameResources[i].needed = false;
        device->frameResources[i].usage = 0;
    }
    for (uint32_t p = device->framePassCount; p-- > 0;)
    {
        mrhiFramePass* pass = &device->framePasses[p];
        const mrhiFrameUse* uses = &device->frameUses[pass->firstUse];
        bool kept = pass->neverCull;
        for (uint32_t i = 0; i < pass->useCount; ++i)
        {
            const mrhiFrameResource* resource = &device->frameResources[uses[i].resource - 1];
            kept = kept || (uses[i].writes && (mrhiOutlivesFrame(resource) || resource->needed));
        }
        pass->kept = kept;
        for (uint32_t i = 0; i < pass->useCount && kept; ++i)
        {
            mrhiFrameResource* resource = &device->frameResources[uses[i].resource - 1];
            resource->needed = resource->needed || uses[i].reads;
            resource->usage |= mrhiUsageOf(resource, uses[i].use);
        }
    }
}

// Notes a class that a pass's resources are used by.
static void MarkUsers(mrhiDevice* device, const mrhiFramePass* pass, mrhiPassClass runs)
{
    for (uint32_t i = 0; i < pass->useCount; ++i)
    {
        uint32_t resource = device->frameUses[pass->firstUse + i].resource;
        device->frameResources[resource - 1].usedBy |= (uint8_t)(1u << runs);
    }
}

// The classes, a bit each, that use the part of its resource a transfer
// pass's use covers. The library's own passes count for none.
static uint32_t UsersOf(const mrhiDevice* device, const mrhiFrameUse* use)
{
    const mrhiFrameResource* resource = &device->frameResources[use->resource - 1];
    if (resource->usedBy == 0 || resource->kind == mrhiFrameBuffer ||
        resource->kind == mrhiImportedBuffer)
    {
        return resource->usedBy;
    }
    uint32_t users = 0;
    for (uint32_t at = resource->firstUse; at != 0 && users != resource->usedBy;)
    {
        const mrhiFrameUse* other = &device->frameUses[at - 1];
        const mrhiFramePass* pass = &device->framePasses[other->pass];
        if (pass->kept && !pass->library && pass->runs != mrhi_passTransfer &&
            mrhiUsesMeet(resource, use, other))
        {
            users |= 1u << pass->runs;
        }
        at = other->next;
    }
    return users;
}

// Lets a transfer pass run as a class that uses what it copies: whether
// there is one. The library's own marks nothing.
MRHI_NODISCARD static bool JoinUsers(mrhiDevice* device, mrhiFramePass* pass)
{
    uint32_t users = 0;
    for (uint32_t i = 0; i < pass->useCount; ++i)
    {
        users |= UsersOf(device, &device->frameUses[pass->firstUse + i]);
    }
    if (users == 0)
    {
        return false;
    }
    pass->runs =
        (users & (1u << mrhi_passGraphics)) != 0 ? mrhi_passGraphics : mrhi_passAsyncCompute;
    if (!pass->library)
    {
        MarkUsers(device, pass, pass->runs);
    }
    return true;
}

// Chooses the class each pass runs as: its own, but for a transfer pass
// that shares a buffer, or a part of a texture, with a pass of another class,
// which runs as that one, graphics first. On a queue of its own its copies
// would wait for what used the part before, and what uses it after would
// wait for them, so that the two queues took turns. Only copies of what
// nothing else in the frame touches run beside it, as those of a level, or
// of a texture's next mip, streamed for a later one.
// A transfer pass moved so takes with it those it shares a part with, but
// for the library's own, which zeroes the objects of many passes.
static void ChooseQueues(mrhiDevice* device)
{
    if (!MRHI_CLASS_QUEUES)
    {
        return;
    }
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        device->frameResources[i].usedBy = 0;
    }
    for (uint32_t p = 0; p < device->framePassCount; ++p)
    {
        mrhiFramePass* pass = &device->framePasses[p];
        pass->runs = pass->passClass;
        if (pass->kept && pass->runs != mrhi_passTransfer)
        {
            MarkUsers(device, pass, pass->runs);
        }
    }
    // Copies that lead to a pass are met from the last on, those that lead
    // away from one from the first on, so the sweeps take turns. Each but the
    // last has moved a pass, so they end.
    bool moved = true;
    for (uint32_t sweep = 0; moved; ++sweep)
    {
        moved = false;
        for (uint32_t i = 0; i < device->framePassCount; ++i)
        {
            uint32_t p = sweep % 2 == 0 ? device->framePassCount - 1 - i : i;
            mrhiFramePass* pass = &device->framePasses[p];
            if (pass->kept && !pass->native && pass->runs == mrhi_passTransfer &&
                JoinUsers(device, pass) && !pass->library)
            {
                moved = true;
            }
        }
    }
}

// Whether the uses linked from the resources are the passes' uses, every
// one once and in pass order: what the plan, and the checks of it that
// follow the links, stand on. Only an assertion calls it.
MRHI_NODISCARD [[maybe_unused]] static bool AreLinked(const mrhiDevice* device)
{
    uint64_t linked = 0;
    uint64_t made = 0;
    for (uint32_t slot = 1; slot <= device->frameResourceCount; ++slot)
    {
        const mrhiFrameResource* resource = &device->frameResources[slot - 1];
        uint32_t last = 0;
        uint32_t pass = 0;
        for (uint32_t at = resource->firstUse; at != 0; at = device->frameUses[at - 1].next)
        {
            const mrhiFrameUse* use = &device->frameUses[at - 1];
            const mrhiFramePass* maker = &device->framePasses[use->pass];
            // Within a pass the links rise too, so none can turn back.
            bool rises = last == 0 || use->pass > pass || (use->pass == pass && at > last);
            if (!rises || use->resource != slot || at <= maker->firstUse ||
                at > maker->firstUse + maker->useCount)
            {
                return false;
            }
            last = at;
            pass = use->pass;
            ++linked;
        }
        if (last != resource->lastUse)
        {
            return false;
        }
    }
    for (uint32_t p = 0; p < device->framePassCount; ++p)
    {
        made += device->framePasses[p].useCount;
    }
    return linked == made;
}

mrhiResult mrhiCompile(mrhiDevice* device)
{
    ElideZeroes(device);
    if (device->fillTransients)
    {
        mrhiDropFills(device);
    }
    MRHI_ASSERT(AreLinked(device));
    Cull(device);
    ChooseQueues(device);
    mrhiResult status = mrhiPlan(device);
    // The first plan says which kept pass uses each transient first.
    if (status == mrhi_success && device->fillTransients)
    {
        mrhiAddFills(device);
        MRHI_ASSERT(AreLinked(device));
        ChooseQueues(device);
        status = mrhiPlan(device);
    }
    if (status != mrhi_success)
    {
        return status;
    }
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        mrhiFrameResource* resource = &device->frameResources[i];
        if (resource->kind != mrhiFrameTexture || resource->usage == 0)
        {
            continue;
        }
        resource->usage |= resource->transient ? mrhi_textureTransient : 0u;
        mrhiTextureDef def = resource->texture;
        def.usage = resource->usage;
        status = mrhiCheckTextureUsage(device, &def);
        if (status != mrhi_success)
        {
            return status;
        }
    }
    if (device->fillTransients)
    {
        mrhiUseFills(device);
    }
    status = mrhiPlace(device);
    if (status == mrhi_success)
    {
        status = mrhiPlanAliasing(device);
    }
    if (status != mrhi_success)
    {
        return status;
    }
    mrhiOrderPasses(device);
    mrhiDeriveStores(device);
    RecordClears(device);
    device->frameCompiled = true;
    return mrhi_success;
}

mrhiResult mrhiDevice_CompileFrame(mrhiDevice* device)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (!device->frameOpen || device->frameCompiled)
    {
        return mrhi_errorState;
    }
    return mrhiCompile(device);
}

mrhiResult mrhiPass_IsKept(mrhiDevice* device, mrhiPassId pass, bool* keptOut)
{
    mrhiClearOutput(keptOut, sizeof(*keptOut));
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (keptOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    if (!device->frameOpen || !device->frameCompiled)
    {
        return mrhi_errorState;
    }
    const mrhiFramePass* asked = mrhiFindPass(device, pass);
    if (asked == nullptr)
    {
        return mrhi_errorStale;
    }
    *keptOut = asked->kept;
    return mrhi_success;
}
