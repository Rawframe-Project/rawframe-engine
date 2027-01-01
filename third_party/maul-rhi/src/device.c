// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Devices: made at once and opened by their driver, with the
// features and limits asked for checked against the adapter and the
// floor.

#include "allocator.h"
#include "capabilities_core.h"
#include "chain.h"
#include "device_core.h"
#include "heap_core.h"
#include "instance_core.h"
#include "invariant.h"
#include "label.h"
#include "outputs.h"
#include "pipeline_build.h"

#include "generated/out_copies.h"
#include "maul-rhi/vulkan.h"

#include <stdalign.h>
#include <stdatomic.h>
#include <stddef.h>

#define DEVICE_DEF_COOKIE 0x6D726476u

mrhiDeviceDef mrhiDefaultDeviceDef(void)
{
    mrhiDeviceDef def = {0};
    def.cookie = DEVICE_DEF_COOKIE;
    def.limits = mrhiDefaultLimits();
    def.budgets.notifications = 256;
    def.budgets.samplers = 256;
    def.budgets.buffers = 4096;
    def.budgets.textures = 4096;
    def.budgets.views = 8192;
    def.budgets.surfaces = 8;
    def.budgets.frameResources = 1024;
    def.budgets.framePasses = 256;
    def.budgets.frameAccesses = 4096;
    def.budgets.frameBarriers = 4096;
    def.budgets.shaders = 256;
    def.budgets.pipelines = 1024;
    def.budgets.frameCommandBytes = 1u << 20;
    def.budgets.frameUploadBytes = 1u << 20;
    def.budgets.readbackBytes = 1u << 20;
    def.budgets.readbacks = 64;
    def.budgets.presentTimings = 16;
    def.budgets.querySets = 16;
    def.budgets.queries = 4096;
    def.budgets.heaps = 4;
    def.budgets.frameIndirectDraws = 1u << 18;
    return def;
}

// The chained structs a device def accepts.
static const mrhiStructType s_deviceStructs[] = {
#ifdef MAUL_RHI_VULKAN_DRIVER
    mrhi_structDeviceVulkanAdopt,
    mrhi_structDeviceVulkanExtensions,
#endif
    mrhi_structNone,
};

// Whether the def's Vulkan structs are well formed.
MRHI_NODISCARD static bool AreVulkanStructsValid(const mrhiDeviceDef* def)
{
    const mrhiDeviceVulkanAdopt* adopt =
        (const mrhiDeviceVulkanAdopt*)mrhiFindStruct(def->next, mrhi_structDeviceVulkanAdopt);
    const mrhiDeviceVulkanExtensions* extra = (const mrhiDeviceVulkanExtensions*)mrhiFindStruct(
        def->next, mrhi_structDeviceVulkanExtensions);
    return (adopt == nullptr || adopt->device != nullptr) &&
           (extra == nullptr || mrhiIsNameList(extra->extensions, extra->extensionsLength));
}

// Whether the def's budgets for the device's bookkeeping are usable.
MRHI_NODISCARD static bool AreBudgetsValid(const mrhiDeviceBudgets* budgets, bool fills)
{
    return budgets->notifications >= 2 && budgets->samplers != 0 && budgets->buffers != 0 &&
           budgets->textures != 0 && budgets->views != 0 && budgets->surfaces != 0 &&
           budgets->frameResources != 0 && budgets->framePasses != 0 &&
           budgets->framePasses <= (UINT32_MAX - MRHI_LIBRARY_PASSES) / (fills ? 2u : 1u) &&
           budgets->frameAccesses != 0 &&
           budgets->frameAccesses <= UINT32_MAX - budgets->frameResources &&
           budgets->frameBarriers != 0 &&
           budgets->frameBarriers <= UINT32_MAX - budgets->frameResources &&
           budgets->shaders != 0 && budgets->pipelines != 0 &&
           budgets->frameCommandBytes >= MRHI_CHUNK_BYTES && budgets->readbackBytes % 512 == 0;
}

// The check a device def fails first, or 0 when it is well formed.
static mrhiDiagnosticCode DeviceDefFault(const mrhiDeviceDef* def, mrhiResult chain)
{
    mrhiLimits floor = mrhiDefaultLimits();
    if (def->cookie != DEVICE_DEF_COOKIE || chain == mrhi_errorInvalid ||
        mrhiCheckLabel(def->label, def->labelLength) == mrhi_errorInvalid)
    {
        return mrhi_diagnosticDefHeader;
    }
    if (chain == mrhi_success && !AreVulkanStructsValid(def))
    {
        return mrhi_diagnosticChainedStruct;
    }
    if (!AreBudgetsValid(&def->budgets, def->fillTransients))
    {
        return mrhi_diagnosticDeviceBudgets;
    }
    if (!mrhiLimitsWithin(&floor, &def->limits) || !mrhiAlignmentsValid(&def->limits))
    {
        return mrhi_diagnosticLimitsFloor;
    }
    if (!mrhiIsAllocatorValid(&def->allocator))
    {
        return mrhi_diagnosticAllocator;
    }
    return def->pipelineCache == nullptr && def->pipelineCacheBytes > 0
               ? mrhi_diagnosticPipelineCacheBytes
               : 0;
}

