// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The fills of a device made with fillTransients: before each kept pass
// that is the first to use some transient, a pass of the library's fills
// it whole with a value no pass is likely to write, so that a part nobody
// wrote shows where it is read. The memory of transients is shared, so
// nothing earlier in the frame could fill them for good. Every pass of the
// program has the library's before it from the time it is added, as ids and
// the plan count passes by their place; one that fills nothing is culled.

#include "capabilities_core.h"
#include "device_core.h"
#include "invariant.h"
#include "label.h"

#include <math.h>
#include <string.h>

static const char s_fillLabel[] = "maul-rhi: fill transients";

// What a filled depth texture holds, within the 0 to 1 a clear takes and
// neither end of it.
#define FILL_DEPTH   0.8F
#define FILL_STENCIL 205.0F

uint32_t mrhiProgramPasses(const mrhiDevice* device)
{
    // Before the first frame there is no pass at all.
    if (device->framePassCount == 0)
    {
        return 0;
    }
    uint32_t passes = device->framePassCount - MRHI_LIBRARY_PASSES;
    return device->fillTransients ? passes / 2 : passes;
}

mrhiFramePass* mrhiFindPass(mrhiDevice* device, mrhiPassId id)
{
    if (id.generation != device->frameSerial || id.index1 == 0 ||
        id.index1 > device->framePassCount || device->framePasses[id.index1 - 1].library)
    {
        return nullptr;
    }
    return &device->framePasses[id.index1 - 1];
}

void mrhiAddFillPass(mrhiDevice* device)
{
    if (!device->fillTransients)
    {
        return;
    }
    uint32_t p = device->framePassCount++;
    device->framePasses[p] = (mrhiFramePass){
        .passClass = mrhi_passTransfer,
        .runs = mrhi_passTransfer,
        .library = true,
        .firstUse = device->budgets.frameAccesses,
        .labelLength = MAUL_RHI_LABELS ? (uint32_t)(sizeof(s_fillLabel) - 1) : 0,
    };
    if (MAUL_RHI_LABELS)
    {
        memcpy(&device->frameLabels[(size_t)p * MRHI_MAX_LABEL_BYTES], s_fillLabel,
               sizeof(s_fillLabel) - 1);
    }
}

void mrhiDropFills(mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        mrhiFrameResource* resource = &device->frameResources[i];
        if (resource->fill == mrhi_transientFillNone)
        {
            continue;
        }
        resource->fill = mrhi_transientFillNone;
        resource->zeroState = false;
        uint32_t* link = &resource->firstUse;
        while (!device->framePasses[device->frameUses[*link - 1].pass].library)
        {
            link = &device->frameUses[*link - 1].next;
        }
        // The pass it was made for uses the resource after it.
        *link = device->frameUses[*link - 1].next;
        MRHI_ASSERT(*link != 0);
    }
    for (uint32_t p = MRHI_LIBRARY_PASSES; p < device->framePassCount; ++p)
    {
        mrhiFramePass* pass = &device->framePasses[p];
        pass->useCount = pass->library ? 0 : pass->useCount;
    }
}

// Links a fill before its resource's uses in a pass, after those of the
// culled passes before it.
static void Link(mrhiDevice* device, uint32_t index, uint32_t pass)
{
    mrhiFrameUse* fill = &device->frameUses[index];
    uint32_t* link = &device->frameResources[fill->resource - 1].firstUse;
    while (device->frameUses[*link - 1].pass < pass)
    {
        link = &device->frameUses[*link - 1].next;
        MRHI_ASSERT(*link != 0);
    }
    fill->pass = pass;
    fill->next = *link;
    *link = index + 1;
}

