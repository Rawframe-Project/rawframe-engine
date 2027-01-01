// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The driver SPI at the instance level, as the core calls it. A
// driver reports finished work only when the core polls it, and never
// calls the core. Installed as maul-rhi/spi/driver.h, with command.h,
// reflection.h and container.h, for drivers built outside the tree:
// their types are the SPI, while the core functions they declare are
// not.

#ifndef MAUL_RHI_SRC_DRIVER_H
#define MAUL_RHI_SRC_DRIVER_H

#include "command.h"
#include "reflection.h"

#include "maul-rhi/heap.h"
#include "maul-rhi/pipeline.h"

// The SPI version a driver's vtable must carry. Any change to the SPI
// headers or to a public type they reach, or to what a driver must do or
// may assume, raises it; 4 is the first installed.
#define MRHI_SPI_VERSION 36
// What a driver sees at this version, as tools/check_spi_version.py
// digests it; --write records it.
// SPI digest: d998765c2a17c371973760380b2361bb79203995a52578c2ad204f558140e20a

// The pass classes (mrhiPassClass): graphics, async compute and transfer.
#define MRHI_PASS_CLASSES 3

// The 64-bit counters a pipeline statistics query writes.
#define MRHI_STATISTICS_COUNTERS 11

// The bytes a resolve writes per query of a type: eleven counters for a
// statistics query, one value for another.
static inline uint64_t mrhiQueryBytes(mrhiQueryKind kind)
{
    return (kind == mrhi_queryPipelineStatistics ? MRHI_STATISTICS_COUNTERS : 1u) *
           sizeof(uint64_t);
}

// An adapter as a driver reports it: its handle, never zero, its facts,
// and the features and limits it can grant.
typedef struct mrhiDriverAdapter
{
    uint64_t handle;
    mrhiAdapterInfo info;
    mrhiFeatures features;
    mrhiLimits limits;
    // Whether its devices have memory of their own that the core writes
    // uploads to (uploadRegion).
    bool mapsUploads;
} mrhiDriverAdapter;

// The adapters a search saw and left out, as a driver and then the core
// tell of them: each with its reason, one of mrhiLeftOutReason.
typedef struct mrhiDriverLeftOut
{
    uint32_t count;
    mrhiLeftOutAdapter adapters[MRHI_MAX_LEFT_OUT_ADAPTERS];
} mrhiDriverLeftOut;

// Tells of an adapter left out, while there is room for it.
static inline void mrhiLeaveOut(mrhiDriverLeftOut* leftOut, const mrhiAdapterInfo* info,
                                mrhiLeftOutReason reason, int32_t nativeResult)
{
    if (leftOut->count < MRHI_MAX_LEFT_OUT_ADAPTERS)
    {
        leftOut->adapters[leftOut->count++] =
            (mrhiLeftOutAdapter){.info = *info, .reason = reason, .nativeResult = nativeResult};
    }
}

// What a search asks of a driver: the order of its adapters, whether
// software ones may answer, and how many the core needs at most, 0 for
// all.
typedef struct mrhiDriverSearch
{
    mrhiPowerPreference preference;
    bool allowSoftware;
    uint32_t most;
} mrhiDriverSearch;

// Finished work: the tag the core gave the request, and its outcome; or,
// with tag 0 and mrhi_errorDeviceLost, the device's loss.
typedef struct mrhiDriverEvent
{
    uint64_t tag;
    mrhiResult outcome;
} mrhiDriverEvent;

// The answer for a timed surface image: its frame's tag, its slot in
// that frame's resources plus one, and when it reached the screen, in
// the host's monotonic nanoseconds (mrhiPresentTime), shownNs and
// refreshNs 0 unless it was shown.
typedef struct mrhiDriverPresentTime
{
    uint64_t tag;
    uint32_t resource;
    mrhiPresentTime time;
} mrhiDriverPresentTime;