const mrhiDriverAdapter* mrhiCheckDeviceDef(mrhiInstance* instance, const mrhiDeviceDef* def,
                                            mrhiResult* statusOut)
{
    size_t accepted = sizeof(s_deviceStructs) / sizeof(s_deviceStructs[0]) - 1;
    mrhiResult chain =
        mrhiCheckChain(def->next, s_deviceStructs, accepted, instance->limits.chainDepth);
    mrhiDiagnosticCode fault = DeviceDefFault(def, chain);
    if (fault != 0)
    {
        *statusOut = mrhiMisuse(instance, fault);
        return nullptr;
    }
    if (mrhiCheckLabel(def->label, def->labelLength) == mrhi_errorLimit)
    {
        *statusOut = mrhiOverLimit(instance, mrhi_diagnosticDefHeader);
        return nullptr;
    }
    const mrhiDriverAdapter* adapter = mrhiFindAdapter(instance, def->adapter);
    if (chain != mrhi_success)
    {
        *statusOut = chain;
    }
    else if (adapter == nullptr)
    {
        *statusOut = mrhi_errorStale;
    }
    else if (adapter->info.driver != mrhi_driverVulkan &&
             (mrhiFindStruct(def->next, mrhi_structDeviceVulkanAdopt) != nullptr ||
              mrhiFindStruct(def->next, mrhi_structDeviceVulkanExtensions) != nullptr))
    {
        *statusOut = mrhi_errorUnsupported;
    }
    else if (!mrhiFeaturesWithin(&def->features, &adapter->features) ||
             !mrhiLimitsWithin(&def->limits, &adapter->limits))
    {
        *statusOut = mrhi_errorUnsupported;
    }
    else if (!mrhiHasRoomForAnswer(instance))
    {
        *statusOut = mrhi_errorCapacity;
    }
    else
    {
        return adapter;
    }
    return nullptr;
}

// Where one table of the device's block starts: its pool's two arrays
// and its payload.
typedef struct TableParts
{
    size_t generations;
    size_t nextFree;
    size_t payload;
} TableParts;

static TableParts AddTable(mrhiLayout* layout, uint32_t count, size_t payloadSize,
                           size_t payloadAlignment)
{
    TableParts parts;
    parts.generations = mrhiLayoutAdd(layout, count, sizeof(uint32_t), alignof(uint32_t));
    parts.nextFree = mrhiLayoutAdd(layout, count, sizeof(uint32_t), alignof(uint32_t));
    parts.payload = mrhiLayoutAdd(layout, count, payloadSize, payloadAlignment);
    return parts;
}

// Starts a table's pool in the block and returns its payload.
static void* InitTable(unsigned char* block, TableParts parts, mrhiPool* pool, uint32_t count)
{
    mrhiPoolInit(pool, count, (uint32_t*)(block + parts.generations),
                 (uint32_t*)(block + parts.nextFree));
    return block + parts.payload;
}

// Where the tables of the device's objects sit in its block.
typedef struct ObjectParts
{
    TableParts samplers;
    TableParts buffers;
    TableParts textures;
    TableParts views;
    TableParts querySets;
    size_t marks;
    TableParts heaps;
    TableParts swapchains;
    TableParts shaders;
    TableParts pipelines;
    size_t builds;
    size_t vertex;
} ObjectParts;

static ObjectParts AddObjectParts(mrhiLayout* layout, const mrhiDeviceDef* def)
{
    const mrhiDeviceBudgets* limits = &def->budgets;
    ObjectParts parts;
    parts.samplers =
        AddTable(layout, limits->samplers, sizeof(mrhiSamplerSlot), alignof(mrhiSamplerSlot));
    parts.buffers =
        AddTable(layout, limits->buffers, sizeof(mrhiBufferSlot), alignof(mrhiBufferSlot));
    parts.textures =
        AddTable(layout, limits->textures, sizeof(mrhiTextureSlot), alignof(mrhiTextureSlot));
    parts.views = AddTable(layout, limits->views, sizeof(mrhiViewSlot), alignof(mrhiViewSlot));
    parts.querySets =
        AddTable(layout, limits->querySets, sizeof(mrhiQuerySetSlot), alignof(mrhiQuerySetSlot));
    parts.marks =
        mrhiLayoutAdd(layout, limits->queries, sizeof(_Atomic uint64_t), alignof(_Atomic uint64_t));
    parts.heaps = AddTable(layout, limits->heaps, sizeof(mrhiHeapSlot), alignof(mrhiHeapSlot));
    parts.swapchains =
        AddTable(layout, limits->surfaces, sizeof(mrhiSwapchainSlot), alignof(mrhiSwapchainSlot));
    parts.shaders =
        AddTable(layout, limits->shaders, sizeof(mrhiShaderSlot), alignof(mrhiShaderSlot));
    parts.pipelines =
        AddTable(layout, limits->pipelines, sizeof(mrhiPipelineSlot), alignof(mrhiPipelineSlot));
    parts.builds = mrhiLayoutAdd(layout, limits->pipelines, sizeof(_Atomic uint64_t),
                                 alignof(_Atomic uint64_t));
    parts.vertex =
        mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, limits->pipelines, def->limits.vertexBuffers),
                      sizeof(mrhiVertexFacts), alignof(mrhiVertexFacts));
    return parts;
}