void mrhiAddFills(mrhiDevice* device)
{
    // The uses past the program's: a frame has at most one of its own
    // clears or fills a resource.
    uint32_t next = device->framePasses[0].firstUse + device->framePasses[0].useCount;
    for (uint32_t p = MRHI_LIBRARY_PASSES; p + 1 < device->framePassCount; p += 2)
    {
        mrhiFramePass* filling = &device->framePasses[p];
        const mrhiFramePass* pass = &device->framePasses[p + 1];
        MRHI_ASSERT(filling->library && !pass->library);
        filling->firstUse = next;
        for (uint32_t i = 0; pass->kept && i < pass->useCount; ++i)
        {
            uint32_t slot = device->frameUses[pass->firstUse + i].resource;
            mrhiFrameResource* resource = &device->frameResources[slot - 1];
            bool texture = resource->kind == mrhiFrameTexture;
            if ((!texture && resource->kind != mrhiFrameBuffer) || resource->firstPass != p + 2 ||
                resource->fill != mrhi_transientFillNone || resource->transient ||
                (texture && mrhiClearsWhole(device, pass, slot)))
            {
                continue;
            }
            bool indirect = !texture && (resource->usage & mrhi_bufferIndirect) != 0;
            resource->fill = indirect ? mrhi_transientFillZeros : mrhi_transientFillLoud;
            // The barrier out of a buffer's fill is the library's, as a
            // buffer needs none without it. A texture's stands for the one
            // out of the undefined state.
            resource->zeroState = !texture;
            MRHI_ASSERT(next < device->budgets.frameAccesses + device->budgets.frameResources);
            device->frameUses[next] = mrhiWholeCopy(device, slot);
            Link(device, next, p);
            ++next;
            ++filling->useCount;
        }
        filling->kept = filling->useCount > 0;
    }
}

// Whether a texture's fill is a color or a depth, which only a target
// takes: of several samples, which no copy writes, or of a depth or a
// normalized format, whose set bits would read as a plain white.
MRHI_NODISCARD static bool TakesColor(const mrhiDevice* device, const mrhiTextureDef* def)
{
    switch (def->format)
    {
    case mrhi_formatRgba8Unorm:
    case mrhi_formatRgba8UnormSrgb:
    case mrhi_formatBgra8Unorm:
    case mrhi_formatBgra8UnormSrgb:
    case mrhi_formatR8Unorm:
    case mrhi_formatRg8Unorm:
    case mrhi_formatRgb10a2Unorm:
        return mrhiFormatTakes(device, def->format, mrhi_textureRenderTarget);
    default:
        return def->sampleCount > 1 || mrhiFormatHasDepth(def->format);
    }
}

void mrhiUseFills(mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        mrhiFrameResource* resource = &device->frameResources[i];
        if (resource->fill == mrhi_transientFillNone)
        {
            continue;
        }
        bool texture = resource->kind == mrhiFrameTexture;
        resource->usage |= mrhiUsageOf(resource, mrhi_accessCopyDestination);
        resource->usage |=
            texture && TakesColor(device, &resource->texture) ? mrhi_textureRenderTarget : 0u;
    }
}

// Whether a format of several samples holds floats.
MRHI_NODISCARD static bool IsFloat(mrhiFormat format)
{
    return format == mrhi_formatR16Float || format == mrhi_formatRg16Float ||
           format == mrhi_formatRgba16Float || format == mrhi_formatR32Float ||
           format == mrhi_formatRg32Float || format == mrhi_formatRgba32Float ||
           format == mrhi_formatRg11b10Ufloat;
}

mrhiCommand mrhiFillOf(const mrhiDevice* device, uint32_t slot)
{
    const mrhiFrameResource* resource = &device->frameResources[slot - 1];
    if (resource->kind == mrhiFrameBuffer)
    {
        return (mrhiCommand){
            .type = mrhiCommandClearBuffer,
            .a = slot,
            .b = resource->fill == mrhi_transientFillLoud ? mrhiClearOnes : mrhiClearZeros,
            .d = mrhiBufferAllocation(resource->size),
        };
    }
    mrhiFormat format = resource->texture.format;
    mrhiCommand command = {.type = mrhiCommandClearTexture, .a = slot, .b = mrhiClearOnes};
    if (TakesColor(device, &resource->texture))
    {
        mrhiColor color = {1.0F, 0.0F, 1.0F, 1.0F};
        if (mrhiFormatHasDepth(format))
        {
            color = (mrhiColor){FILL_DEPTH, FILL_STENCIL, 0.0F, 0.0F};
        }
        else if (IsFloat(format))
        {
            color = (mrhiColor){NAN, NAN, NAN, NAN};
        }
        command.b = mrhiClearColor;
        memcpy(&command.c, &color, sizeof(color));
    }
    return command;
}