// A compute pipeline the core has checked, as its driver makes it: its
// label, its shader's driver handle and reflection, the entry point
// there, and the program's constant values, each id known and at most
// once, with every required one given. A value converts to its
// constant's type as WebGPU converts it, which the driver does too: a
// boolean is true when not 0, an integer's fraction is truncated, and a
// float rounds to the nearest 32-bit one, all within the type.
typedef struct mrhiDriverComputePipeline
{
    const char* label;
    size_t labelLength;
    uint64_t shader;
    const mrhiReflection* reflection;
    uint32_t entry;
    const mrhiConstantValue* constants;
    uint32_t constantCount;
    // Whether the program asks for its compiling apart, by buildPipeline.
    // The creation then only takes its handle and what it may need the
    // allocator for, and no poll answers it. A driver that compiles it all
    // the same answers it as any other.
    bool byProgram;
} mrhiDriverComputePipeline;

// A graphics pipeline the core has checked, as its driver makes it: its
// shader's driver handle and reflection, its entry points there (the
// fragment entry entryCount for none), and its def, whose last color
// target, if any, has a format: the core leaves out trailing ones without,
// as it does a pass's trailing null targets, so that the counts of a
// pipeline and a pass it may draw in agree. Its constant values are as a
// compute pipeline's.
typedef struct mrhiDriverGraphicsPipeline
{
    uint64_t shader;
    const mrhiReflection* reflection;
    uint32_t vertexEntry;
    uint32_t fragmentEntry;
    const mrhiGraphicsPipelineDef* def;
    // As a compute pipeline's.
    bool byProgram;
} mrhiDriverGraphicsPipeline;

// What a submitted frame's resource is to the driver.
typedef enum mrhiDriverResourceKind
{
    // A texture or buffer the frame makes in its memory.
    mrhiDriverTransientTexture,
    mrhiDriverTransientBuffer,
    // A device texture or buffer, by its handle.
    mrhiDriverDeviceTexture,
    mrhiDriverDeviceBuffer,
    // An image acquired from a swapchain, by the swapchain's handle and
    // the image, presented after the frame's work.
    mrhiDriverSurfaceImage,
} mrhiDriverResourceKind;

// A resource of a submitted frame: its kind; whether a kept pass uses it
// (the driver makes nothing for one no pass does); a device object's or
// swapchain's handle (0 for a transient); a surface image's image; a
// texture's def, whose usage is the usage field for a transient; a
// buffer's bytes; its usage, a transient's the one its passes derive;
// where a transient lives in the frame's memory; and whether a device
// object began the frame sealed, which a heap may read it in without the
// frame declaring it.
//
// A shared texture (made with mrhi_textureShared, or opened with
// importTexture) also names its turn: the value of its timeline the
// frame waits for before its first use, which the timeline has already
// reached when the core imports it (0 for none), and the value it signals
// once the frame's work has finished, reached by the time the core sees
// the frame finish, after which the other side may use it (0 for none,
// when the frame keeps the turn). A shared texture rests sampled: the
// frame's barriers begin and end it so. The frame names it even when no
// kept pass uses it (needed is false), and its signal is still owed.
//
// A surface image is timed when the program asked when it reaches the
// screen: the driver answers it once through presentTimes. Its targetNs,
// on a device granted present_timing_target, is the time in the host's
// monotonic nanoseconds it is shown no earlier than (0 for none); a
// timed image with a target is answered at most a second after the later
// of its frame's end and the target.
typedef struct mrhiDriverResource
{
    mrhiDriverResourceKind kind;
    bool needed;
    bool sealed;
    uint64_t handle;
    uint64_t image;
    const mrhiTextureDef* texture;
    uint64_t size;
    uint32_t usage;
    uint64_t memoryOffset;
    uint64_t memoryBytes;
    uint64_t sharedWait;
    uint64_t sharedSignal;
    bool timed;
    uint64_t targetNs;
} mrhiDriverResource;

// A resource a kept pass declares, its targets among them: its frame
// slot plus one, and the state the use leaves it in.
typedef struct mrhiDriverAccess
{
    uint32_t resource;
    mrhiResourceState state;
} mrhiDriverAccess;