// Starts the device's object tables in its block, zeroing the slots
// whose fields are read while free.
static void PlaceObjectParts(mrhiDevice* device, unsigned char* block, const ObjectParts* parts,
                             const mrhiDeviceBudgets* limits)
{
    device->samplerSlots = InitTable(block, parts->samplers, &device->samplers, limits->samplers);
    device->bufferSlots = InitTable(block, parts->buffers, &device->buffers, limits->buffers);
    device->textureSlots = InitTable(block, parts->textures, &device->textures, limits->textures);
    device->viewSlots = InitTable(block, parts->views, &device->views, limits->views);
    device->querySetSlots =
        InitTable(block, parts->querySets, &device->querySets, limits->querySets);
    for (uint32_t i = 0; i < limits->querySets; ++i)
    {
        device->querySetSlots[i] = (mrhiQuerySetSlot){0};
    }
    device->queryMarks = (_Atomic uint64_t*)(block + parts->marks);
    device->heapSlots = InitTable(block, parts->heaps, &device->heaps, limits->heaps);
    for (uint32_t i = 0; i < limits->heaps; ++i)
    {
        device->heapSlots[i] = (mrhiHeapSlot){0};
    }
    device->swapchainSlots =
        InitTable(block, parts->swapchains, &device->swapchains, limits->surfaces);
    device->shaderSlots = InitTable(block, parts->shaders, &device->shaders, limits->shaders);
    for (uint32_t i = 0; i < limits->shaders; ++i)
    {
        device->shaderSlots[i] = (mrhiShaderSlot){0};
    }
    device->pipelineSlots =
        InitTable(block, parts->pipelines, &device->pipelines, limits->pipelines);
    for (uint32_t i = 0; i < limits->pipelines; ++i)
    {
        device->pipelineSlots[i] = (mrhiPipelineSlot){0};
    }
    device->pipelineBuilds = (_Atomic uint64_t*)(block + parts->builds);
    for (uint32_t i = 0; i < limits->pipelines; ++i)
    {
        atomic_init(&device->pipelineBuilds[i], 0);
    }
    device->pipelineVertex = (mrhiVertexFacts*)(block + parts->vertex);
}

// Where a frame's tables sit in the device's block.
typedef struct FrameParts
{
    size_t resources;
    size_t passes;
    size_t uses;
    size_t usePlaces;
    size_t barriers;
    size_t scratch;
    size_t barrierLimit;
    size_t counts;
    size_t boxes;
    uint32_t boxLimit;
    size_t order;
    size_t vertices;
    size_t chunks;
    uint32_t chunkCount;
    size_t labels;
    size_t driverPasses;
    size_t driverResources;
    size_t driverAccesses;
    uint32_t programChunks;
} FrameParts;

// The most boxes the planner cuts one resource into: its uses (the
// frame's accesses and the library's clear) bound at most 2 c + 1 runs
// of its mips and of its layers, within the most mips and layers a
// texture of the device has, each of up to two planes.
static uint64_t BoxesOfOne(const mrhiDeviceDef* def)
{
    uint64_t runs = 2 * ((uint64_t)def->budgets.frameAccesses + 1) + 1;
    uint32_t widest = def->limits.textureDimension2d > def->limits.textureDimension3d
                          ? def->limits.textureDimension2d
                          : def->limits.textureDimension3d;
    uint64_t mips = 32 - (uint64_t)__builtin_clz(widest | 1u);
    uint64_t layers = def->limits.textureArrayLayers;
    return (runs < mips ? runs : mips) * (runs < layers ? runs : layers) * 2;
}

// The passes a frame holds: the program's, and the library's own.
static uint32_t PassesOf(const mrhiDeviceDef* def)
{
    return def->budgets.framePasses * (def->fillTransients ? 2u : 1u) + MRHI_LIBRARY_PASSES;
}

