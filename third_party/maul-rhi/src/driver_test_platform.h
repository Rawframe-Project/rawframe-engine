// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the test driver holds where a platform would: an instance's
// windows' surfaces; a device's display, which reports when timed surface
// images reached it; and shared textures, which stand for a platform's
// shared memory and timelines. An instance holds a record of
// each shared texture with the textures of its devices that hold it, and
// a device links its textures to the records.

#ifndef MAUL_RHI_SRC_DRIVER_TEST_PLATFORM_H
#define MAUL_RHI_SRC_DRIVER_TEST_PLATFORM_H

#include "driver.h"

#include "maul-rhi/test.h"

// The surfaces a test driver holds at once; making more fails as the
// platform's capacity.
#define TEST_SURFACES 16

// A test surface slot.
typedef struct TestSurface
{
    bool used;
    mrhiSurfaceCaps caps;
    uint32_t presentingAdapters;
} TestSurface;

// Surfaces not destroyed yet: the core destroys each before the driver.
// A surface's handle is its slot's index plus one.
typedef struct TestSurfaces
{
    TestSurface slots[TEST_SURFACES];
    uint32_t count;
} TestSurfaces;

// Makes a surface of a test source: mrhi_errorUnsupported for another
// source, mrhi_errorPlatform for one that fails, mrhi_errorCapacity when
// every slot is taken.
mrhiResult mrhiTestMakeSurface(TestSurfaces* surfaces, const mrhiChain* source,
                               uint64_t* handleOut);

void mrhiTestDestroySurface(TestSurfaces* surfaces, uint64_t handle);

// The surface's caps with the floors added, on the adapters that
// present to it.
void mrhiTestSurfaceCaps(const TestSurfaces* surfaces, uint64_t surface, uint64_t adapter,
                         mrhiSurfaceCaps* capsOut);

// The bytes a declared texture and a declared buffer take, and their
// alignment, as the device vtable asks for them.
void mrhiTestTextureMemory(const void* self, const mrhiTextureDef* def, uint64_t* bytesOut,
                           uint64_t* alignmentOut);
void mrhiTestBufferMemory(const void* self, const mrhiBufferDef* def, uint64_t* bytesOut,
                          uint64_t* alignmentOut);

// The blocks of a device's memory kept ahead for buffers and for textures,
// which it places nothing in.
typedef struct TestBlocks
{
    uint64_t buffers;
    uint64_t textures;
} TestBlocks;

// Keeps blocks of 64 MiB, 16 in all and buffers' first, and tells how the
// memory stands.
mrhiResult mrhiTestReserve(TestBlocks* blocks, uint64_t bufferBytes, uint64_t textureBytes);
void mrhiTestTellMemory(const TestBlocks* blocks, mrhiDeviceMemory* memoryOut);

// A timed surface image the display will report: its frame's tag, its
// slot in that frame plus one, its swapchain, the time it is shown no
// earlier than (0 for none), whether its frame has finished, when, in
// the host's nanoseconds, and the frames still to be submitted before
// the report, and whether its swapchain ended first, which loses the
// report.
typedef struct TestTimed
{
    uint64_t tag;
    uint32_t resource;
    uint64_t swapchain;
    uint64_t targetNs;
    bool finished;
    uint64_t finishedNs;
    uint32_t wait;
    bool ended;
} TestTimed;

// A device's display: the timed images it will report, at most limit, in
// room its device allocated from the presentTimings budget; what it
// reports them with (NULL for mrhi_presentUnknown), read at each report;
// and how many frames after its frame finishes an image is reported.
typedef struct TestDisplay
{
    TestTimed* timed;
    uint32_t count;
    uint32_t limit;
    const mrhiPresentTime* time;
    uint32_t delay;
} TestDisplay;

// Opens a device's display, with room for limit reports from the
// allocator, as the adapter's test describes it: false when the
// allocator fails. Closing it gives the room back.
MRHI_NODISCARD bool mrhiTestOpenDisplay(TestDisplay* display, const mrhiAllocator* allocator,
                                        uint32_t limit, const mrhiTestAdapter* adapter);
void mrhiTestCloseDisplay(TestDisplay* display, const mrhiAllocator* allocator);

// Takes a submitted frame's timed images, and counts the frame for the
// images already waiting.
void mrhiTestPresent(TestDisplay* display, const mrhiDriverFrame* frame, uint64_t tag);

// A frame finished: its images wait delay frames, or, when it failed,
// are forgotten, the core answering them.
void mrhiTestFinished(TestDisplay* display, uint64_t tag, bool failed);

// A swapchain was configured again or ended: its images' reports are
// lost, and they are reported as unknown.
void mrhiTestEndDisplay(TestDisplay* display, uint64_t swapchain);

