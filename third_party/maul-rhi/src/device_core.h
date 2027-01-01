// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The device as the core sees it: its instance, what it was granted,
// its state and its driver.

#ifndef MAUL_RHI_SRC_DEVICE_CORE_H
#define MAUL_RHI_SRC_DEVICE_CORE_H

#include "allocator.h"
#include "capabilities_core.h"
#include "command.h"
#include "diagnostics.h"
#include "driver.h"
#include "pool.h"
#include "reflection.h"

#include "maul-rhi/device.h"

#include <stdatomic.h>
#include <stddef.h>

// Where a device texture or buffer was imported: the frame's serial and
// the frame's slot for it.
typedef struct mrhiImport
{
    uint32_t frame;
    uint32_t resource;
} mrhiImport;

// Where a readback stands: free, recorded in a frame, answered, or
// taken and waiting for the ring to pass it.
typedef enum mrhiReadbackState
{
    mrhiReadbackFree,
    mrhiReadbackRecorded,
    mrhiReadbackAnswered,
    mrhiReadbackTaken,
} mrhiReadbackState;

// A readback as its device keeps it: its request, state and answer; its
// bytes in the ring (their position counted from the ring's start, so
// that positions only grow, and the bytes they take); and the bytes the
// program takes: a texture's rows of rowBytes at a pitch, rows to a
// layer, or a buffer's bytes at pitch 0.
typedef struct mrhiReadback
{
    uint32_t request;
    mrhiReadbackState state;
    mrhiResult outcome;
    uint32_t pitch;
    uint32_t rowBytes;
    uint32_t rows;
    uint64_t position;
    uint64_t bytes;
    uint64_t size;
} mrhiReadback;

// Where a present time stands: free, requested in the open frame,
// submitted with its frame and owed by the driver, or answered and
// waiting to be taken.
typedef enum mrhiPresentTimeState
{
    mrhiPresentTimeFree,
    mrhiPresentTimeRequested,
    mrhiPresentTimeSubmitted,
    mrhiPresentTimeAnswered,
} mrhiPresentTimeState;

// A present time as its device keeps it: its request and state; its
// frame's token once submitted and its image's slot in that frame plus
// one, which the driver's answer names; and the answer.
typedef struct mrhiPresentTimeRecord
{
    uint32_t request;
    mrhiPresentTimeState state;
    uint32_t token;
    uint32_t resource;
    mrhiResult outcome;
    mrhiPresentTime time;
} mrhiPresentTimeRecord;

// A sampler as its device keeps it: its driver handle, and what binding
// it takes.
typedef struct mrhiSamplerSlot
{
    uint64_t handle;
    // Whether it compares, and whether any of its filters is linear.
    bool comparison;
    bool filtering;
    // The heap entries naming it, which its destruction empties.
    uint32_t heapRefs;
} mrhiSamplerSlot;

// A heap entry as its heap keeps it: the view, buffer or sampler slot
// it names and that slot's generation, 0 for an empty entry; a buffer's
// range; its kind and whether it is writable; and how many frames the
// device had submitted when it was emptied, 0 when no frame can still
// read it.
typedef struct mrhiHeapEntrySlot
{
    uint32_t object;
    uint32_t generation;
    uint64_t offset;
    uint64_t size;
    uint64_t freeAfter;
    mrhiHeapEntryKind kind;
    bool writable;
} mrhiHeapEntrySlot;

// A heap as its device keeps it: its driver handle, and its resource and
// sampler entries in one block from the device's allocator; entries 0
// for a free slot.
typedef struct mrhiHeapSlot
{
    uint64_t handle;
    uint32_t entries;
    uint32_t samplers;
    mrhiHeapEntrySlot* table;
} mrhiHeapSlot;

// A query set as its device keeps it: its driver handle, its kind, and
// the run of the device's query marks it holds; a count of 0 for a free
// slot or a set of no queries.
typedef struct mrhiQuerySetSlot
{
    uint64_t handle;
    uint32_t first;
    uint32_t count;
    mrhiQueryKind kind;
} mrhiQuerySetSlot;

// The passes of every frame that are the library's own, before the
// program's: the first zeroes the buffers no frame has run with yet, and
// is culled when the frame imports none. A device that fills transients
// has another of its own before each of the program's, which fills those
// that pass is the first to use.
#define MRHI_LIBRARY_PASSES 1

// A buffer as its device keeps it: whether no submitted frame has
// zeroed it yet, which its first frame's first pass does.
typedef struct mrhiBufferSlot
{
    uint64_t handle;
    uint64_t size;
    mrhiBufferUsage usage;
    bool fresh;
    // Whether the state frames left it in is the one the first pass's
    // clear left, no program pass having used it since.
    bool zeroState;
    mrhiImport import;
    // The state frames leave it in, and whether, in the sealed state, it is
    // no longer sealed: a frame unsealed it, and no pass has used it since.
    mrhiResourceState state;
    bool unsealed;
    // The heap entries naming it, which its destruction empties.
    uint32_t heapRefs;
} mrhiBufferSlot;

// Whether a texture is shared with another device, and on which side.
typedef enum mrhiShareRole
{
    mrhiShareNone,
    // Made with mrhi_textureShared here: this side takes the first turn.
    mrhiShareMade,
    // Opened with mrhiImportSharedTexture.
    mrhiShareOpened,
} mrhiShareRole;