// Lays out the tables of the open frame, sized by the device's budgets.
static FrameParts AddFrameParts(mrhiLayout* layout, const mrhiDeviceDef* def)
{
    const mrhiDeviceBudgets* limits = &def->budgets;
    size_t passes = (size_t)PassesOf(def);
    // The library's use and clear of each fresh object a frame imports, or
    // its fill of each it declares, at most one a resource.
    size_t clears = limits->frameResources;
    // And a barrier each, for the first use after the clear.
    size_t barriers = (size_t)limits->frameBarriers + limits->frameResources;
    FrameParts parts = {
        // The map of a resource, and the next one built beside it, which
        // the device counts in 32 bits.
        .boxLimit = mrhiLayoutTimes32(layout, 2, BoxesOfOne(def)),
        .programChunks = limits->frameCommandBytes / MRHI_CHUNK_BYTES,
        .barrierLimit = barriers,
    };
    // Each pass that fills has a chunk of its own at least.
    uint32_t filling = def->fillTransients ? limits->framePasses : 0;
    parts.chunkCount = mrhiLayoutPlus32(
        layout,
        parts.programChunks + (uint32_t)((clears + MRHI_CHUNK_COMMANDS - 1) / MRHI_CHUNK_COMMANDS),
        filling < clears ? filling : (uint32_t)clears);
    parts.resources = mrhiLayoutAdd(layout, limits->frameResources, sizeof(mrhiFrameResource),
                                    alignof(mrhiFrameResource));
    parts.passes = mrhiLayoutAdd(layout, passes, sizeof(mrhiFramePass), alignof(mrhiFramePass));
    parts.uses = mrhiLayoutAdd(layout, limits->frameAccesses + clears, sizeof(mrhiFrameUse),
                               alignof(mrhiFrameUse));
    parts.usePlaces = mrhiLayoutAdd(layout, limits->frameAccesses + clears, sizeof(mrhiUsePlace),
                                    alignof(mrhiUsePlace));
    parts.barriers = mrhiLayoutAdd(layout, barriers, sizeof(mrhiBarrier), alignof(mrhiBarrier));
    // The compile sorts barriers here, and is done with them before a pass
    // records, which keeps the spans of its uses in the same bytes.
    size_t sorted = mrhiLayoutTimes(layout, barriers, sizeof(mrhiBarrier));
    size_t spans = mrhiLayoutTimes(layout, limits->frameAccesses + clears, sizeof(mrhiUseSpan));
    static_assert(alignof(mrhiUseSpan) <= alignof(mrhiBarrier), "a span lies where a barrier does");
    parts.scratch = mrhiLayoutAdd(layout, sorted > spans ? sorted : spans, 1, alignof(mrhiBarrier));
    parts.counts = mrhiLayoutAdd(layout, passes + 2, sizeof(uint32_t), alignof(uint32_t));
    parts.boxes = mrhiLayoutAdd(layout, parts.boxLimit, sizeof(mrhiBox), alignof(mrhiBox));
    parts.order =
        mrhiLayoutAdd(layout, limits->frameResources, sizeof(uint32_t), alignof(uint32_t));
    parts.vertices =
        mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, passes, def->limits.vertexBuffers),
                      sizeof(const mrhiCommand*), alignof(const mrhiCommand*));
    parts.chunks = mrhiLayoutAdd(layout, parts.chunkCount, sizeof(mrhiCommandChunk),
                                 alignof(mrhiCommandChunk));
    parts.labels = mrhiLayoutAdd(
        layout, MAUL_RHI_LABELS ? mrhiLayoutTimes(layout, passes, MRHI_MAX_LABEL_BYTES) : 0, 1, 1);
    parts.driverPasses =
        mrhiLayoutAdd(layout, passes, sizeof(mrhiDriverPass), alignof(mrhiDriverPass));
    parts.driverResources = mrhiLayoutAdd(layout, limits->frameResources,
                                          sizeof(mrhiDriverResource), alignof(mrhiDriverResource));
    parts.driverAccesses = mrhiLayoutAdd(layout, limits->frameAccesses + clears,
                                         sizeof(mrhiDriverAccess), alignof(mrhiDriverAccess));
    return parts;
}

// Points the device at its frame's tables in its block.
static void PlaceFrameParts(mrhiDevice* device, unsigned char* block, const FrameParts* parts)
{
    device->frameResources = (mrhiFrameResource*)(block + parts->resources);
    device->framePasses = (mrhiFramePass*)(block + parts->passes);
    device->frameUses = (mrhiFrameUse*)(block + parts->uses);
    device->frameUsePlaces = (mrhiUsePlace*)(block + parts->usePlaces);
    device->frameUseSpans = (mrhiUseSpan*)(block + parts->scratch);
    device->frameBarriers = (mrhiBarrier*)(block + parts->barriers);
    device->frameBarrierScratch = (mrhiBarrier*)(block + parts->scratch);
    device->frameBarrierLimit = (uint32_t)parts->barrierLimit;
    device->frameCounts = (uint32_t*)(block + parts->counts);
    device->frameBoxes = (mrhiBox*)(block + parts->boxes);
    device->frameBoxLimit = parts->boxLimit;
    device->frameOrder = (uint32_t*)(block + parts->order);
    device->frameVertices = (const mrhiCommand**)(block + parts->vertices);
    device->frameChunks = (mrhiCommandChunk*)(block + parts->chunks);
    device->frameChunkCount = parts->chunkCount;
    device->frameProgramChunks = parts->programChunks;
    device->frameLabels = (char*)(block + parts->labels);
    device->driverPasses = (mrhiDriverPass*)(block + parts->driverPasses);
    device->driverResources = (mrhiDriverResource*)(block + parts->driverResources);
    device->driverAccesses = (mrhiDriverAccess*)(block + parts->driverAccesses);
}