// Moves up to capacity reports due into times and returns how many it
// moved. An image with a target is reported only once the target has
// passed, shown no earlier than it. A report still waiting a second
// after the later of its frame's end and its target, the bound
// drivers.md sets, is given up on as unknown, as a native driver's is
// when the display never reports it.
size_t mrhiTestReport(TestDisplay* display, mrhiDriverPresentTime* times, size_t capacity);

// A test pipeline cache: a magic, then the pipelines made by the devices
// before, as a platform's cache holds what they compiled. Reading one
// gives that count, and false for bytes that are not one; writing one
// fills it when the capacity allows and returns its size either way.
MRHI_NODISCARD bool mrhiTestReadCache(const void* bytes, size_t size, uint64_t* countOut);
size_t mrhiTestWriteCache(uint64_t count, void* bytes, size_t capacity);

// The shared textures an instance's devices hold at once, and the ones
// a frame hands over at most.
#define TEST_SHARED 16

// A shared texture's record: the textures that hold it (0 when free),
// its memory's bytes, and its timeline's value.
typedef struct TestShared
{
    uint32_t holders;
    uint64_t bytes;
    uint64_t value;
} TestShared;

// An instance's records.
// An instance's records, and the id its next export takes: the
// instance stands for the platform, whose random source never repeats.
typedef struct TestSharedTable
{
    TestShared records[TEST_SHARED];
    uint64_t exports;
} TestSharedTable;

// A device's texture that holds a record: the texture's handle and the
// record's index plus one.
typedef struct TestShareLink
{
    uint64_t texture;
    uint32_t shared;
} TestShareLink;

// A device's links to the records its textures hold, and what names it
// in a description: its adapter's handle and its instance's table.
typedef struct TestShareSide
{
    TestSharedTable* table;
    uint64_t adapter;
    TestShareLink links[TEST_SHARED];
    uint32_t linkCount;
} TestShareSide;

// The values a frame signals on records' timelines when it finishes:
// each record's index plus one, and the value.
typedef struct TestSignals
{
    uint32_t shared[TEST_SHARED];
    uint64_t values[TEST_SHARED];
    uint32_t count;
} TestSignals;

// Takes a free record for a texture made with mrhi_textureShared, to
// hold once it is made: the record's index plus one, or 0 when every
// record or link is taken.
uint32_t mrhiTestFreeShared(const TestShareSide* side);

// Links a texture made with mrhi_textureShared to the record taken for
// it, whose timeline starts at 0.
void mrhiTestHoldNew(TestShareSide* side, uint32_t shared, uint64_t texture,
                     const mrhiTextureDef* def);

// Unlinks a texture as it is destroyed; nothing for one that holds no
// record.
void mrhiTestRelease(TestShareSide* side, uint64_t texture);

// Describes a texture made with mrhi_textureShared: its handles are its
// record's index plus one, its id the instance's next.
void mrhiTestExport(TestShareSide* side, uint64_t texture, mrhiSharedTexture* sharedOut);

// Checks a description against the side's adapter and the records:
// mrhi_errorUnsupported for another adapter, mrhi_errorInvalid for
// handles that name no held record, mrhi_errorPlatform for memory other
// than described or no link free; success with the record's index plus
// one, to hold once the texture is made.
mrhiResult mrhiTestOpen(const TestShareSide* side, const mrhiSharedTexture* shared,
                        const mrhiTextureDef* def, uint32_t* sharedOut);

// Links an opened texture to its record.
void mrhiTestHold(TestShareSide* side, uint32_t shared, uint64_t texture);

// Whether a texture's record's timeline holds exactly a value.
MRHI_NODISCARD bool mrhiTestSharedReady(const TestShareSide* side, uint64_t texture,
                                        uint64_t value);

// Reads a submitted frame's shared textures: traps on a frame that
// brings one in before its turn's value, and gathers the values the
// frame signals.
void mrhiTestTakeSignals(const TestShareSide* side, const mrhiDriverFrame* frame,
                         TestSignals* signalsOut);

// Signals the values a finished frame hands over.
void mrhiTestSignal(TestShareSide* side, const TestSignals* signals);

// The adapters of a test driver, as its def describes them.
typedef struct TestAdapters
{
    const mrhiTestAdapter* adapters;
    uint32_t count;
} TestAdapters;

// Lists the adapters for a search and tells of those that are described as
// left out: how many are there. Stops at the number asked for where the test
// driver's own order is wanted.
size_t mrhiTestListAdapters(const TestAdapters* listed, const mrhiDriverSearch* search,
                            mrhiDriverAdapter* adapters, size_t capacity,
                            mrhiDriverLeftOut* leftOut);

#endif // MAUL_RHI_SRC_DRIVER_TEST_PLATFORM_H