// A texture as its device keeps it: its def (without its chain), its
// driver handle, and the slot of its newest view, 0 for none.
typedef struct mrhiTextureSlot
{
    uint64_t handle;
    mrhiTextureDef def;
    uint32_t firstView;
    // Whether no submitted frame has imported it, so the next that does
    // zeroes it first; an adopted image and a transient texture never
    // are.
    bool fresh;
    mrhiImport import;
    // The state frames leave it in, whether, in the sealed state, it is no
    // longer sealed, as a buffer's, and the state every frame ends an
    // adopted image or a shared texture in (undefined for the others).
    mrhiResourceState state;
    bool unsealed;
    mrhiResourceState resting;
    // For a shared texture, its side, and the value of its timeline this
    // side's next turn begins at: the value the other side signals when it
    // hands it over, 0 for the maker's first turn. The two sides' turns
    // alternate, so each counts its own: a hand-over signals the value
    // after this one, and the side's next turn begins two past it.
    mrhiShareRole share;
    uint64_t turn;
    // For a texture opened from an export, the export's id, which the
    // device opens once, and how many frames the device had submitted
    // when it was opened (0 for none): an earlier texture of the export
    // may hand it over in one of those frames, so the opened texture's
    // turn begins only once they have finished.
    uint64_t exportId;
    uint64_t openedAfter;
} mrhiTextureSlot;

// A view as its device keeps it: its resolved def (without its chain),
// its driver handle, its texture's slot, and the slots of its texture's
// views before and after it, 0 for none.
typedef struct mrhiViewSlot
{
    uint64_t handle;
    mrhiViewDef def;
    uint32_t texture;
    uint32_t previous;
    uint32_t next;
    // The heap entries naming it, which its destruction empties.
    uint32_t heapRefs;
} mrhiViewSlot;

// What a frame resource is.
typedef enum mrhiFrameResourceKind
{
    mrhiFrameTexture,
    mrhiFrameBuffer,
    mrhiImportedTexture,
    mrhiImportedBuffer,
    // An image acquired from a surface, presented at submission.
    mrhiSurfaceImage,
} mrhiFrameResourceKind;

// A resource of the open frame: a texture's def or a buffer's size
// (without their chains and labels); for an imported device texture or
// buffer, its id, and its driver handle and the state it begins the
// frame in, all as they were when it was imported, since it may be
// destroyed and its slot taken again while the frame is open.
typedef struct mrhiFrameResource
{
    mrhiFrameResourceKind kind;
    mrhiTextureDef texture;
    uint64_t size;
    uint64_t handle;
    uint32_t index1;
    uint32_t generation;
    mrhiResourceState initialState;
    // Whether it began the frame sealed and was not unsealed, which allows
    // only the reads of the sealed state, and whether it ends sealed.
    bool sealed;
    bool seal;
    // The passes the frame had when it was unsealed, the library's among
    // them, 0 for one it did not unseal: a heap may have read it in each.
    uint32_t unsealedAt;
    // The state an adopted image or a shared texture ends every frame in,
    // undefined for the others.
    mrhiResourceState resting;
    // For a shared texture, the value its turn began at, as it was when
    // imported, and whether the frame hands it over at its end
    // (mrhiResource_HandOver).
    bool shared;
    uint64_t turn;
    bool handOver;
    // A surface image's driver image, its handle being its swapchain's,
    // whether its present time was requested, and the time it is shown
    // no earlier than (0 for none).
    uint64_t image;
    bool timed;
    uint64_t targetNs;
    // Whether a pass declared so far writes it; imports count as written.
    bool written;
    // What the frame's compile filled it with before its first pass.
    mrhiTransientFill fill;
    // Whether it begins the program's passes in the state a library
    // pass's clear leaves, in this frame or carried from an earlier one:
    // the barrier its first program use may then take is the library's.
    bool zeroState;
    // The classes of the kept passes that use it, a bit each (compile.c,
    // ChooseQueues).
    uint8_t usedBy;
    // Whether a kept pass needs it, and the usages kept passes make of
    // it, found by the compile, with the plan's transience, its first
    // and last kept passes (0 for none), the state its first use puts
    // it in and the state it ends in.
    bool needed;
    uint32_t usage;
    bool transient;
    uint32_t firstPass;
    uint32_t lastPass;
    mrhiResourceState firstState;
    mrhiResourceState finalState;
    // Its last kept pass of each class, 0 for none.
    uint32_t lastPassOf[MRHI_PASS_CLASSES];
    // The frame's uses of it, linked in pass order: the first and the last
    // (indices in the use table plus one, 0 for none).
    uint32_t firstUse;
    uint32_t lastUse;
    // The latest use of it the check of a pass met, plus one. It is never
    // reset: it stands only where that use is one the pass at hand made
    // and names this resource back.
    uint32_t checkedUse;
    // The declared resource placed after it (a slot, 0 for none).
    uint32_t nextPlaced;
    // Where the compile placed a declared resource in the frame's memory.
    bool placed;
    uint64_t memoryOffset;
    uint64_t memoryBytes;
} mrhiFrameResource;

// A part of a resource in one state, in the compile's map of it, with,
// by pass class, the latest kept pass that used it since its state was
// last set and the latest that set it (frame pass indices plus one, 0 for
// none): a use racing the part follows its users, any other its setters.
typedef struct mrhiBox
{
    uint32_t baseMip;
    uint32_t mipCount;
    uint32_t baseLayer;
    uint32_t layerCount;
    uint8_t planes;
    mrhiResourceState state;
    uint32_t users[MRHI_PASS_CLASSES];
    uint32_t setters[MRHI_PASS_CLASSES];
} mrhiBox;

// The uses a pass makes of a resource beyond the access kinds.
enum
{
    mrhiUseColorTarget = 16,
    mrhiUseResolve = 17,
    mrhiUseDepthTarget = 18,
};

// A use a pass makes of a resource: its slot in the frame, the access
// kind or target use, whether it reads or writes what is there, and the
// part of a texture it covers.
typedef struct mrhiFrameUse
{
    uint32_t resource;
    // The pass that makes it (a frame pass index), and its resource's next
    // use in the frame, plus one, 0 for none; while its pass is checked,
    // its resource's use before it in that pass.
    uint32_t pass;
    uint32_t next;
    uint8_t use;
    // The state it leaves its part in, and the planes of that part: 1
    // for color or depth, 2 for stencil.
    mrhiResourceState state;
    uint8_t planes;
    bool reads;
    bool writes;
    // Whether it and the pass's uses of its resource before it only read,
    // in one state: another read in that state conflicts with none of them.
    bool shares;
    uint32_t baseMip;
    uint32_t mipCount;
    uint32_t baseLayer;
    uint32_t layerCount;
} mrhiFrameUse;

