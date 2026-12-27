// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the test driver holds where a platform would: surfaces, a
// device's display, and shared textures' records, which outlive every texture but the last
// that holds them, and whose handles in a description are their index
// plus one.

#include "driver_test_platform.h"

#include "allocator.h"
#include "host_clock.h"
#include "invariant.h"

#include <stdalign.h>
#include <string.h>

// How long after its frame finished a report is given up on, in
// nanoseconds.
#define TEST_GIVE_UP_NS UINT64_C(1000000000)

// A texture's bytes: 4 per texel and sample, doubled for mips; none for
// a transient texture, as a tile GPU keeps it on chip.
void mrhiTestTextureMemory(const void* self, const mrhiTextureDef* def, uint64_t* bytesOut,
                           uint64_t* alignmentOut)
{
    (void)self;
    uint64_t texels = (uint64_t)def->width * def->height * def->depthOrLayers * def->sampleCount;
    bool transient = (def->usage & mrhi_textureTransient) != 0;
    *bytesOut = transient ? 0 : texels * 4 * (def->mipLevels > 1 ? 2 : 1);
    *alignmentOut = 256;
}

// A buffer's bytes, rounded up to its alignment of 256.
void mrhiTestBufferMemory(const void* self, const mrhiBufferDef* def, uint64_t* bytesOut,
                          uint64_t* alignmentOut)
{
    (void)self;
    MRHI_ASSERT(def->size > 0 && def->size % 4 == 0);
    *bytesOut = (def->size + 255) & ~(uint64_t)255;
    *alignmentOut = 256;
}

// The bytes of a block and the blocks there are.
#define TEST_BLOCK_BYTES ((uint64_t)1 << 26)
#define TEST_BLOCKS      16

// The blocks some bytes take.
static uint64_t BlocksOf(uint64_t bytes)
{
    return bytes / TEST_BLOCK_BYTES + (bytes % TEST_BLOCK_BYTES != 0 ? 1 : 0);
}

mrhiResult mrhiTestReserve(TestBlocks* blocks, uint64_t bufferBytes, uint64_t textureBytes)
{
    uint64_t buffers = BlocksOf(bufferBytes);
    uint64_t textures = BlocksOf(textureBytes);
    blocks->buffers = buffers < TEST_BLOCKS ? buffers : TEST_BLOCKS;
    uint64_t left = TEST_BLOCKS - blocks->buffers;
    blocks->textures = textures < left ? textures : left;
    return blocks->buffers == buffers && blocks->textures == textures ? mrhi_success
                                                                      : mrhi_errorCapacity;
}

void mrhiTestTellMemory(const TestBlocks* blocks, mrhiDeviceMemory* memoryOut)
{
    memoryOut->budgetBytes = TEST_BLOCKS * TEST_BLOCK_BYTES;
    memoryOut->bufferBlockBytes = blocks->buffers * TEST_BLOCK_BYTES;
    memoryOut->textureBlockBytes = blocks->textures * TEST_BLOCK_BYTES;
    memoryOut->usedBytes = memoryOut->bufferBlockBytes + memoryOut->textureBlockBytes;
}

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

bool mrhiTestOpenDisplay(TestDisplay* display, const mrhiAllocator* allocator, uint32_t limit,
                         const mrhiTestAdapter* adapter)
{
    *display = (TestDisplay){
        .timed = limit > 0 ? mrhiAllocate(allocator, limit * sizeof(TestTimed), alignof(TestTimed))
                           : nullptr,
        .limit = limit,
        .time = adapter->presentTime,
        .delay = adapter->presentTimeDelay,
    };
    return limit == 0 || display->timed != nullptr;
}

void mrhiTestCloseDisplay(TestDisplay* display, const mrhiAllocator* allocator)
{
    if (display->timed != nullptr)
    {
        mrhiRelease(allocator, display->timed, display->limit * sizeof(TestTimed),
                    alignof(TestTimed));
    }
}

void mrhiTestPresent(TestDisplay* display, const mrhiDriverFrame* frame, uint64_t tag)
{
    for (uint32_t i = 0; i < display->count; ++i)
    {
        TestTimed* timed = &display->timed[i];
        timed->wait -= timed->finished && timed->wait > 0 ? 1 : 0;
    }
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (resource->timed)
        {
            // The core holds a record of each, within the budget the room
            // was made from.
            MRHI_ASSERT(display->count < display->limit);
            display->timed[display->count++] = (TestTimed){
                .tag = tag,
                .resource = i + 1,
                .swapchain = resource->handle,
                .targetNs = resource->targetNs,
            };
        }
    }
}

