// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Textures shared with a device in another process: made with
// mrhi_textureShared on one side, opened from its description on the
// other. The two sides take turns on it, the maker's first, each turn
// ordered after the other side's by the texture's timeline. Each side
// counts its own turns, so no value of the timeline ever crosses between
// them: the maker's turns begin at even values, 0 the first, the
// opener's at odd ones, and a hand-over signals the value after its
// turn's. A frame imports a shared texture only once its turn has begun
// on the GPU, so no frame waits on another device. A side's turn has
// begun when the timeline holds exactly its value, so a texture opened
// from an export whose turn has passed is never ready, and a device
// opens each export once, by its id, so that no two of its textures
// take the opener's turns at once.

#include "capabilities_core.h"
#include "device_core.h"
#include "label.h"
#include "outputs.h"

#include "generated/out_copies.h"

#define SHARED_TEXTURE_DEF_COOKIE 0x6D727374u

// The latest turn an export may name: 2^62.
#define MAX_EXPORTED_TURN (UINT64_C(1) << 62)

mrhiSharedTextureDef mrhiDefaultSharedTextureDef(void)
{
    mrhiSharedTextureDef def = {0};
    def.cookie = SHARED_TEXTURE_DEF_COOKIE;
    return def;
}

// Whether sharing takes a format: those a viewport or a compositor
// shows, which every API shares.
MRHI_NODISCARD static bool IsShareable(mrhiFormat format)
{
    switch (format)
    {
    case mrhi_formatRgba8Unorm:
    case mrhi_formatRgba8UnormSrgb:
    case mrhi_formatBgra8Unorm:
    case mrhi_formatBgra8UnormSrgb:
    case mrhi_formatRgba16Float:
        return true;
    default:
        return false;
    }
}

// Whether a shared texture's shape is one sharing takes: 2D, one mip,
// layer and sample, a shareable format, no view formats and not
// transient.
MRHI_NODISCARD static bool IsShareShape(const mrhiTextureDef* def)
{
    bool views = false;
    for (uint32_t i = 0; i < MRHI_VIEW_FORMATS; ++i)
    {
        views = views || def->viewFormats[i] != mrhi_formatNone;
    }
    return def->kind == mrhi_texture2d && def->depthOrLayers == 1 && def->mipLevels == 1 &&
           def->sampleCount == 1 && IsShareable(def->format) && !views &&
           (def->usage & mrhi_textureTransient) == 0;
}

mrhiResult mrhiCheckSharedShape(mrhiDevice* device, const mrhiTextureDef* def)
{
    if ((def->usage & mrhi_textureShared) == 0)
    {
        return mrhi_success;
    }
    if (!IsShareShape(def))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticTextureShared);
    }
    return MRHI_SHARED_TEXTURES && device->features.sharedTextures ? mrhi_success
                                                                   : mrhi_errorUnsupported;
}

// The live shared texture an id names: success with its slot, or the
// refusal.
static mrhiResult FindShared(mrhiDevice* device, mrhiTextureId texture, mrhiTextureSlot** slotOut)
{
    *slotOut = nullptr;
    if (!mrhiPoolIsLive(&device->textures, texture.index1, texture.generation))
    {
        return mrhi_errorStale;
    }
    mrhiTextureSlot* slot = &device->textureSlots[texture.index1 - 1];
    if (!MRHI_SHARED_TEXTURES || slot->share == mrhiShareNone)
    {
        return mrhi_errorState;
    }
    *slotOut = slot;
    return mrhi_success;
}