// The bytes a declared texture takes with its derived usages, and their
// alignment, as the driver said: they rest on nothing but its def.
typedef struct mrhiMeasuredTexture
{
    mrhiTextureDef def;
    uint64_t bytes;
    uint64_t alignment;
} mrhiMeasuredTexture;

// Several times the textures a game's frame declares.
#define MRHI_MEASURED_TEXTURES 64

// A use's place among its pass's by resource: the resource, and the use's
// index in the pass.
typedef struct mrhiUsePlace
{
    uint32_t resource;
    uint32_t use;
} mrhiUsePlace;

// What a group of a pass's dispatches does to a resource, kept at the
// resource's first place in the pass: the group, by its number in the
// pass, and the words of four bytes it reads and writes, from the first to
// one past the last (overlap.c). It says nothing of any other group. A pass
// with targets keeps one by the place of each use it declares, whose first
// words say that a table bound the use to be only read, or to be written,
// and whose second ones the same of a table being set (scope.c).
typedef struct mrhiUseSpan
{
    uint32_t group;
    uint32_t read[2];
    uint32_t written[2];
} mrhiUseSpan;

// The binding tables a container has.
#define MRHI_TABLES 4

// What a render pass's targets are, and what a graphics pipeline expects
// of them: the color formats by location (mrhi_formatNone past the
// count), the depth or stencil format, the sample count, and whether
// depth or stencil is written.
typedef struct mrhiRenderLayout
{
    mrhiFormat colors[MRHI_MAX_COLOR_TARGETS];
    mrhiFormat depth;
    uint32_t samples;
    // The views rendered: 1 without multiview.
    uint32_t views;
    bool writesDepth;
    bool writesStencil;
} mrhiRenderLayout;

// Where a pass's recording stands.
typedef enum mrhiRecording
{
    mrhiRecordingIdle,
    mrhiRecordingOpen,
    mrhiRecordingEnded,
} mrhiRecording;

// Whether a driver of the build may run pass classes on queues of their
// own: not one for the web, where WebGPU has one queue, so that every pass
// runs as its own class there; unless the test driver, which hands on what
// the core chose, is built.
#if defined(__wasm__) && !defined(MAUL_RHI_TEST_DRIVER)
#define MRHI_CLASS_QUEUES false
#else
#define MRHI_CLASS_QUEUES true
#endif

// A pass of the open frame: its class, its uses in the frame's use
// table, its targets as declared, and whether the compile kept it.
typedef struct mrhiFramePass
{
    mrhiPassClass passClass;
    // The class it runs as, which the compile chooses for a transfer pass
    // (compile.c, ChooseQueues): what the plan orders and a driver sees.
    mrhiPassClass runs;
    bool neverCull;
    bool kept;
    // Whether it is the library's own, which no program's id names.
    bool library;
    // Whether the program records it in a native command buffer, and
    // that buffer once handed over (0 before).
    bool native;
    void* nativeCommands;
    uint32_t firstUse;
    uint32_t useCount;
    mrhiColorTarget colorTargets[MRHI_MAX_COLOR_TARGETS];
    uint32_t colorTargetCount;
    mrhiDepthTarget depthTarget;
    // The views it renders: 1 without multiview.
    uint32_t viewCount;
    // The stores the compile derived for its targets.
    mrhiStoreOp colorStores[MRHI_MAX_COLOR_TARGETS];
    mrhiStoreOp depthStore;
    mrhiStoreOp stencilStore;
    // Its recording: an mrhiRecording, claimed atomically by the thread
    // that begins it; its chunks (indices plus one, 0 for none) and the
    // types of the commands in them, by MRHI_COMMAND_BIT; its open
    // debug groups; the code of the limit a command or an upload found
    // full (0 for none); for a render pass, its targets' layout and size;
    // the pipeline last set (a slot plus one and its generation, 0 for
    // none); the tables set, by bit,
    // with the digests of the containers they were set under; and the
    // command that set its index buffer (NULL for none). Those of its
    // vertex buffers are in the device's frameVertices, and the highest
    // slot set, plus one, is its vertexSlots.
    _Atomic uint32_t recording;
    uint32_t firstChunk;
    uint32_t lastChunk;
    uint64_t commandTypes;
    uint32_t debugDepth;
    mrhiDiagnosticCode overflow;
    mrhiRenderLayout layout;
    uint32_t width;
    uint32_t height;
    uint32_t pipeline;
    uint32_t pipelineGeneration;
    uint8_t tablesSet;
    // Whether every table the pipeline reads was found set for it, with
    // bindings that agree (scope.c), since a table or the pipeline was last
    // set. Whether the pipeline still lives is asked at every draw.
    bool tablesReady;
    uint8_t tableDigests[MRHI_TABLES][MRHI_DIGEST_BYTES];
    // The tables' commands, whose payloads are their bindings. Then of the
    // group its last dispatch is in (overlap.c): its number, 0 before the
    // first dispatch; whether that dispatch uses storage through a heap;
    // the tables' commands at the group's first dispatch; and where that
    // dispatch and the last are, a chunk's index plus one and a record's. In
    // a pass with targets the number is 1 once it has set a table (scope.c).
    const mrhiCommand* tables[MRHI_TABLES];
    uint32_t group;
    bool groupHidden;
    const mrhiCommand* groupTables[MRHI_TABLES];
    uint32_t groupChunk;
    uint32_t groupAt;
    uint32_t dispatchChunk;
    uint32_t dispatchAt;
    const mrhiCommand* indices;
    uint32_t vertexSlots;
    // Its occlusion query set (a slot plus one and its generation, 0 for
    // none), and whether one of its queries is open.
    uint32_t occlusionSet;
    uint32_t occlusionGeneration;
    uint64_t occlusionHandle;
    bool occlusionOpen;
    // Its open statistics query: the query and its set's driver
    // handle, which its end records.
    uint32_t statisticsQuery;
    uint64_t statisticsSet;
    bool statisticsOpen;
    // Its timestamp query set's driver handle (0 for none) and the
    // queries written at its start and end (MRHI_NO_QUERY for none).
    uint64_t timestampSet;
    uint32_t timestampBegin;
    uint32_t timestampEnd;
    // Its heap's driver handle, 0 for none.
    uint64_t heap;
    // Its label's bytes, in the device's frameLabels.
    uint32_t labelLength;
    // By class, the latest kept pass of that class it must follow, found by
    // the compile (frame pass indices plus one, 0 for none), and the latest
    // of each class it follows through those and its class's order.
    uint32_t waitFor[MRHI_PASS_CLASSES];
    uint32_t follows[MRHI_PASS_CLASSES];
} mrhiFramePass;