void mrhiTestFinished(TestDisplay* display, uint64_t tag, bool failed)
{
    uint32_t i = 0;
    while (i < display->count)
    {
        TestTimed* timed = &display->timed[i];
        if (timed->tag == tag && failed)
        {
            *timed = display->timed[--display->count];
            continue;
        }
        if (timed->tag == tag)
        {
            timed->finished = true;
            timed->finishedNs = mrhiHostNs();
            timed->wait = display->delay;
        }
        ++i;
    }
}

void mrhiTestEndDisplay(TestDisplay* display, uint64_t swapchain)
{
    for (uint32_t i = 0; i < display->count; ++i)
    {
        display->timed[i].ended =
            display->timed[i].ended || display->timed[i].swapchain == swapchain;
    }
}

size_t mrhiTestReport(TestDisplay* display, mrhiDriverPresentTime* times, size_t capacity)
{
    size_t moved = 0;
    uint32_t i = 0;
    uint64_t now = mrhiHostNs();
    while (i < display->count && moved < capacity)
    {
        const TestTimed* timed = &display->timed[i];
        // The bound counts from the later of the frame's end and the
        // target.
        uint64_t from = timed->finishedNs > timed->targetNs ? timed->finishedNs : timed->targetNs;
        bool given = timed->finished && now >= from && now - from >= TEST_GIVE_UP_NS;
        bool shown = timed->wait == 0 && now >= timed->targetNs;
        if (!timed->finished || (!shown && !given))
        {
            ++i;
            continue;
        }
        mrhiPresentTime time = {.outcome = mrhi_presentUnknown};
        if (display->time != nullptr && !timed->ended && shown)
        {
            time = *display->time;
            bool early = time.outcome == mrhi_presentShown && time.shownNs < timed->targetNs;
            time.shownNs = early ? timed->targetNs : time.shownNs;
        }
        times[moved++] =
            (mrhiDriverPresentTime){.tag = timed->tag, .resource = timed->resource, .time = time};
        display->timed[i] = display->timed[--display->count];
    }
    return moved;
}

static const char TEST_CACHE_MAGIC[8] = {'M', 'R', 'H', 'I', 'T', 'E', 'S', 'T'};

bool mrhiTestReadCache(const void* bytes, size_t size, uint64_t* countOut)
{
    const unsigned char* data = bytes;
    if (size != 16 || memcmp(data, TEST_CACHE_MAGIC, sizeof(TEST_CACHE_MAGIC)) != 0)
    {
        return false;
    }
    uint64_t count = 0;
    for (int i = 7; i >= 0; --i)
    {
        count = count << 8 | data[8 + i];
    }
    *countOut = count;
    return true;
}

size_t mrhiTestWriteCache(uint64_t count, void* bytes, size_t capacity)
{
    if (capacity >= 16)
    {
        unsigned char* data = bytes;
        memcpy(data, TEST_CACHE_MAGIC, sizeof(TEST_CACHE_MAGIC));
        for (int i = 0; i < 8; ++i)
        {
            data[8 + i] = (unsigned char)(count >> (8 * i));
        }
    }
    return 16;
}

size_t mrhiTestListAdapters(const TestAdapters* listed, const mrhiDriverSearch* search,
                            mrhiDriverAdapter* adapters, size_t capacity,
                            mrhiDriverLeftOut* leftOut)
{
    bool stops = search->preference == mrhi_powerDefault && search->most > 0;
    size_t most = stops ? search->most : SIZE_MAX;
    size_t total = 0;
    for (size_t i = 0; i < listed->count && total < most; ++i)
    {
        const mrhiTestAdapter* adapter = &listed->adapters[i];
        if (adapter->leftOut != 0)
        {
            mrhiLeaveOut(leftOut, &adapter->info, adapter->leftOut, adapter->leftOutResult);
            continue;
        }
        if (total < capacity)
        {
            adapters[total] = (mrhiDriverAdapter){
                .handle = i + 1,
                .info = adapter->info,
                .features = adapter->features,
                .limits = adapter->limits,
            };
        }
        ++total;
    }
    return total;
}
