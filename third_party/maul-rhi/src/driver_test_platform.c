// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the test driver holds where a platform would: surfaces, and
// shared textures' records, which outlive every texture but the last
// that holds them, and whose handles in a description are their index
// plus one.

#include "driver_test_platform.h"

#include "invariant.h"

#include <string.h>

mrhiResult mrhiTestMakeSurface(TestSurfaces* surfaces, const mrhiChain* source, uint64_t* handleOut)
{
    if (source->type != mrhi_structSurfaceSourceTest)
    {
        return mrhi_errorUnsupported;
    }
    const mrhiSurfaceSourceTest* test = (const mrhiSurfaceSourceTest*)source;
    if (test->fail)
    {
        return mrhi_errorPlatform;
    }
    uint32_t slot = 0;
    while (slot < TEST_SURFACES && surfaces->slots[slot].used)
    {
        ++slot;
    }
    if (slot == TEST_SURFACES)
    {
        return mrhi_errorCapacity;
    }
    surfaces->slots[slot] = (TestSurface){
        .used = true,
        .caps = test->caps,
        .presentingAdapters = test->presentingAdapters,
    };
    ++surfaces->count;
    *handleOut = slot + 1;
    return mrhi_success;
}

void mrhiTestDestroySurface(TestSurfaces* surfaces, uint64_t handle)
{
    MRHI_ASSERT(handle != 0 && handle <= TEST_SURFACES && surfaces->slots[handle - 1].used);
    surfaces->slots[handle - 1].used = false;
    --surfaces->count;
}

void mrhiTestSurfaceCaps(const TestSurfaces* surfaces, uint64_t surface, uint64_t adapter,
                         mrhiSurfaceCaps* capsOut)
{
    MRHI_ASSERT(surface != 0 && surface <= TEST_SURFACES && surfaces->slots[surface - 1].used);
    const TestSurface* described = &surfaces->slots[surface - 1];
    if (adapter > 32 || (described->presentingAdapters & (1u << (adapter - 1))) == 0)
    {
        *capsOut = (mrhiSurfaceCaps){0};
        return;
    }
    mrhiSurfaceCaps caps = described->caps;
    caps.presentable = true;
    if (caps.colorCount == 0 || caps.colorCount > MRHI_SURFACE_COLORS)
    {
        caps.colorCount = 1;
        caps.colors[0] = (mrhiSurfaceColor){.format = mrhi_formatBgra8Unorm};
    }
    caps.presentModes |= mrhi_presentFifoBit;
    caps.alphaModes |= mrhi_alphaOpaqueBit;
    caps.usages |= mrhi_textureRenderTarget;
    // The sRGB floor: views of the twin unless the test gives images.
    caps.twinViews = caps.twinViews || !caps.twinImages;
    *capsOut = caps;
}

// The record a texture holds, its index plus one; 0 for none.
static uint32_t SharedOf(const TestShareSide* side, uint64_t texture)
{
    for (uint32_t i = 0; i < side->linkCount; ++i)
    {
        if (side->links[i].texture == texture)
        {
            return side->links[i].shared;
        }
    }
    return 0;
}

// The bytes a shareable format's texture takes, as a platform would
// report them.
static uint64_t SharedBytes(const mrhiTextureDef* def)
{
    uint64_t texel = def->format == mrhi_formatRgba16Float ? 8 : 4;
    return texel * def->width * def->height;
}

// The adapter's identity in a description: its handle, then its
// instance's table, so that another instance's devices refuse it.
static void Identify(const TestShareSide* side, uint8_t adapterOut[MRHI_SHARED_ADAPTER_BYTES])
{
    memset(adapterOut, 0, MRHI_SHARED_ADAPTER_BYTES);
    uint64_t table = (uint64_t)(uintptr_t)side->table;
    memcpy(adapterOut, &side->adapter, sizeof(side->adapter));
    memcpy(adapterOut + sizeof(side->adapter), &table, sizeof(table));
}