// A surface as the device that configured it keeps it: the surface, the
// driver's swapchain handle, the configuration (without its chain), and
// the last frame that acquired its image, with the answer and the
// frame's slot for the image (0 for none).
typedef struct mrhiSwapchainSlot
{
    mrhiSurfaceId surface;
    uint64_t handle;
    mrhiSurfaceConfig config;
    mrhiImport acquired;
    mrhiResult acquireOutcome;
} mrhiSwapchainSlot;

// A shader container as its device keeps it: its driver handle and its
// reflection, NULL for a free slot.
typedef struct mrhiShaderSlot
{
    uint64_t handle;
    mrhiReflection* reflection;
} mrhiShaderSlot;

// What a pipeline is; none for a free slot.
typedef enum mrhiPipelineKind
{
    mrhiPipelineNone,
    mrhiPipelineCompute,
    mrhiPipelineGraphics,
} mrhiPipelineKind;

// Where a pipeline's creation stands.
typedef enum mrhiPipelineState
{
    mrhiPipelinePending,
    mrhiPipelineReady,
    mrhiPipelineFailed,
} mrhiPipelineState;

// A pipeline as its device keeps it: its kind and state, the request
// its creation answers, its driver handle, its shader's reflection
// (NULL for a free slot) and its entry points there.
typedef struct mrhiPipelineSlot
{
    mrhiPipelineKind kind;
    mrhiPipelineState state;
    uint32_t request;
    uint64_t handle;
    mrhiReflection* reflection;
    uint32_t entries[2];
    // What its entry points read through heaps, so that it is set only in
    // passes naming one.
    mrhiShaderHeapUses heapUses;
    // A graphics pipeline's targets, its vertex buffers (their facts in
    // the device's pipelineVertex), whether it draws strips, and its strip
    // index format.
    mrhiRenderLayout layout;
    uint32_t vertexBufferCount;
    bool strip;
    mrhiIndexFormat stripIndexFormat;
    // Whether the program has it built (pipeline_build.h), what that build
    // is given until it has ended, and the answer of a driver that compiles
    // by itself, held until the build is asked for.
    bool byProgram;
    bool arrived;
    mrhiResult arrivedOutcome;
    struct mrhiKeptPipeline* kept;
} mrhiPipelineSlot;

// What a draw needs of one of a graphics pipeline's vertex buffers: its
// stride, the bytes its attributes reach in an element, and its step.
typedef struct mrhiVertexFacts
{
    uint32_t stride;
    uint32_t lastStride;
    mrhiVertexStepMode stepMode;
} mrhiVertexFacts;