// The device's block: the struct, then its tables, sized by its limits.
static mrhiDevice* Allocate(const mrhiDeviceDef* def, bool mapsUploads)
{
    const mrhiDeviceBudgets* limits = &def->budgets;
    mrhiLayout layout = {.size = sizeof(mrhiDevice)};
    ObjectParts objects = AddObjectParts(&layout, def);
    size_t runningAt =
        mrhiLayoutAdd(&layout, def->limits.framesInFlight, sizeof(uint32_t), alignof(uint32_t));
    size_t regionsAt =
        mrhiLayoutAdd(&layout, def->limits.framesInFlight, sizeof(uint32_t), alignof(uint32_t));
    size_t serialsAt =
        mrhiLayoutAdd(&layout, def->limits.framesInFlight, sizeof(uint64_t), alignof(uint64_t));
    size_t readbacksAt =
        mrhiLayoutAdd(&layout, limits->readbacks, sizeof(mrhiReadback), alignof(mrhiReadback));
    size_t ringAt = mrhiLayoutAdd(&layout, limits->readbackBytes, 1, alignof(max_align_t));
    size_t timesAt = mrhiLayoutAdd(&layout, limits->presentTimings, sizeof(mrhiPresentTimeRecord),
                                   alignof(mrhiPresentTimeRecord));
    size_t firstsAt =
        mrhiLayoutAdd(&layout, def->limits.framesInFlight, sizeof(uint32_t), alignof(uint32_t));
    size_t countsInFlightAt =
        mrhiLayoutAdd(&layout, def->limits.framesInFlight, sizeof(uint32_t), alignof(uint32_t));
    size_t uploadsAt =
        mrhiLayoutAdd(&layout, def->limits.framesInFlight, sizeof(uint8_t*), alignof(uint8_t*));
    // Room for the uploads only where the driver has none.
    size_t stagingAt =
        mrhiLayoutAdd(&layout,
                      mrhiLayoutTimes(&layout, mapsUploads ? 0 : def->limits.framesInFlight,
                                      limits->frameUploadBytes),
                      1, alignof(max_align_t));
    FrameParts frame = AddFrameParts(&layout, def);
    size_t queueAt = mrhiLayoutAdd(&layout, limits->notifications, sizeof(mrhiDeviceNotification),
                                   alignof(mrhiDeviceNotification));
    size_t diagnosticsAt = mrhiLayoutAdd(&layout, limits->diagnostics, sizeof(mrhiDiagnostic),
                                         alignof(mrhiDiagnostic));
    unsigned char* block =
        layout.overflow ? nullptr : mrhiAllocate(&def->allocator, layout.size, alignof(mrhiDevice));
    if (block == nullptr)
    {
        return nullptr;
    }
    mrhiDevice* device = (mrhiDevice*)block;
    *device = (mrhiDevice){.bytes = layout.size};
    PlaceObjectParts(device, block, &objects, limits);
    device->running = (uint32_t*)(block + runningAt);
    device->runningRegions = (uint32_t*)(block + regionsAt);
    device->runningSerials = (uint64_t*)(block + serialsAt);
    device->uploadRegions = (uint8_t**)(block + uploadsAt);
    for (uint32_t i = 0; i < def->limits.framesInFlight; ++i)
    {
        device->uploadRegions[i] =
            mapsUploads ? nullptr : block + stagingAt + (size_t)i * limits->frameUploadBytes;
    }
    device->readbacks = (mrhiReadback*)(block + readbacksAt);
    device->readbackRing = block + ringAt;
    device->runningReadbackFirst = (uint32_t*)(block + firstsAt);
    device->runningReadbackCount = (uint32_t*)(block + countsInFlightAt);
    atomic_flag_clear(&device->readbackLock);
    for (uint32_t i = 0; i < limits->readbacks; ++i)
    {
        device->readbacks[i] = (mrhiReadback){0};
    }
    device->presentTimes = (mrhiPresentTimeRecord*)(block + timesAt);
    for (uint32_t i = 0; i < limits->presentTimings; ++i)
    {
        device->presentTimes[i] = (mrhiPresentTimeRecord){0};
    }
    device->queue = (mrhiDeviceNotification*)(block + queueAt);
    mrhiInitDiagnostics(&device->diagnostics, (mrhiDiagnostic*)(block + diagnosticsAt),
                        limits->diagnostics);
    PlaceFrameParts(device, block, &frame);
    return device;
}

// Takes the driver's memory for the frames' uploads: success, or
// mrhi_errorPlatform where it said it had some and gives none.
static mrhiResult TakeUploadRegions(mrhiDevice* device)
{
    bool given = device->driver.vtable->uploadRegion != nullptr;
    for (uint32_t i = 0; given && i < device->limits.framesInFlight; ++i)
    {
        device->uploadRegions[i] = device->driver.vtable->uploadRegion(device->driver.self, i);
        given = device->uploadRegions[i] != nullptr;
    }
    return given ? mrhi_success : mrhi_errorPlatform;
}