// A kept pass of a submitted frame: its id, which its barriers name; its
// class, for a program's transfer pass that of the passes in the frame that
// use what it copies, and its label (labelLength bytes of UTF-8 without
// NUL); its targets,
// naming frame resources by slot plus one, a color target 0 for a
// location without one (WebGPU's null attachment) but never the last,
// with the stores the compile derived; its render area; its occlusion query set's handle (0 for
// none); its timestamp query set's handle and the queries written at
// its start and end (MRHI_NO_QUERY for none); its heap's handle (0 for
// none); the resources it declares, which a heap may reach unbound; its
// first command chunk, an index into the frame's chunks plus one (0 for
// none), each chunk naming the next; and, by class, the latest pass of
// that class it must follow (a null id for none, always for its own
// class). Passes of one class run in the frame's order. A driver that runs
// classes on queues of their own orders each pass after the passes its
// waitFor names, and the frame's end after every class's last pass; one
// that runs every pass on one queue in the frame's order may ignore it.
typedef struct mrhiDriverPass
{
    mrhiPassId id;
    mrhiPassClass passClass;
    const char* label;
    size_t labelLength;
    mrhiColorTarget colorTargets[MRHI_MAX_COLOR_TARGETS];
    mrhiStoreOp colorStores[MRHI_MAX_COLOR_TARGETS];
    uint32_t colorTargetCount;
    // Where it is read-only, every part of its texture that the pass samples
    // is in mrhi_stateDepthRead, the target or not.
    mrhiDepthTarget depthTarget;
    mrhiStoreOp depthStore;
    mrhiStoreOp stencilStore;
    uint32_t width;
    uint32_t height;
    // The views it renders, each into the next layer of every target: 1
    // without multiview.
    uint32_t viewCount;
    uint64_t occlusionSet;
    uint64_t timestampSet;
    uint32_t timestampBegin;
    uint32_t timestampEnd;
    uint64_t heap;
    const mrhiDriverAccess* accesses;
    uint32_t accessCount;
    // Its first chunk of commands, an index plus one, 0 for a pass without
    // any; and the types of the commands in its chunks, a MRHI_COMMAND_BIT
    // for each, so that a driver looks for a kind only where there is one.
    uint32_t firstChunk;
    uint64_t commandTypes;
    // A native pass's command buffer, which the driver runs in its place
    // instead of a command stream; 0 for any other pass, and for a native
    // pass the program gave none (NULL).
    bool native;
    void* nativeCommands;
    mrhiPassId waitFor[MRHI_PASS_CLASSES];
} mrhiDriverPass;

// A heap entry as its driver writes it: its kind, the view's or
// buffer's driver handle, a buffer's range with its size resolved,
// and whether shaders may write it.
typedef struct mrhiDriverHeapEntry
{
    mrhiHeapEntryKind kind;
    bool writable;
    uint64_t handle;
    uint64_t offset;
    uint64_t size;
} mrhiDriverHeapEntry;

// A submitted frame as the driver sees it: its resources by frame slot
// less one; its kept passes in the order they run; its barriers in the
// order they run, each before a pass or, with a null pass id, at the
// frame's end; its command chunks; its upload bytes, which copies from
// staging read at the offsets they name, valid until the frame
// finishes, and the region they are in, whose memory is the driver's where
// it gave some (uploadRegion); the readback ring, which the driver fills at the offsets
// readbacks name before it reports the frame finished; and the bytes
// its transients take together. Everything else is valid during the
// call.
typedef struct mrhiDriverFrame
{
    const mrhiDriverResource* resources;
    uint32_t resourceCount;
    const mrhiDriverPass* passes;
    uint32_t passCount;
    const mrhiBarrier* barriers;
    size_t barrierCount;
    const mrhiCommandChunk* chunks;
    uint32_t chunkCount;
    const uint8_t* staging;
    uint64_t stagingBytes;
    uint32_t stagingRegion;
    uint8_t* readbackRing;
    uint64_t readbackBytes;
    uint64_t memoryBytes;
} mrhiDriverFrame;