struct mrhiDevice
{
    mrhiInstance* instance;
    // The driver handle of the adapter it was opened on.
    uint64_t adapter;
    // The def's allocator behind the device's guard, which every
    // allocation of the device and its driver goes through.
    mrhiAllocatorGuard allocatorGuard;
    mrhiAllocator allocator;
    mrhiFeatures features;
    // The limits it was granted, and those of its adapter, which tell a
    // value past a granted limit the program could ask for from one the
    // adapter lacks.
    mrhiLimits limits;
    mrhiLimits adapterLimits;
    mrhiDeviceBudgets budgets;
    // Whether each frame fills its transients (mrhiDeviceDef).
    bool fillTransients;
    mrhiDeviceState state;
    // The open request, answered when the device leaves opening.
    uint32_t request;
    // Calls refused as invalid input, counted from any recording thread,
    // and the records of those refusals.
    _Atomic uint64_t misuse;
    mrhiDiagnosticQueue diagnostics;
    mrhiDeviceDriver driver;
    // Who made the device, for its pipeline cache's envelope, and what
    // became of the cache its def gave.
    mrhiAdapterInfo adapterInfo;
    mrhiResult cacheOutcome;
    // The block the device and its tables live in.
    size_t bytes;
    // Samplers: ids, and each slot's driver handle.
    mrhiPool samplers;
    mrhiSamplerSlot* samplerSlots;
    // Buffers: ids, and each slot's driver handle and def.
    mrhiPool buffers;
    mrhiBufferSlot* bufferSlots;
    mrhiPool textures;
    mrhiTextureSlot* textureSlots;
    mrhiPool views;
    mrhiViewSlot* viewSlots;
    // Query sets: ids, each slot's handle and run, and a mark per query:
    // the serial of the frame that last wrote it.
    mrhiPool querySets;
    mrhiQuerySetSlot* querySetSlots;
    _Atomic uint64_t* queryMarks;
    // Bindless heaps.
    mrhiPool heaps;
    mrhiHeapSlot* heapSlots;
    // The surfaces it configured.
    mrhiPool swapchains;
    mrhiSwapchainSlot* swapchainSlots;
    mrhiPool shaders;
    mrhiShaderSlot* shaderSlots;
    mrhiPool pipelines;
    mrhiPipelineSlot* pipelineSlots;
    // By slot, where a build the program asks for stands
    // (pipeline_build.c), the only state another thread reads or writes,
    // and how many the device still has to end.
    _Atomic uint64_t* pipelineBuilds;
    uint32_t buildsOwed;
    // Each graphics pipeline's vertex buffers, vertexBuffers per slot.
    mrhiVertexFacts* pipelineVertex;
    // Pipelines whose creation the driver has not answered; each has room
    // for its answer in the queue.
    uint32_t pendingCount;
    // Frames: whether one is open and its serial, never 0, its resources,
    // the last token given, and the tokens of the frames the GPU has not
    // finished, at most framesInFlight.
    bool frameOpen;
    bool frameCompiled;
    uint32_t frameSerial;
    // Frames begun, never 0 once one is: what query marks hold.
    uint64_t frameNumber;
    mrhiFrameResource* frameResources;
    uint32_t frameResourceCount;
    mrhiFramePass* framePasses;
    uint32_t framePassCount;
    // The uses of the frame's passes: the program's, frameAccesses of
    // them, then the first pass's, one for each fresh buffer the frame
    // imports, added as it imports it.
    mrhiFrameUse* frameUses;
    uint32_t frameUseCount;
    // Each pass's uses again, in its own range, ordered by resource by the
    // compile, for what recording looks up.
    mrhiUsePlace* frameUsePlaces;
    // What each pass's dispatches do to those (overlap.c), from the pass's
    // first dispatch on, or what the tables of a pass with targets do
    // (scope.c), from its first table on; in the bytes of
    // frameBarrierScratch, which only the compile uses.
    mrhiUseSpan* frameUseSpans;
    // The compile's plan: the barriers in the order they run, and room to
    // sort them and to map one resource's states.
    mrhiBarrier* frameBarriers;
    mrhiBarrier* frameBarrierScratch;
    uint32_t frameBarrierCount;
    // The program's frameBarriers and one more a resource, and how many
    // of the planned barriers are the library's: a buffer the first pass
    // zeroes is left in the copy destination state, so its next program
    // use, in that frame or a later one, may take a barrier it would not
    // have taken.
    uint32_t frameBarrierLimit;
    uint32_t frameLibraryBarriers;
    uint32_t* frameCounts;
    mrhiBox* frameBoxes;
    uint32_t frameBoxLimit;
    // The bytes the placed resources take together, and room to order
    // the placed resources a new one meets.
    uint64_t frameMemory;
    uint32_t* frameOrder;
    // What the driver said that declared textures take (memory.c): those it
    // was asked for last, in a ring, how many there have been, and where in
    // it the last one looked for was.
    mrhiMeasuredTexture measured[MRHI_MEASURED_TEXTURES];
    uint32_t measuredCount;
    uint32_t measuredAt;
    // The first declared resource a kept pass uses, by first pass and then
    // by slot, which begins the list placement follows (0 for none).
    uint32_t framePlaced;
    // The frame's command arena: its chunks, and those taken so far.
    // Readbacks: their records and ring, both used in order and taken
    // under the lock, since passes record in parallel; the records taken
    // and freed (counts that only grow), the ring's positions likewise,
    // the readbacks not yet answered, the open frame's first record and
    // position, and each running frame's first record and count.
    mrhiReadback* readbacks;
    uint8_t* readbackRing;
    atomic_flag readbackLock;
    uint32_t readbackHead;
    uint32_t readbackTail;
    uint64_t ringHead;
    uint64_t ringTail;
    uint32_t readbackPending;
    uint32_t frameReadbackFirst;
    uint64_t frameRingFirst;
    uint32_t* runningReadbackFirst;
    uint32_t* runningReadbackCount;
    // Present times: presentTimings records, and those requested or
    // submitted and not yet answered, each with room for its answer.
    mrhiPresentTimeRecord* presentTimes;
    uint32_t presentTimesOwed;
    // The frames' staging: framesInFlight regions of frameUploadBytes, the
    // driver's or the core's own, only ever written here, as the driver's
    // may be slow to read; the open frame's region, the bytes taken of it,
    // and the region of each running frame, beside its token in running.
    uint8_t** uploadRegions;
    uint32_t stagingRegion;
    _Atomic uint64_t stagingTaken;
    // The draws the open frame's counted multi-draws make at most, in
    // all, never past frameIndirectDraws.
    _Atomic uint64_t countedTaken;
    uint32_t* runningRegions;
    // The commands that set each pass's vertex buffers (NULL for none),
    // vertexBuffers per pass.
    const mrhiCommand** frameVertices;
    // The command arena: the program's frameCommandBytes in chunks, and
    // beyond them room for the clears of the frame's first pass, which
    // records first, so the program's passes may take as many chunks as
    // the program asked for past those.
    mrhiCommandChunk* frameChunks;
    uint32_t frameChunkCount;
    uint32_t frameProgramChunks;
    uint32_t frameChunkLimit;
    _Atomic uint32_t frameChunksTaken;
    // Each pass's label, MRHI_MAX_LABEL_BYTES apiece; and the tables a
    // submitted frame's view is built in.
    char* frameLabels;
    mrhiDriverPass* driverPasses;
    mrhiDriverResource* driverResources;
    mrhiDriverAccess* driverAccesses;
    // The last request given, frames' tokens and pipelines' requests
    // alike, and whether the ids have wrapped past UINT32_MAX, after which
    // every id but 0 may have been given. The running frames' tokens and,
    // beside each, its place among the frames the device submitted, which
    // orders them across a wrap; and how many it submitted.
    uint32_t lastRequest;
    bool requestsWrapped;
    uint32_t* running;
    uint64_t* runningSerials;
    uint32_t runningCount;
    uint64_t submissions;
    // The tokens of the last frame submitted and the last finished, and
    // what is known of the device's loss once it is lost.
    uint32_t lastSubmitted;
    uint32_t lastFinished;
    mrhiDeviceLossReport lossReport;
    // A ring of budgets.notifications records.
    mrhiDeviceNotification* queue;
    uint32_t queueHead;
    uint32_t queueCount;
    // What each known format can do on this device: the adapter's
    // capabilities, with the compressed families the device was not
    // granted cleared.
    mrhiFormatCaps formatCaps[MRHI_KNOWN_FORMATS];
};