// Opens the device's driver on the adapter, the instance busy while the
// driver allocates: success, or the driver's refusal with nothing of it
// left.
static mrhiResult OpenDriver(mrhiInstance* instance, const mrhiDriverAdapter* adapter,
                             const mrhiDeviceDef* def, mrhiDevice* device)
{
    // An adapter was found, so the instance has a driver.
    MRHI_ASSERT(instance->driver.vtable != nullptr);
    mrhiDeviceDef driverDef = *def;
    driverDef.allocator = device->allocator;
    mrhiDropLabel(&driverDef.label, &driverDef.labelLength);
    // A frame holds the library's passes and their barriers beside the
    // program's.
    driverDef.budgets.framePasses = PassesOf(def);
    driverDef.budgets.frameBarriers += def->budgets.frameResources;
    instance->allocatorGuard.busy = true;
    mrhiResult status =
        instance->driver.vtable->createDevice(instance->driver.self, adapter->handle, &driverDef,
                                              device->request, &device->driver, &instance->refusal);
    instance->allocatorGuard.busy = false;
    if (status == mrhi_success)
    {
        // The handshake; destroy comes first in every version.
        status = mrhiCheckDeviceVtable(device->driver.vtable);
        if (status == mrhi_success && adapter->mapsUploads && def->budgets.frameUploadBytes > 0)
        {
            status = TakeUploadRegions(device);
        }
        if (status != mrhi_success && device->driver.vtable != nullptr &&
            device->driver.vtable->destroy != nullptr)
        {
            device->driver.vtable->destroy(device->driver.self);
        }
    }
    return status;
}

// Keeps what a device was refused with, and returns it. A part the contract
// does not list says nothing.
static mrhiResult Refused(mrhiInstance* instance, mrhiResult status)
{
    if ((uint32_t)instance->refusal.part > mrhi_refusedHostMemory)
    {
        instance->refusal.part = mrhi_refusedNone;
    }
    instance->refusal.result = status;
    return status;
}