// The driver side of a device: its vtable and pointer. A device driver
// is made at once and opens in the background; its instance driver
// answers the opening through a poll event. A def's label is valid
// (label.h) and read only during the call that passes it. Command
// streams name device objects by driver handle, and an object destroyed
// while a frame records may still be named by that frame's streams: a
// driver retires a destroyed object only once the next frame submitted
// after the call has finished, or when the device is destroyed.
typedef struct mrhiDeviceDriverVtable
{
    uint32_t spiVersion;
    uint32_t size;
    // First in every SPI version, so that the core can destroy a device
    // whose vtable fails the handshake. The core destroys everything it
    // had the device make before it.
    void (*destroy)(void* self);
    // Makes a sampler the core has checked; its handle, never zero.
    mrhiResult (*createSampler)(void* self, const mrhiSamplerDef* def, uint64_t* handleOut);
    void (*destroySampler)(void* self, uint64_t handle);
    // Makes a buffer the core has checked; its handle, never zero.
    mrhiResult (*createBuffer)(void* self, const mrhiBufferDef* def, uint64_t* handleOut);
    void (*destroyBuffer)(void* self, uint64_t handle);
    // Makes a texture the core has checked; its handle, never zero.
    mrhiResult (*createTexture)(void* self, const mrhiTextureDef* def, uint64_t* handleOut);
    // Destroys a texture whose views the core has destroyed.
    void (*destroyTexture)(void* self, uint64_t handle);
    // Makes a view of a texture from a def the core has checked and
    // resolved: its format, usage and counts filled in.
    mrhiResult (*createView)(void* self, uint64_t texture, const mrhiViewDef* def,
                             uint64_t* handleOut);
    void (*destroyView)(void* self, uint64_t handle);
    // Configures a surface, by its instance driver's handle, from a
    // config the core has checked; its swapchain handle, never zero.
    // oldSwapchain, 0 for none, is retired when this succeeds. On a
    // failure, swapchainOut is oldSwapchain while it still works: a
    // refusal before the platform retired it. It is 0 once the platform
    // has retired it, which a failed platform call may also do.
    mrhiResult (*configureSurface)(void* self, uint64_t surface, const mrhiSurfaceConfig* config,
                                   uint64_t oldSwapchain, uint64_t* swapchainOut);
    void (*unconfigureSurface)(void* self, uint64_t swapchain);
    // Makes a shader from a container the core has checked, labeled by
    // the def; its handle, never zero. The container's bytes are only
    // read during the call. Code the platform refuses is told here, as
    // mrhi_errorPlatform, or, by a driver that compiles it only for a
    // pipeline, by each pipeline made of it. The core destroys every shader
    // before its device.
    mrhiResult (*createShader)(void* self, const mrhiShaderDef* def, const mrhiContainer* container,
                               uint64_t* handleOut);
    void (*destroyShader)(void* self, uint64_t handle);
    // Starts a compute pipeline, answered by a poll event with the tag; its
    // handle, never zero, at once. An immediate failure is returned
    // instead. Everything it is given is only read during the call.
    mrhiResult (*createComputePipeline)(void* self, const mrhiDriverComputePipeline* pipeline,
                                        uint64_t tag, uint64_t* handleOut);
    // Starts a graphics pipeline as createComputePipeline starts a compute
    // one.
    mrhiResult (*createGraphicsPipeline)(void* self, const mrhiDriverGraphicsPipeline* pipeline,
                                         uint64_t tag, uint64_t* handleOut);
    // Compiles a pipeline whose creation said byProgram, given what the
    // creation was given again, and returns what became of it; or
    // mrhi_empty where the creation has started that itself, which a poll
    // event with its tag then answers, before this call or after it. It is
    // called once for such a pipeline at most, from any thread, while others
    // call anything of the device but destroy, other builds among them. So
    // it writes nothing but its own pipeline and what the driver guards
    // against other threads itself, such as code of a shader compiled for
    // the first pipeline that needs it, and calls nothing of the allocator. The core destroys
    // neither the pipeline nor its shader before it has returned. One of the two is NULL.
    mrhiResult (*buildPipeline)(void* self, uint64_t handle,
                                const mrhiDriverComputePipeline* compute,
                                const mrhiDriverGraphicsPipeline* graphics);
    // Destroys a pipeline, pending or not; a pending one is never
    // reported.
    void (*destroyPipeline)(void* self, uint64_t handle);
    // Fills what the driver knows of its device's loss: the reason, the
    // faulting frame's tag and pass index when the API tells, and a
    // message. Called once, when the core loses the device.
    void (*lossReport)(void* self, mrhiDeviceLossReport* reportOut);
    // Acquires a swapchain's next image: mrhi_success or mrhi_suboptimal
    // with the image, never zero; mrhi_occluded or mrhi_errorOutOfDate
    // without one; or mrhi_errorDeviceLost.
    mrhiResult (*acquireImage)(void* self, uint64_t swapchain, uint64_t* imageOut);
    // Takes back an image a frame acquired and will not present, to hand
    // out again; its swapchain may have been unconfigured since.
    void (*releaseImage)(void* self, uint64_t swapchain, uint64_t image);
    // Makes a query set the core has checked; its handle, never zero.
    mrhiResult (*createQuerySet)(void* self, const mrhiQuerySetDef* def, uint64_t* handleOut);
    void (*destroyQuerySet)(void* self, uint64_t handle);
    // The nanoseconds per timestamp tick of a device granted timestamps.
    double (*timestampPeriod)(void* self);
    // Takes a pipeline cache blob it exported on an earlier run, right
    // after the device is made; false when it declines it. The bytes are
    // only read during the call.
    bool (*importPipelineCache)(void* self, const void* bytes, size_t size);
    // Writes its pipeline cache blob when capacity allows and returns its
    // size either way: of what it wrote, or a size past capacity when it
    // did not fit. The blob may grow from one call to the next while
    // buildPipeline runs on another thread.
    size_t (*exportPipelineCache)(void* self, void* bytes, size_t capacity);
    // The bytes a declared texture with its derived usages takes, and
    // their alignment, a power of two; 0 bytes when the GPU keeps it on
    // chip. The answer rests on the def alone: the core keeps it and may
    // never ask for a like def again.
    void (*textureMemory)(const void* self, const mrhiTextureDef* def, uint64_t* bytesOut,
                          uint64_t* alignmentOut);
    // The bytes a declared buffer with its derived usages takes, and their
    // alignment, a power of two.
    void (*bufferMemory)(const void* self, const mrhiBufferDef* def, uint64_t* bytesOut,
                         uint64_t* alignmentOut);
    // The memory of a region of uploads, below the device's framesInFlight,
    // of frameUploadBytes and aligned to 512, the same until the device is
    // destroyed; no function where the adapter does not say mapsUploads. The
    // core asks for each region once, when a device that uploads is made,
    // and writes there what a frame stages, forward and never reading it, so
    // write-combined memory serves; what a pass wrote has left the
    // processor's own buffers once the pass has ended. A region belongs to
    // one frame until that has finished or was dropped.
    uint8_t* (*uploadRegion)(void* self, uint32_t region);
    // Has the blocks that buffers and textures are placed in hold at least
    // these bytes, those in use included, until the next call. A kind asked
    // for less than before frees its empty blocks past that first, then what
    // is missing is made; blocks that are there count, and asking again
    // changes nothing, a spare empty block included. mrhi_errorMemory when
    // memory or the system's budget for it runs out, mrhi_errorCapacity when
    // the driver's own room for blocks does, or mrhi_errorPlatform, with the
    // blocks made until then kept.
    // A resource made later is not held to the budget. A driver that places
    // nothing itself succeeds and does nothing.
    mrhiResult (*reserveMemory)(void* self, uint64_t bufferBytes, uint64_t textureBytes);
    // Makes what the driver itself needs for indirect dispatches, for
    // indirect draws whose vertex entry reads the vertex or instance number,
    // or for both, unless it is made: mrhi_success when it has all that is
    // asked for, mrhi_errorUnsupported when the system refuses some of it,
    // then or before, or mrhi_errorDeviceLost. A driver that needs nothing
    // succeeds. Builds may run on other threads meanwhile.
    mrhiResult (*prepareIndirect)(void* self, bool dispatches, bool draws);
    // Fills in how the card's memory stands, given as zeros: what the
    // driver cannot tell stays 0. A frame may be open.
    void (*deviceMemory)(void* self, mrhiDeviceMemory* memoryOut);
    // Runs a frame on the GPU; finished, it is reported by poll with the
    // tag. A refusal with mrhi_errorCapacity or mrhi_errorMemory names
    // what ran out in budgetOut, one of the mrhi_diagnosticSubmit codes; any
    // other answer leaves it 0.
    mrhiResult (*submitFrame)(void* self, const mrhiDriverFrame* frame, uint64_t tag,
                              mrhiDiagnosticCode* budgetOut);
    // Moves up to capacity finished frames and pipelines into events and
    // returns how many it moved.
    size_t (*poll)(void* self, mrhiDriverEvent* events, size_t capacity);
    // Waits up to timeoutNs for a frame and returns whether it finished;
    // a finished frame is still reported by poll.
    bool (*waitFrame)(void* self, uint64_t tag, uint64_t timeoutNs);
    // Makes a heap the core has checked, every entry empty; its handle,
    // never zero. Its destruction waits for the frames that used it, as
    // other objects' do.
    mrhiResult (*createHeap)(void* self, const mrhiHeapDef* def, uint64_t* handleOut);
    void (*destroyHeap)(void* self, uint64_t handle);
    // Writes an entry the core has checked and found empty, which no
    // running frame reads.
    void (*writeHeapEntry)(void* self, uint64_t heap, uint32_t index,
                           const mrhiDriverHeapEntry* entry);
    void (*writeHeapSampler)(void* self, uint64_t heap, uint32_t index, uint64_t sampler);
    // Describes a texture made with mrhi_textureShared for another
    // device: fills the adapter's identity, the memory's bytes, new
    // handles to the memory and the texture's timeline, which the program
    // owns, and an id drawn from the platform's random source, never
    // zero, which no other export shares; the core fills the rest.
    // mrhi_errorPlatform when the platform makes no handle. Called only
    // by a device granted shared_textures.
    mrhiResult (*exportTexture)(void* self, uint64_t texture, mrhiSharedTexture* sharedOut);
    // Opens a texture another device shares as a texture of the def,
    // from a description whose driver, format, size, usage and bytes the
    // core checked; its handle, never zero. The handles stay the
    // program's. mrhi_errorUnsupported for another adapter,
    // mrhi_errorInvalid for a handle that names nothing, and
    // mrhi_errorPlatform for handles the platform refuses or memory
    // other than described. Called only by a device granted
    // shared_textures.
    mrhiResult (*importTexture)(void* self, const mrhiSharedTexture* shared,
                                const mrhiTextureDef* def, uint64_t* handleOut);
    // Whether a shared texture's timeline holds exactly a value, read
    // without waiting: the value a side's turn begins at, which the
    // timeline passes when that side hands the texture over.
    bool (*sharedReady)(void* self, uint64_t texture, uint64_t value);
    // Moves up to capacity answers for timed surface images into times
    // and returns how many it moved. Each timed image of a frame that
    // finished without error is answered once, and only after poll
    // reported its frame: with mrhi_presentUnknown when its swapchain was
    // configured again or ended first. A frame that finished with an error
    // has its images answered by the core. Called only by a device granted
    // present_timing.
    size_t (*presentTimes)(void* self, mrhiDriverPresentTime* times, size_t capacity);
} mrhiDeviceDriverVtable;