// The id the device's next request takes, never 0, and takes it.
uint32_t mrhiPeekDeviceRequest(const mrhiDevice* device);
uint32_t mrhiTakeDeviceRequest(mrhiDevice* device);

// mrhi_success for a ready device, mrhi_errorState for one that is not.
mrhiResult mrhiDeviceUsable(const mrhiDevice* device);

// Checks a device def against the instance, the adapter and the floor,
// and returns the adapter it names; NULL with the refusal in statusOut
// (a misuse counted for a malformed def).
const mrhiDriverAdapter* mrhiCheckDeviceDef(mrhiInstance* instance, const mrhiDeviceDef* def,
                                            mrhiResult* statusOut);

// Counts one misuse refused by a check on the device, records it, and
// returns mrhi_errorInvalid.
mrhiResult mrhiDeviceMisuse(mrhiDevice* device, mrhiDiagnosticCode code);

// Checks a shared texture def's shape (shared_texture.c): success for a
// def without mrhi_textureShared, or one sharing takes; the refusal,
// counted as misuse, for another; mrhi_errorUnsupported without the
// shared_textures feature.
mrhiResult mrhiCheckSharedShape(mrhiDevice* device, const mrhiTextureDef* def);

// After a frame is submitted, moves each shared texture it handed over
// to its side's next turn (shared_texture.c).
void mrhiPassTurns(mrhiDevice* device);

// Whether a shared texture's turn has begun on this side: the timeline
// holds its value, and the frames submitted before it was opened have
// finished (shared_texture.c).
MRHI_NODISCARD bool mrhiSharedTurnBegun(const mrhiDevice* device, const mrhiTextureSlot* slot);

// Counts one misuse for a call made from inside the device's allocator,
// records it, and returns mrhi_errorBusy.
mrhiResult mrhiDeviceBusy(mrhiDevice* device);

// Counts one misuse refused by a fixed bound of the library, records it,
// and returns mrhi_errorLimit.
mrhiResult mrhiDeviceOverLimit(mrhiDevice* device, mrhiDiagnosticCode code);

// Records bad untrusted data refused by a check on the device, counting no
// misuse, and returns mrhi_errorFormat.
mrhiResult mrhiDeviceBadData(mrhiDevice* device, mrhiDiagnosticCode code);

// Records a refusal by the limit a code names, counting no misuse, and
// returns mrhi_errorCapacity.
mrhiResult mrhiDeviceFull(mrhiDevice* device, mrhiDiagnosticCode code);

// A value past one of the device's limits answers by its adapter's:
// mrhi_errorCapacity when the adapter's limit holds it, since a device
// asking for more would take it, and mrhi_errorUnsupported when not. Each
// such refusal is recorded under the code naming the limit
// (mrhiLimitDiagnostic), the adapter's for unsupported, and counts no
// misuse. A limit is named by its offset in mrhiLimits.

// Checks a value against the limit at field: success within the device's,
// or the refusal, recorded.
mrhiResult mrhiDeviceLimit(mrhiDevice* device, uint64_t value, uint64_t granted, uint64_t adapter,
                           size_t field);

// Checks an offset against the alignment limit at field, where lower is
// better: success for a multiple of the device's alignment, or the
// refusal, recorded: capacity for a multiple of the adapter's only.
mrhiResult mrhiDeviceAlignment(mrhiDevice* device, uint64_t offset, uint64_t granted,
                               uint64_t adapter, size_t field);

// The field a check of several limits names when every limit holds.
#define MRHI_WITHIN_LIMITS SIZE_MAX

// The answer of a check of several limits that names the first it found
// passed, or MRHI_WITHIN_LIMITS: devicePast against the device's limits,
// adapterPast against the adapter's. Success, or the refusal, recorded.
mrhiResult mrhiDevicePastLimit(mrhiDevice* device, size_t devicePast, size_t adapterPast);

// Checks a value against the device's limit named field (mrhiDeviceLimit).
#define MRHI_DEVICE_LIMIT(device, field, value)                                                    \
    mrhiDeviceLimit((device), (value), (device)->limits.field, (device)->adapterLimits.field,      \
                    offsetof(mrhiLimits, field))

// Checks an offset against the device's alignment limit named field
// (mrhiDeviceAlignment).
#define MRHI_DEVICE_ALIGNMENT(device, field, offset)                                               \
    mrhiDeviceAlignment((device), (offset), (device)->limits.field, (device)->adapterLimits.field, \
                        offsetof(mrhiLimits, field))

// The head every object def opens with.
typedef struct mrhiDefHead
{
    uint32_t cookie;
    const mrhiChain* next;
    const char* label;
    size_t labelLength;
} mrhiDefHead;

// The head of a def pointer.
#define MRHI_DEF_HEAD(def)                                                                         \
    ((mrhiDefHead){(def)->cookie, (def)->next, (def)->label, (def)->labelLength})

// Checks an object def's cookie, extension chain and label on a live
// device: success, or the refusal (invalid input counted as misuse).
mrhiResult mrhiCheckObjectDef(mrhiDevice* device, mrhiDefHead head, uint32_t expected);

// mrhiCheckObjectDef for a def that takes the known chained structs.
mrhiResult mrhiCheckObjectDefWith(mrhiDevice* device, mrhiDefHead head, uint32_t expected,
                                  const mrhiStructType* known, size_t knownCount);

// Checks what a texture def says of its shape on a live device (its
// cookie, chain and label, format, size, layers, mips, samples and view
// formats): success, or the refusal, invalid input counted as misuse.
mrhiResult mrhiCheckTextureShape(mrhiDevice* device, const mrhiTextureDef* def, bool created);