uint32_t mrhiTestFreeShared(const TestShareSide* side)
{
    for (uint32_t i = 0; i < TEST_SHARED && side->linkCount < TEST_SHARED; ++i)
    {
        if (side->table->records[i].holders == 0)
        {
            return i + 1;
        }
    }
    return 0;
}

void mrhiTestHold(TestShareSide* side, uint32_t shared, uint64_t texture)
{
    MRHI_ASSERT(shared != 0 && side->linkCount < TEST_SHARED);
    ++side->table->records[shared - 1].holders;
    side->links[side->linkCount++] = (TestShareLink){.texture = texture, .shared = shared};
}

void mrhiTestHoldNew(TestShareSide* side, uint32_t shared, uint64_t texture,
                     const mrhiTextureDef* def)
{
    side->table->records[shared - 1] = (TestShared){.bytes = SharedBytes(def)};
    mrhiTestHold(side, shared, texture);
}

void mrhiTestRelease(TestShareSide* side, uint64_t texture)
{
    for (uint32_t i = 0; i < side->linkCount; ++i)
    {
        if (side->links[i].texture == texture)
        {
            --side->table->records[side->links[i].shared - 1].holders;
            side->links[i] = side->links[--side->linkCount];
            return;
        }
    }
}

void mrhiTestExport(TestShareSide* side, uint64_t texture, mrhiSharedTexture* sharedOut)
{
    uint32_t shared = SharedOf(side, texture);
    MRHI_ASSERT(shared != 0);
    Identify(side, sharedOut->adapter);
    sharedOut->bytes = side->table->records[shared - 1].bytes;
    sharedOut->memory = shared;
    sharedOut->timeline = shared;
    sharedOut->id = ++side->table->exports;
}

mrhiResult mrhiTestOpen(const TestShareSide* side, const mrhiSharedTexture* shared,
                        const mrhiTextureDef* def, uint32_t* sharedOut)
{
    *sharedOut = 0;
    uint8_t mine[MRHI_SHARED_ADAPTER_BYTES];
    Identify(side, mine);
    if (memcmp(mine, shared->adapter, sizeof(mine)) != 0)
    {
        return mrhi_errorUnsupported;
    }
    // Both handles name one record that some texture still holds, as a
    // platform's handles name live objects.
    if (shared->memory == 0 || shared->memory > TEST_SHARED || shared->timeline != shared->memory ||
        side->table->records[shared->memory - 1].holders == 0)
    {
        return mrhi_errorInvalid;
    }
    uint32_t record = (uint32_t)shared->memory;
    if (side->table->records[record - 1].bytes != shared->bytes ||
        SharedBytes(def) != shared->bytes || side->linkCount == TEST_SHARED)
    {
        return mrhi_errorPlatform;
    }
    *sharedOut = record;
    return mrhi_success;
}

bool mrhiTestSharedReady(const TestShareSide* side, uint64_t texture, uint64_t value)
{
    uint32_t shared = SharedOf(side, texture);
    MRHI_ASSERT(shared != 0);
    return side->table->records[shared - 1].value == value;
}

void mrhiTestTakeSignals(const TestShareSide* side, const mrhiDriverFrame* frame,
                         TestSignals* signalsOut)
{
    *signalsOut = (TestSignals){0};
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        uint32_t shared =
            resource->kind == mrhiDriverDeviceTexture ? SharedOf(side, resource->handle) : 0;
        MRHI_ASSERT((resource->sharedWait == 0 && resource->sharedSignal == 0) || shared != 0);
        MRHI_ASSERT(shared == 0 || side->table->records[shared - 1].value == resource->sharedWait);
        if (resource->sharedSignal != 0)
        {
            MRHI_ASSERT(signalsOut->count < TEST_SHARED);
            signalsOut->shared[signalsOut->count] = shared;
            signalsOut->values[signalsOut->count++] = resource->sharedSignal;
        }
    }
}

void mrhiTestSignal(TestShareSide* side, const TestSignals* signals)
{
    for (uint32_t i = 0; i < signals->count; ++i)
    {
        TestShared* shared = &side->table->records[signals->shared[i] - 1];
        shared->value = signals->values[i] > shared->value ? signals->values[i] : shared->value;
    }
}