typedef struct mrhiDeviceDriver
{
    const mrhiDeviceDriverVtable* vtable;
    void* self;
} mrhiDeviceDriver;

// Keeps the first part of a device that was refused, with how much of it was
// asked for and the system's answer.
static inline void mrhiRefusePart(mrhiDeviceRefusal* refusal, mrhiRefusedPart part, uint64_t size,
                                  int32_t nativeResult)
{
    if (refusal->part == mrhi_refusedNone)
    {
        refusal->part = part;
        refusal->size = size;
        refusal->nativeResult = nativeResult;
    }
}

typedef struct mrhiInstanceDriverVtable
{
    uint32_t spiVersion;
    uint32_t size;
    // Starts a search for adapters, answered by an event with the tag. The
    // search is only read during the call; getAdapters gets it again.
    mrhiResult (*requestAdapters)(void* self, const mrhiDriverSearch* search, uint64_t tag);
    // Moves up to capacity finished requests into events and returns
    // how many it moved.
    size_t (*poll)(void* self, mrhiDriverEvent* events, size_t capacity);
    // Copies up to capacity adapters of the last finished search and returns
    // how many it found. A driver that must open an adapter to read it, and
    // knows the order of the preference before, may stop at the first most
    // of them and hold what it opened for createDevice until the next
    // search, the next opening or its end. When some of those do not suit
    // the core, it asks again for more. Any other driver lists all, and the
    // core orders and cuts them. An adapter that lacks what the driver needs
    // of every device is not among them but told of in leftOut
    // (mrhiLeaveOut), which is empty at the call. One the search excludes is
    // in neither; the core drops a software one told of all the same.
    size_t (*getAdapters)(void* self, const mrhiDriverSearch* search, mrhiDriverAdapter* adapters,
                          size_t capacity, mrhiDriverLeftOut* leftOut);
    // Fills what a format can do on an adapter.
    void (*getFormatCaps)(const void* self, uint64_t adapter, mrhiFormat format,
                          mrhiFormatCaps* capsOut);
    // Makes a surface from the one source chained on a def the core has
    // checked; its handle, never zero. mrhi_errorUnsupported for a
    // source the driver cannot use.
    mrhiResult (*createSurface)(void* self, const mrhiChain* source, const mrhiSurfaceDef* def,
                                uint64_t* handleOut);
    void (*destroySurface)(void* self, uint64_t handle);
    // Fills what a surface can do on an adapter, the floors included
    // when the adapter presents there.
    void (*getSurfaceCaps)(const void* self, uint64_t surface, uint64_t adapter,
                           mrhiSurfaceCaps* capsOut);
    // Makes a device on an adapter from a def the core has checked (its
    // features and limits are the grant, its label read only during the
    // call), opening it in the background: the open is answered by an
    // event with the tag. An immediate failure is returned instead, with what
    // was refused in refusalOut (mrhiRefusePart), which comes as zeros and whose
    // result the core fills.
    mrhiResult (*createDevice)(void* self, uint64_t adapter, const mrhiDeviceDef* def, uint64_t tag,
                               mrhiDeviceDriver* deviceOut, mrhiDeviceRefusal* refusalOut);
    void (*destroy)(void* self);
} mrhiInstanceDriverVtable;

// A driver as an instance holds it.
typedef struct mrhiInstanceDriver
{
    const mrhiInstanceDriverVtable* vtable;
    void* self;
} mrhiInstanceDriver;

// The handshake: success for a vtable of this SPI version, at least
// the size the core knows, with every function; otherwise
// mrhi_errorVersion for another version, or mrhi_errorInvalid. A
// driver's own functions are not checked further.
mrhiResult mrhiCheckInstanceVtable(const mrhiInstanceDriverVtable* vtable);
mrhiResult mrhiCheckDeviceVtable(const mrhiDeviceDriverVtable* vtable);

#endif // MAUL_RHI_SRC_DRIVER_H