// Checks what a buffer def says of its shape on a live device (its
// cookie, chain and label, and size): success, or the refusal.
mrhiResult mrhiCheckBufferShape(mrhiDevice* device, const mrhiBufferDef* def);

// The bytes a driver makes for a buffer of a size: at least 4, in whole
// fours, as the APIs make no empty buffer and clear and copy in fours.
// The program's size stays the one its ranges are checked against.
static inline uint64_t mrhiBufferAllocation(uint64_t size)
{
    return size == 0 ? 4 : (size + 3) / 4 * 4;
}

// Checks a texture def's usages, and that its format takes them and its
// sample count on the device: success, or the refusal.
mrhiResult mrhiCheckTextureUsage(mrhiDevice* device, const mrhiTextureDef* def);

// Whether a texture of the def's shape may be transient: one 2D layer of
// one mip without view formats, as WebGPU's transient attachments are.
MRHI_NODISCARD bool mrhiIsTransientShape(const mrhiTextureDef* def);

// Whether a format has an aspect; every format has mrhi_aspectAll.
MRHI_NODISCARD bool mrhiFormatHasAspect(mrhiFormat format, mrhiTextureAspect aspect);

// A count, with MRHI_REMAINING resolved to what follows the base.
uint32_t mrhiResolveCount(uint32_t count, uint32_t base, uint32_t total);

// Whether a range of at least one fits in the total.
MRHI_NODISCARD bool mrhiIsRangeValid(uint32_t base, uint32_t count, uint32_t total);

// The def of a texture resource: its declaration, or the imported
// texture's.
const mrhiTextureDef* mrhiFrameTextureOf(const mrhiFrameResource* resource);

// The layers a use's state lives in: its own, but a 3D texture's depth
// slices share its one tracked layer, so a target on any slice covers
// the volume at its mip.
void mrhiTrackedLayers(const mrhiFrameResource* resource, const mrhiFrameUse* use,
                       uint32_t* baseOut, uint32_t* countOut);

// Whether two uses of a resource meet on a part of it, as the plan tracks
// its parts.
MRHI_NODISCARD bool mrhiUsesMeet(const mrhiFrameResource* resource, const mrhiFrameUse* a,
                                 const mrhiFrameUse* b);

// Links a use in the frame's use table after its resource's others, as
// made by a pass (its frame pass index): uses are linked as passes are
// added, so in pass order.
void mrhiLinkUse(mrhiDevice* device, uint32_t index, uint32_t pass);

// Finds a resource of the open frame whose imported object still lives:
// its slot, or 0.
uint32_t mrhiFindFrameResource(const mrhiDevice* device, mrhiResourceId id);

// Resolves a view def against its texture into resolvedOut (its format,
// usage and counts made explicit) and returns whether it is valid there.
MRHI_NODISCARD bool mrhiResolveView(const mrhiTextureDef* texture, const mrhiViewDef* def,
                                    mrhiViewDef* resolvedOut);

// The format a view of a texture takes: the one given, or the texture's
// for mrhi_formatNone; mrhi_formatNone when the texture lists no such
// format.
mrhiFormat mrhiViewFormatOf(const mrhiTextureDef* texture, mrhiFormat format);

// Whether a frame resource is an imported device object.
MRHI_NODISCARD bool mrhiIsImported(const mrhiFrameResource* resource);

// Whether what the frame writes to a resource is seen after it: an
// imported object's or a surface image's.
MRHI_NODISCARD bool mrhiOutlivesFrame(const mrhiFrameResource* resource);

// Orders each kept pass that uses a resource after the frame unsealed it
// after the passes of other classes before the unseal that name a heap, as
// a heap may read a sealed object without its pass declaring it. For the planning, which
// has cleared what each pass follows.
void mrhiFollowHeapReaders(mrhiDevice* device, const mrhiFrameResource* resource);

// Gives the driver back the images the open frame acquired, for a frame
// dropped or whose submission failed.
void mrhiReleaseImages(mrhiDevice* device);

// The usage bit of a texture or buffer a use needs.
uint32_t mrhiUsageOf(const mrhiFrameResource* resource, uint8_t use);

// Whether a state writes what is there.
MRHI_NODISCARD bool mrhiStateWrites(mrhiResourceState state);

// The planes of a format: 3 with stencil, else 1.
uint8_t mrhiFormatPlanes(mrhiFormat format);

// Plans the kept passes' barriers and each resource's lifetime,
// transience and final state: success, or mrhi_errorCapacity.
mrhiResult mrhiPlan(mrhiDevice* device);

// Derives the stores of the kept passes' targets.
void mrhiDeriveStores(mrhiDevice* device);

// Places the declared resources the kept passes use in the frame's
// memory by lifetime: success, or mrhi_errorCapacity when the offsets
// overflow.
mrhiResult mrhiPlace(mrhiDevice* device);

// Marks the first use of each placed resource that takes memory used
// earlier in the frame, adding a buffer's barrier for it, and orders its
// uses after the other classes' passes that used that memory: success,
// or mrhi_errorCapacity when the barriers run out.
mrhiResult mrhiPlanAliasing(mrhiDevice* device);

// Completes the kept passes' waits with the native passes' and finds the
// passes each follows through them and its class's order.
void mrhiOrderPasses(mrhiDevice* device);

// Leaves each imported object in the state the submitted frame left it.
void mrhiApplyFinalStates(mrhiDevice* device);

// Compiles the open frame: culls, derives usages and checks them.
mrhiResult mrhiCompile(mrhiDevice* device);

// Opens the frame's first pass, the library's own, which zeroes the
// fresh buffers and textures the frame imports.
void mrhiBeginZeroPass(mrhiDevice* device);

// Gives the first pass a whole copy destination use of a fresh buffer or
// texture the frame has just imported, by its frame slot plus one.
void mrhiZeroOnFirstUse(mrhiDevice* device, uint32_t resource);