mrhiResult mrhiCreateDevice(mrhiInstance* instance, const mrhiDeviceDef* def,
                            mrhiDevice** deviceOut, mrhiRequestId* requestOut)
{
    if (deviceOut != nullptr)
    {
        *deviceOut = nullptr;
    }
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
    if (deviceOut == nullptr || requestOut == nullptr || def == nullptr)
    {
        return mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    const mrhiDriverAdapter* adapter = mrhiCheckDeviceDef(instance, def, &status);
    if (adapter == nullptr)
    {
        return status;
    }
    instance->refusal = (mrhiDeviceRefusal){0};
    instance->lastDevice = 0;
    // The def's allocator serves the instance until the device holds it.
    instance->allocatorGuard.busy = true;
    mrhiDevice* device = Allocate(def, adapter->mapsUploads);
    instance->allocatorGuard.busy = false;
    if (device == nullptr)
    {
        mrhiRefusePart(&instance->refusal, mrhi_refusedHostMemory, 0, 0);
        return Refused(instance, mrhi_errorCapacity);
    }
    device->instance = instance;
    device->adapter = adapter->handle;
    device->adapterInfo = adapter->info;
    device->allocatorGuard.program = def->allocator;
    device->allocator = mrhiGuardedAllocator(&device->allocatorGuard);
    device->features = def->features;
    device->limits = def->limits;
    device->adapterLimits = adapter->limits;
    device->budgets = def->budgets;
    device->fillTransients = def->fillTransients;
    device->state = mrhi_deviceOpening;
    // Taken once the driver opens, so a refused device takes no id.
    device->request = mrhiPeekRequest(instance);
    for (uint32_t i = 0; i < MRHI_KNOWN_FORMATS; ++i)
    {
        mrhiFormat format = mrhiKnownFormats[i];
        device->formatCaps[i] = mrhiFormatFamilyGranted(format, &def->features)
                                    ? mrhiAdapterFormatCaps(instance, adapter, format)
                                    : (mrhiFormatCaps){0};
    }
    status = OpenDriver(instance, adapter, def, device);
    if (status != mrhi_success)
    {
        mrhiAllocator program = device->allocatorGuard.program;
        mrhiRelease(&program, device, device->bytes, alignof(mrhiDevice));
        return Refused(instance, status);
    }
    instance->refusal = (mrhiDeviceRefusal){0};
    [[maybe_unused]] uint32_t request = mrhiNextRequest(instance);
    MRHI_ASSERT(request == device->request);
    instance->lastDevice = device->request;
    device->cacheOutcome =
        mrhiImportPipelineCache(device, def->pipelineCache, def->pipelineCacheBytes);
    ++instance->deviceCount;
    mrhiAddPending(instance, (mrhiPending){
                                 .request = device->request,
                                 .kind = mrhiPendingDevice,
                                 .device = device,
                             });
    *deviceOut = device;
    *requestOut = (mrhiRequestId){device->request, 1};
    return mrhi_success;
}

mrhiResult mrhiFinishOpening(mrhiDevice* device, mrhiResult outcome)
{
    device->state = outcome == mrhi_success ? mrhi_deviceReady : mrhi_deviceFailed;
    // One made after it has a refusal of its own to tell, and one that the
    // program destroyed was refused by nobody.
    if (outcome != mrhi_success && outcome != mrhi_errorStale &&
        device->request == device->instance->lastDevice)
    {
        device->instance->refusal =
            (mrhiDeviceRefusal){.result = outcome, .part = mrhi_refusedOpen};
    }
    return outcome;
}

mrhiResult mrhiInstance_GetDeviceRefusal(mrhiInstance* instance, mrhiDeviceRefusal* refusalOut)
{
    mrhiClearOutput(refusalOut, sizeof(*refusalOut));
    if (instance == nullptr || refusalOut == nullptr)
    {
        return instance == nullptr ? mrhi_errorInvalid
                                   : mrhiMisuse(instance, mrhi_diagnosticNullArgument);
    }
    mrhiOutDeviceRefusal(refusalOut, &instance->refusal);
    return mrhi_success;
}

void mrhiDestroyDevice(mrhiDevice* device)
{
    if (device == nullptr)
    {
        return;
    }
    mrhiInstance* instance = device->instance;
    if (device->allocatorGuard.busy || instance->allocatorGuard.busy)
    {
        mrhiDeviceBusy(device);
        return;
    }
    if (mrhiIsBuilding(device))
    {
        (void)mrhiDeviceMisuse(device, mrhi_diagnosticPipelineBuild);
        return;
    }
    // The device's answer, configurations and count are the instance's,
    // so the instance is held until the device is out of it.
    instance->allocatorGuard.busy = true;
    if (device->state == mrhi_deviceOpening)
    {
        mrhiAnswerNow(instance, device->request, mrhi_errorStale);
    }
    if (device->driver.vtable != nullptr)
    {
        // An open frame is dropped with the device: its images go back.
        if (device->frameOpen)
        {
            mrhiReleaseImages(device);
        }
        mrhiEndConfigurations(device);
        mrhiDestroyHeaps(device);
        mrhiDestroyObjects(device);
        mrhiDestroyPipelines(device);
        mrhiDestroyShaders(device);
        device->driver.vtable->destroy(device->driver.self);
    }
    --instance->deviceCount;
    instance->allocatorGuard.busy = false;
    // The block holds the guard, so it goes back past it.
    mrhiAllocator allocator = device->allocatorGuard.program;
    mrhiRelease(&allocator, device, device->bytes, alignof(mrhiDevice));
}

mrhiDeviceState mrhiDevice_GetState(mrhiDevice* device)
{
    return device == nullptr ? mrhi_deviceFailed : device->state;
}

mrhiResult mrhiDeviceMisuse(mrhiDevice* device, mrhiDiagnosticCode code)
{
    atomic_fetch_add_explicit(&device->misuse, 1, memory_order_relaxed);
    mrhiRecordDiagnostic(&device->diagnostics, code);
    return mrhi_errorInvalid;
}

mrhiResult mrhiDeviceBusy(mrhiDevice* device)
{
    mrhiDeviceMisuse(device, mrhi_diagnosticAllocatorCall);
    return mrhi_errorBusy;
}

mrhiResult mrhiDeviceOverLimit(mrhiDevice* device, mrhiDiagnosticCode code)
{
    mrhiDeviceMisuse(device, code);
    return mrhi_errorLimit;
}

mrhiResult mrhiDeviceBadData(mrhiDevice* device, mrhiDiagnosticCode code)
{
    mrhiRecordDiagnostic(&device->diagnostics, code);
    return mrhi_errorFormat;
}

mrhiResult mrhiDeviceFull(mrhiDevice* device, mrhiDiagnosticCode code)
{
    mrhiRecordDiagnostic(&device->diagnostics, code);
    return mrhi_errorCapacity;
}

// Records a refusal at the limit at field, and returns it.
static mrhiResult Refuse(mrhiDevice* device, mrhiResult status, size_t field)
{
    mrhiDiagnosticCode code = mrhiLimitDiagnostic(field);
    MRHI_ASSERT(code != 0);
    mrhiRecordDiagnostic(&device->diagnostics, code);
    return status;
}

mrhiResult mrhiDeviceLimit(mrhiDevice* device, uint64_t value, uint64_t granted, uint64_t adapter,
                           size_t field)
{
    MRHI_ASSERT(granted <= adapter);
    if (value <= granted)
    {
        return mrhi_success;
    }
    return Refuse(device, value <= adapter ? mrhi_errorCapacity : mrhi_errorUnsupported, field);
}

mrhiResult mrhiDeviceAlignment(mrhiDevice* device, uint64_t offset, uint64_t granted,
                               uint64_t adapter, size_t field)
{
    MRHI_ASSERT(adapter != 0 && granted % adapter == 0);
    if (offset % granted == 0)
    {
        return mrhi_success;
    }
    return Refuse(device, offset % adapter == 0 ? mrhi_errorCapacity : mrhi_errorUnsupported,
                  field);
}

mrhiResult mrhiDevicePastLimit(mrhiDevice* device, size_t devicePast, size_t adapterPast)
{
    if (devicePast == MRHI_WITHIN_LIMITS)
    {
        MRHI_ASSERT(adapterPast == MRHI_WITHIN_LIMITS);
        return mrhi_success;
    }
    if (adapterPast == MRHI_WITHIN_LIMITS)
    {
        return Refuse(device, mrhi_errorCapacity, devicePast);
    }
    return Refuse(device, mrhi_errorUnsupported, adapterPast);
}

uint32_t mrhiPeekDeviceRequest(const mrhiDevice* device)
{
    uint32_t next = device->lastRequest + 1;
    return next == 0 ? 1 : next;
}

uint32_t mrhiTakeDeviceRequest(mrhiDevice* device)
{
    device->requestsWrapped = device->requestsWrapped || device->lastRequest == UINT32_MAX;
    device->lastRequest = mrhiPeekDeviceRequest(device);
    return device->lastRequest;
}

mrhiResult mrhiDeviceUsable(const mrhiDevice* device)
{
    if (device->state == mrhi_deviceLost)
    {
        return mrhi_errorDeviceLost;
    }
    return device->state == mrhi_deviceReady ? mrhi_success : mrhi_errorState;
}

mrhiResult mrhiDevice_GetFeatures(mrhiDevice* device, mrhiFeatures* featuresOut)
{
    mrhiClearOutput(featuresOut, sizeof(*featuresOut));
    if (device == nullptr || featuresOut == nullptr)
    {
        return device == nullptr ? mrhi_errorInvalid
                                 : mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiOutFeatures(featuresOut, &device->features);
    return mrhi_success;
}

mrhiResult mrhiDevice_GetLimits(mrhiDevice* device, mrhiLimits* limitsOut)
{
    mrhiClearOutput(limitsOut, sizeof(*limitsOut));
    if (device == nullptr || limitsOut == nullptr)
    {
        return device == nullptr ? mrhi_errorInvalid
                                 : mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiOutLimits(limitsOut, &device->limits);
    return mrhi_success;
}

mrhiResult mrhiDevice_GetBudgets(mrhiDevice* device, mrhiDeviceBudgets* budgetsOut)
{
    mrhiClearOutput(budgetsOut, sizeof(*budgetsOut));
    if (device == nullptr || budgetsOut == nullptr)
    {
        return device == nullptr ? mrhi_errorInvalid
                                 : mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiOutDeviceBudgets(budgetsOut, &device->budgets);
    return mrhi_success;
}

mrhiResult mrhiDevice_GetTimestampPeriod(mrhiDevice* device, double* periodOut)
{
    mrhiClearOutput(periodOut, sizeof(*periodOut));
    if (device == nullptr || periodOut == nullptr)
    {
        return device == nullptr ? mrhi_errorInvalid
                                 : mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhiDeviceUsable(device);
    if (status != mrhi_success)
    {
        return status;
    }
    if (!device->features.timestampQuery)
    {
        return mrhi_errorUnsupported;
    }
    *periodOut = device->driver.vtable->timestampPeriod(device->driver.self);
    return mrhi_success;
}

mrhiResult mrhiDevice_GetLossReport(mrhiDevice* device, mrhiDeviceLossReport* reportOut)
{
    mrhiClearOutput(reportOut, sizeof(*reportOut));
    if (device == nullptr || reportOut == nullptr)
    {
        return device == nullptr ? mrhi_errorInvalid
                                 : mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    if (device->state != mrhi_deviceLost)
    {
        return mrhi_errorState;
    }
    mrhiOutDeviceLossReport(reportOut, &device->lossReport);
    return mrhi_success;
}

uint64_t mrhiDevice_GetMisuse(mrhiDevice* device)
{
    return device == nullptr ? 0 : atomic_load_explicit(&device->misuse, memory_order_relaxed);
}

mrhiResult mrhiDevice_TakeDiagnostic(mrhiDevice* device, mrhiDiagnostic* diagnosticOut)
{
    // Refused as busy, it leaves the record: the call the allocator runs
    // in may be filling it.
    if (device != nullptr && device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    mrhiClearOutput(diagnosticOut, sizeof(*diagnosticOut));
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (diagnosticOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    return mrhiTakeDiagnostic(&device->diagnostics, diagnosticOut);
}

mrhiResult mrhiCheckObjectDef(mrhiDevice* device, mrhiDefHead head, uint32_t expected)
{
    return mrhiCheckObjectDefWith(device, head, expected, nullptr, 0);
}

mrhiResult mrhiCheckObjectDefWith(mrhiDevice* device, mrhiDefHead head, uint32_t expected,
                                  const mrhiStructType* known, size_t knownCount)
{
    mrhiResult chain =
        mrhiCheckChain(head.next, known, knownCount, device->instance->limits.chainDepth);
    mrhiResult label = mrhiCheckLabel(head.label, head.labelLength);
    if (head.cookie != expected || chain == mrhi_errorInvalid || label == mrhi_errorInvalid)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticDefHeader);
    }
    return label == mrhi_errorLimit ? mrhiDeviceOverLimit(device, mrhi_diagnosticDefHeader) : chain;
}

mrhiResult mrhiDevice_PrepareIndirect(mrhiDevice* device, bool dispatches, bool draws)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    mrhiResult status = mrhiDeviceUsable(device);
    if (status != mrhi_success)
    {
        return status;
    }
    return mrhiDriverStatus(
        device, device->driver.vtable->prepareIndirect(device->driver.self, dispatches, draws));
}