mrhiResult mrhiTexture_ExportShared(mrhiDevice* device, mrhiTextureId texture,
                                    mrhiSharedTexture* sharedOut)
{
    mrhiClearOutput(sharedOut, sizeof(*sharedOut));
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (sharedOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiTextureSlot* slot = nullptr;
    mrhiResult status = FindShared(device, texture, &slot);
    if (status != mrhi_success)
    {
        return status;
    }
    // Only the maker exports, in its turn once the opener has handed it
    // back: the value its turn began at, from which the opener's turns
    // are counted.
    if (slot->share != mrhiShareMade || !mrhiSharedTurnBegun(device, slot))
    {
        return mrhi_errorState;
    }
    status = mrhiDeviceUsable(device);
    if (status != mrhi_success)
    {
        return status;
    }
    mrhiSharedTexture shared = {0};
    status = mrhiDriverStatus(
        device, device->driver.vtable->exportTexture(device->driver.self, slot->handle, &shared));
    if (status != mrhi_success)
    {
        return status;
    }
    shared.driver = device->adapterInfo.driver;
    shared.format = slot->def.format;
    shared.width = slot->def.width;
    shared.height = slot->def.height;
    shared.usage = slot->def.usage;
    shared.turn = slot->turn;
    mrhiOutSharedTexture(sharedOut, &shared);
    return mrhi_success;
}

// Checks what a description says of the texture, as hostile input:
// success, or the refusal. A malformed description comes from the other
// process, so it is bad data, never the program's misuse.
static mrhiResult CheckDescription(mrhiDevice* device, const mrhiSharedTexture* shared)
{
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.format = shared->format;
    def.width = shared->width;
    def.height = shared->height;
    def.usage = shared->usage;
    bool known = shared->driver >= mrhi_driverTest && shared->driver <= mrhi_driverExternal &&
                 mrhiIsFormatKnown(shared->format) &&
                 (shared->usage & ~mrhiTextureUsageKnown) == 0 &&
                 (shared->usage & mrhi_textureShared) != 0;
    // An export is made in the maker's turn, which begins at an even value,
    // and no program hands a texture over 2^61 times: a larger turn would
    // wrap the timeline.
    bool turn = shared->turn % 2 == 0 && shared->turn <= MAX_EXPORTED_TURN;
    if (!known || !turn || shared->width == 0 || shared->height == 0 || shared->bytes == 0 ||
        shared->memory == 0 || shared->timeline == 0 || shared->id == 0 || !IsShareShape(&def))
    {
        return mrhiDeviceBadData(device, mrhi_diagnosticSharedTextureDef);
    }
    if (!MRHI_SHARED_TEXTURES || !device->features.sharedTextures ||
        shared->driver != device->adapterInfo.driver)
    {
        return mrhi_errorUnsupported;
    }
    // A size past the limits or a format this device cannot sample is
    // not refused as malformed: the other device took it.
    uint32_t most = device->limits.textureDimension2d;
    if (shared->width > most || shared->height > most ||
        !mrhiFormatTakes(device, shared->format, mrhi_textureSampled))
    {
        return mrhi_errorUnsupported;
    }
    return mrhi_success;
}

// Whether the device has a texture open from an export.
MRHI_NODISCARD static bool IsOpen(const mrhiDevice* device, uint64_t id)
{
    for (uint32_t i = 1; i <= device->textures.capacity; ++i)
    {
        const mrhiTextureSlot* slot = &device->textureSlots[i - 1];
        if (mrhiPoolIsLive(&device->textures, i, device->textures.generations[i - 1]) &&
            slot->share == mrhiShareOpened && slot->exportId == id)
        {
            return true;
        }
    }
    return false;
}

// Checks a def to open, before anything is made: success, or the
// refusal.
static mrhiResult CheckImport(mrhiDevice* device, const mrhiSharedTextureDef* def)
{
    mrhiResult status = mrhiCheckObjectDef(device, MRHI_DEF_HEAD(def), SHARED_TEXTURE_DEF_COOKIE);
    if (status == mrhi_success)
    {
        status = CheckDescription(device, &def->shared);
    }
    if (status == mrhi_success)
    {
        status = mrhiDeviceUsable(device);
    }
    // The id comes from the other process too, so an export open already
    // is refused without counting a misuse.
    if (status == mrhi_success && IsOpen(device, def->shared.id))
    {
        mrhiRecordDiagnostic(&device->diagnostics, mrhi_diagnosticSharedOpen);
        status = mrhi_errorState;
    }
    return status;
}

mrhiResult mrhiImportSharedTexture(mrhiDevice* device, const mrhiSharedTextureDef* def,
                                   mrhiTextureId* textureOut)
{
    if (textureOut != nullptr)
    {
        *textureOut = (mrhiTextureId){0};
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (def == nullptr || textureOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = CheckImport(device, def);
    if (status != mrhi_success)
    {
        return status;
    }
    // Here it is sampled and copied from, and rests sampled.
    mrhiTextureDef made = mrhiDefaultTextureDef();
    made.label = def->label;
    made.labelLength = def->labelLength;
    made.format = def->shared.format;
    made.width = def->shared.width;
    made.height = def->shared.height;
    made.usage = mrhi_textureSampled | mrhi_textureCopySource | mrhi_textureShared;
    uint32_t index1 = 0;
    uint32_t generation = 0;
    if (!mrhiPoolAcquire(&device->textures, &index1, &generation))
    {
        return mrhi_errorCapacity;
    }
    uint64_t handle = 0;
    mrhiTextureDef driverDef = made;
    mrhiDropLabel(&driverDef.label, &driverDef.labelLength);
    status = mrhiDriverStatus(device, device->driver.vtable->importTexture(
                                          device->driver.self, &def->shared, &driverDef, &handle));
    // A handle that names nothing is malformed data from the other
    // process, as a field the core checks is.
    if (status == mrhi_errorInvalid)
    {
        status = mrhiDeviceBadData(device, mrhi_diagnosticSharedTextureDef);
    }
    if (status != mrhi_success)
    {
        mrhiPoolUnacquire(&device->textures, index1);
        return status;
    }
    mrhiTextureSlot* slot = &device->textureSlots[index1 - 1];
    *slot = (mrhiTextureSlot){
        .handle = handle,
        .def = made,
        .state = mrhi_stateSampled,
        .resting = mrhi_stateSampled,
        .share = mrhiShareOpened,
        // The opener's first turn begins when the maker hands over the
        // turn it exported in.
        .turn = def->shared.turn + 1,
        .exportId = def->shared.id,
        .openedAfter = device->submissions,
    };
    slot->def.label = nullptr;
    slot->def.labelLength = 0;
    *textureOut = (mrhiTextureId){index1, generation};
    return mrhi_success;
}

mrhiResult mrhiTexture_IsSharedReady(mrhiDevice* device, mrhiTextureId texture, bool* readyOut)
{
    if (readyOut != nullptr)
    {
        *readyOut = false;
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (readyOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiTextureSlot* slot = nullptr;
    mrhiResult status = FindShared(device, texture, &slot);
    if (status != mrhi_success)
    {
        return status;
    }
    *readyOut = mrhiSharedTurnBegun(device, slot);
    return mrhi_success;
}

bool mrhiSharedTurnBegun(const mrhiDevice* device, const mrhiTextureSlot* slot)
{
    // A frame of an earlier texture of the export, destroyed since, may
    // still be handing the turn over: the timeline holds this side's
    // value until it finishes.
    for (uint32_t i = 0; slot->openedAfter != 0 && i < device->runningCount; ++i)
    {
        if (device->runningSerials[i] <= slot->openedAfter)
        {
            return false;
        }
    }
    return device->driver.vtable->sharedReady(device->driver.self, slot->handle, slot->turn);
}

mrhiResult mrhiResource_HandOver(mrhiDevice* device, mrhiResourceId resource)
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
    uint32_t index1 = mrhiFindFrameResource(device, resource);
    if (index1 == 0)
    {
        return mrhi_errorStale;
    }
    mrhiFrameResource* found = &device->frameResources[index1 - 1];
    if (!MRHI_SHARED_TEXTURES || found->kind != mrhiImportedTexture || !found->shared)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticHandOver);
    }
    if (!mrhiPoolIsLive(&device->textures, found->index1, found->generation))
    {
        return mrhi_errorStale;
    }
    found->handOver = true;
    return mrhi_success;
}

void mrhiPassTurns(mrhiDevice* device)
{
    for (uint32_t i = 0; MRHI_SHARED_TEXTURES && i < device->frameResourceCount; ++i)
    {
        const mrhiFrameResource* resource = &device->frameResources[i];
        if (!resource->handOver ||
            !mrhiPoolIsLive(&device->textures, resource->index1, resource->generation))
        {
            continue;
        }
        // The other side's turn begins at the value the frame signals,
        // and this side's next turn at the one after it.
        device->textureSlots[resource->index1 - 1].turn = resource->turn + 2;
    }
}