// On a device that fills transients, opens the library's pass before the
// program pass added next.
void mrhiAddFillPass(mrhiDevice* device);

// Drops the fills an earlier compile of the open frame made, before the
// passes are culled again.
void mrhiDropFills(mrhiDevice* device);

// Has the library's passes fill the transients of a planned frame, each
// whole before the first kept pass that uses it, but for one that pass
// clears whole and keeps, and one the plan found living only inside its
// render passes. The frame is then planned again.
void mrhiAddFills(mrhiDevice* device);

// Gives the filled textures the usages their fills need, once the
// program's own were checked.
void mrhiUseFills(mrhiDevice* device);

// The command that fills a resource.
mrhiCommand mrhiFillOf(const mrhiDevice* device, uint32_t slot);

// Whether a pass overwrites all of a texture with a clear it keeps: one
// mip and layer, its color or depth target.
MRHI_NODISCARD bool mrhiClearsWhole(const mrhiDevice* device, const mrhiFramePass* pass,
                                    uint32_t slot);

// A whole copy destination use of a buffer or texture, by its frame slot
// plus one.
mrhiFrameUse mrhiWholeCopy(const mrhiDevice* device, uint32_t slot);

// The program's passes among the open frame's.
uint32_t mrhiProgramPasses(const mrhiDevice* device);

// The program's pass an id names in the open frame, or NULL for a stale
// one.
mrhiFramePass* mrhiFindPass(mrhiDevice* device, mrhiPassId id);

// After a frame was submitted: the buffers and textures it imported are
// no longer fresh.
void mrhiMarkZeroed(mrhiDevice* device);

// Whether a format can take the usages on the device.
MRHI_NODISCARD bool mrhiFormatTakes(const mrhiDevice* device, mrhiFormat format,
                                    mrhiTextureUsage usage);

// Destroys a texture's views and ends their ids.
void mrhiDestroyViewsOf(mrhiDevice* device, mrhiTextureSlot* texture);

// Ends the configuration in a live swapchain slot: the driver's
// swapchain, the surface's record of it, and the slot.
void mrhiEndConfiguration(mrhiDevice* device, uint32_t swapchain);

// Ends every configuration the device holds.
void mrhiEndConfigurations(mrhiDevice* device);

// Destroys every shader the device holds, in its driver and its tables.
void mrhiDestroyShaders(mrhiDevice* device);

// Checks the pipeline cache a def gives and hands its blob to the
// driver: what became of it, for mrhiDevice_GetPipelineCacheOutcome.
mrhiResult mrhiImportPipelineCache(mrhiDevice* device, const void* bytes, size_t size);

// Destroys every texture with its views, buffer, sampler and query set the
// device holds, once its heaps are gone.
void mrhiDestroyObjects(mrhiDevice* device);

// Destroys every pipeline the device holds, answering none.
void mrhiDestroyPipelines(mrhiDevice* device);

// Whether the queue has room for one more answer beside those it holds
// and those running frames, pending pipelines and readbacks will give.
MRHI_NODISCARD bool mrhiHasAnswerRoom(const mrhiDevice* device);

// The answers the queue still has room for.
uint32_t mrhiAnswerRoom(const mrhiDevice* device);

// Readbacks as frames begin, are dropped and finish: the open frame's
// first record and position marked; its readbacks rolled back; a
// finished frame's readbacks answered with its outcome.
void mrhiMarkReadbacks(mrhiDevice* device);
void mrhiDropReadbacks(mrhiDevice* device);
void mrhiAnswerReadbacks(mrhiDevice* device, uint32_t first, uint32_t count, mrhiResult outcome);

// Moves on the present times in one state, those of a frame's token
// alone when they are submitted and it is not 0: requested ones freed
// as their frame is dropped, or given its token as it is submitted; and
// submitted ones answered with an outcome, as their frame fails or the
// device is lost. Whether any was found, which moving to the same state
// only finds. And takes in the driver's answers.
MRHI_NODISCARD bool mrhiMovePresentTimes(mrhiDevice* device, mrhiPresentTimeState from,
                                         mrhiPresentTimeState to, uint32_t token,
                                         mrhiResult outcome);
void mrhiTakePresentTimes(mrhiDevice* device);

// Queues an answer the device made room for.
void mrhiQueueAnswer(mrhiDevice* device, mrhiDeviceNotificationKind kind, uint32_t request,
                     mrhiResult outcome);

// Answers a pending pipeline the driver finished, by its tag: its slot
// above its request.
void mrhiFinishPipeline(mrhiDevice* device, uint64_t tag, mrhiResult outcome);

// Answers every pending pipeline of a device being lost.
void mrhiLosePipelines(mrhiDevice* device);

// Loses a device, once: its state, the driver's report, then a loss
// notice and every answer still owed, each mrhi_errorDeviceLost.
void mrhiLoseDevice(mrhiDevice* device);

// Passes a driver call's status through, losing the device when it is
// mrhi_errorDeviceLost.
mrhiResult mrhiDriverStatus(mrhiDevice* device, mrhiResult status);

// Checks the query sets a pass def names: success; mrhi_errorStale for
// one the device no longer has; or mrhi_errorInvalid for an occlusion
// set that is not one or is named by a pass without targets, or
// timestamps that are not a graphics pass's two different queries, at
// least one given, in range and not yet written this frame.
mrhiResult mrhiCheckPassQueries(const mrhiDevice* device, const mrhiPassDef* def);

// Marks a checked pass def's timestamp queries written this frame and
// keeps them in its pass.
void mrhiMarkPassTimestamps(mrhiDevice* device, const mrhiPassDef* def, mrhiFramePass* pass);

// Builds the view of the open, compiled frame a driver is
// submitted.
void mrhiViewFrame(mrhiDevice* device, mrhiDriverFrame* frameOut);

#endif // MAUL_RHI_SRC_DEVICE_CORE_H
