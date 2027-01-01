// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's devices: a retained Metal device and its command
// queue, released when the device is destroyed, the lanes beside it
// (metal_lanes.m), its objects (metal_resource.m), shaders and pipelines
// (metal_pipeline.m) and frames (metal_frame.m). A destroyed object or
// pipeline may still be named by the next frame submitted, so it waits
// until that frame is committed, whose command buffers then hold what it
// uses; surfaces are
// layers (metal_surface.m). A heap is a buffer whose entries the device
// writes in place (metal_resource.h). A frame may read a sealed object
// through a heap without naming it, so nothing holds that object for the
// frame: a destroyed object also waits for every frame submitted before
// it to finish, and an object a heap entry names is kept resident in the
// device's residency set, which every lane's queue carries, until it is
// released.

#include "metal_device.h"

#include "allocator.h"
#include "driver_untimed.h"
#include "invariant.h"
#include "metal_frame.h"
#include "metal_lanes.h"
#include "metal_pipeline.h"
#include "metal_resource.h"
#include "metal_shared.h"
#include "metal_surface.h"
#include "metal_uses.h"

#include <stdalign.h>
#include <string.h>

// The alignment of the heap's resource entries in its buffer: 256 bytes,
// which any buffer argument's offset takes.
#define METAL_OFFSET_ALIGNMENT 256

// The kinds of object a device holds, each counted against its budget
// from its making until its release.
typedef enum Kind
{
    KIND_SAMPLER,
    KIND_BUFFER,
    KIND_TEXTURE,
    KIND_VIEW,
    KIND_QUERY_SET,
    KIND_PIPELINE,
    KIND_HEAP,
    KIND_COUNT,
} Kind;

// A destroyed object or pipeline waiting for the next frame's commit and
// for the frames submitted before it, the first `submitted` frames, to
// finish.
typedef struct Retiree
{
    uint64_t handle;
    uint64_t submitted;
    Kind kind;
} Retiree;

typedef struct MetalDevice
{
    mrhiAllocator allocator;
    size_t bytes;
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    mrhiMetalPipelines pipelines;
    mrhiMetalFrames frames;
    Retiree* retirees;
    uint32_t retireeCount;
    uint32_t retireeLimit;
    // The objects of each kind made and not yet released, retirees among
    // them, and each kind's budget. A handle is the object itself, so
    // nothing else bounds them: past its budget a kind is refused for
    // capacity until a retiree is released, as the other drivers refuse
    // once their slots are taken.
    uint32_t held[KIND_COUNT];
    uint32_t budgets[KIND_COUNT];
    // The residency set of the objects heap entries name (an
    // id<MTLResidencySet>, nil without heaps), and whether it changed
    // since its last commit.
    id resident;
    bool residentChanged;
    // The CPU and GPU timestamps sampled as the device opened, and the
    // nanoseconds per GPU tick worked out from them at the first ask (0
    // until then).
    MTLTimestamp cpuAt;
    MTLTimestamp gpuAt;
    double period;
} MetalDevice;

static void Retire(MetalDevice* device, uint64_t handle, Kind kind)
{
    // One entry per object the device holds at most.
    MRHI_ASSERT(device->retireeCount < device->retireeLimit);
    device->retirees[device->retireeCount++] =
        (Retiree){.handle = handle, .submitted = device->frames.submitted, .kind = kind};
}

// Whether a kind is within its budget, so that one more may be made.
static bool HasRoom(const MetalDevice* device, Kind kind)
{
    return device->held[kind] < device->budgets[kind];
}

// Counts an object made, on success.
static mrhiResult Held(MetalDevice* device, Kind kind, mrhiResult status)
{
    device->held[kind] += status == mrhi_success ? 1 : 0;
    return status;
}

// Releases an object, out of the residency set first.
static void ReleaseObject(MetalDevice* device, uint64_t handle)
{
    if (device->resident != nil)
    {
        if (@available(macOS 15.0, iOS 18.0, *))
        {
            id object = mrhiMetalObject(handle);
            if ([object conformsToProtocol:@protocol(MTLAllocation)])
            {
                [(id<MTLResidencySet>)device->resident removeAllocation:object];
                device->residentChanged = true;
            }
        }
    }
    mrhiMetalRelease(handle);
}

// Releases the retirees whose wait is over, or every one when all is
// set.
static void ReleaseRetirees(MetalDevice* device, bool all)
{
    uint32_t kept = 0;
    for (uint32_t i = 0; i < device->retireeCount; ++i)
    {
        Retiree retiree = device->retirees[i];
        bool over = device->frames.submitted > retiree.submitted &&
                    device->frames.reported >= retiree.submitted;
        if (!all && !over)
        {
            device->retirees[kept++] = retiree;
            continue;
        }
        MRHI_ASSERT(device->held[retiree.kind] > 0);
        --device->held[retiree.kind];
        if (retiree.kind == KIND_PIPELINE)
        {
            mrhiMetalReleasePipeline(&device->pipelines, retiree.handle);
        }
        else
        {
            ReleaseObject(device, retiree.handle);
        }
    }
    device->retireeCount = kept;
}

// Keeps the texture or buffer a heap entry names resident: a view's
// texture, whose memory it shares.
static void KeepResident(MetalDevice* device, uint64_t handle)
{
    if (@available(macOS 15.0, iOS 18.0, *))
    {
        id object = mrhiMetalObject(handle);
        if ([object conformsToProtocol:@protocol(MTLTexture)] &&
            ((id<MTLTexture>)object).parentTexture != nil)
        {
            object = ((id<MTLTexture>)object).parentTexture;
        }
        [(id<MTLResidencySet>)device->resident addAllocation:object];
        device->residentChanged = true;
    }
}

// Makes the residency set and hands it to every lane's queue: false when
// Metal makes none.
static bool OpenResidency(MetalDevice* device)
{
    if (@available(macOS 15.0, iOS 18.0, *))
    {
        @autoreleasepool
        {
            MTLResidencySetDescriptor* descriptor =
                [[[MTLResidencySetDescriptor alloc] init] autorelease];
            descriptor.label = @"heap entries";
            NSError* error = nil;
            id<MTLResidencySet> set = [device->device newResidencySetWithDescriptor:descriptor
                                                                              error:&error];
            if (set == nil)
            {
                return false;
            }
            device->resident = set;
            for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
            {
                [device->frames.lanes.queues[lane] addResidencySet:set];
            }
        }
        return true;
    }
    // Heaps are granted only where residency sets exist.
    MRHI_ASSERT(false);
    return false;
}

static void Destroy(void* self)
{
    MetalDevice* device = self;
    mrhiMetalCloseFrames(&device->frames);
    ReleaseRetirees(device, true);
    if (device->resident != nil)
    {
        if (@available(macOS 15.0, iOS 18.0, *))
        {
            for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
            {
                [device->frames.lanes.queues[lane] removeResidencySet:device->resident];
            }
        }
        [device->resident release];
    }
    mrhiMetalCloseLanes(&device->frames.lanes);
    [device->queue release];
    [device->device release];
    mrhiAllocator allocator = device->allocator;
    mrhiRelease(&allocator, device, device->bytes, alignof(MetalDevice));
}

static mrhiResult CreateSampler(void* self, const mrhiSamplerDef* def, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_SAMPLER)
               ? Held(device, KIND_SAMPLER, mrhiMetalCreateSampler(device->device, def, handleOut))
               : mrhi_errorCapacity;
}

static mrhiResult CreateBuffer(void* self, const mrhiBufferDef* def, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_BUFFER)
               ? Held(device, KIND_BUFFER, mrhiMetalCreateBuffer(device->device, def, handleOut))
               : mrhi_errorCapacity;
}

static mrhiResult CreateTexture(void* self, const mrhiTextureDef* def, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    if (!HasRoom(device, KIND_TEXTURE))
    {
        return mrhi_errorCapacity;
    }
    return Held(device, KIND_TEXTURE,
                (def->usage & mrhi_textureShared) != 0
                    ? mrhiMetalMakeShared(device->device, def, handleOut)
                    : mrhiMetalCreateTexture(device->device, def, handleOut));
}

static mrhiResult CreateView(void* self, uint64_t texture, const mrhiViewDef* def,
                             uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_VIEW)
               ? Held(device, KIND_VIEW, mrhiMetalCreateView(texture, def, handleOut))
               : mrhi_errorCapacity;
}

static mrhiResult CreateQuerySet(void* self, const mrhiQuerySetDef* def, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_QUERY_SET)
               ? Held(device, KIND_QUERY_SET,
                      mrhiMetalCreateQuerySet(device->device, def, handleOut))
               : mrhi_errorCapacity;
}

static void DestroySampler(void* self, uint64_t handle)
{
    Retire(self, handle, KIND_SAMPLER);
}

static void DestroyBuffer(void* self, uint64_t handle)
{
    Retire(self, handle, KIND_BUFFER);
}

static void DestroyTexture(void* self, uint64_t handle)
{
    Retire(self, handle, KIND_TEXTURE);
}

static void DestroyView(void* self, uint64_t handle)
{
    Retire(self, handle, KIND_VIEW);
}

static void DestroyQuerySet(void* self, uint64_t handle)
{
    Retire(self, handle, KIND_QUERY_SET);
}

static mrhiResult ConfigureSurface(void* self, uint64_t surface, const mrhiSurfaceConfig* config,
                                   uint64_t oldSwapchain, uint64_t* swapchainOut)
{
    const MetalDevice* device = self;
    return mrhiMetalConfigure(&device->allocator, device->device, surface, config, oldSwapchain,
                              swapchainOut);
}

static void UnconfigureSurface(void* self, uint64_t swapchain)
{
    const MetalDevice* device = self;
    mrhiMetalUnconfigure(&device->allocator, swapchain);
}

static mrhiResult CreateShader(void* self, const mrhiShaderDef* def, const mrhiContainer* container,
                               uint64_t* handleOut)
{
    const MetalDevice* device = self;
    return mrhiMetalCreateShader(&device->pipelines, def, container, handleOut);
}

static void DestroyShader(void* self, uint64_t handle)
{
    const MetalDevice* device = self;
    mrhiMetalDestroyShader(&device->pipelines, handle);
}

static mrhiResult CreateComputePipeline(void* self, const mrhiDriverComputePipeline* pipeline,
                                        uint64_t tag, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_PIPELINE)
               ? Held(device, KIND_PIPELINE,
                      mrhiMetalCreateCompute(&device->pipelines, pipeline, tag, handleOut))
               : mrhi_errorCapacity;
}

static mrhiResult CreateGraphicsPipeline(void* self, const mrhiDriverGraphicsPipeline* pipeline,
                                         uint64_t tag, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_PIPELINE)
               ? Held(device, KIND_PIPELINE,
                      mrhiMetalCreateGraphics(&device->pipelines, pipeline, tag, handleOut))
               : mrhi_errorCapacity;
}

static mrhiResult BuildPipeline(void* self, uint64_t handle,
                                const mrhiDriverComputePipeline* compute,
                                const mrhiDriverGraphicsPipeline* graphics)
{
    const MetalDevice* device = self;
    return mrhiMetalBuild(&device->pipelines, handle, compute, graphics);
}

static void DestroyPipeline(void* self, uint64_t handle)
{
    MetalDevice* device = self;
    mrhiMetalForgetPipeline(&device->pipelines, handle);
    Retire(device, handle, KIND_PIPELINE);
}

// What the failed command buffer's error says.
static void LossReport(void* self, mrhiDeviceLossReport* reportOut)
{
    const MetalDevice* device = self;
    *reportOut = (mrhiDeviceLossReport){
        .reason = device->frames.reason,
        .messageLength = device->frames.messageLength,
    };
    memcpy(reportOut->message, device->frames.message, device->frames.messageLength);
}

static mrhiResult AcquireImage(void* self, uint64_t swapchain, uint64_t* imageOut)
{
    (void)self;
    return mrhiMetalAcquire(swapchain, imageOut);
}

static void ReleaseImage(void* self, uint64_t swapchain, uint64_t image)
{
    (void)self;
    (void)swapchain;
    mrhiMetalReleaseImage(image);
}

static mrhiResult ExportTexture(void* self, uint64_t texture, mrhiSharedTexture* sharedOut)
{
    const MetalDevice* device = self;
    return mrhiMetalExportShared(device->device, texture, sharedOut);
}

static mrhiResult ImportTexture(void* self, const mrhiSharedTexture* shared,
                                const mrhiTextureDef* def, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_TEXTURE)
               ? Held(device, KIND_TEXTURE,
                      mrhiMetalImportShared(device->device, shared, def, handleOut))
               : mrhi_errorCapacity;
}

MRHI_NODISCARD static bool SharedReady(void* self, uint64_t texture, uint64_t value)
{
    (void)self;
    return mrhiMetalSharedReady(texture, value);
}

// The CPU's nanoseconds over the GPU's ticks since the device opened,
// from sampleTimestamps, kept from the first ask. Apple's GPUs count
// nanoseconds of the CPU's clock, which makes it 1; a span too short to
// tell is taken as that.
static double TimestampPeriod(void* self)
{
    MetalDevice* device = self;
    if (device->period == 0.0)
    {
        MTLTimestamp cpu = 0;
        MTLTimestamp gpu = 0;
        [device->device sampleTimestamps:&cpu gpuTimestamp:&gpu];
        bool told = gpu > device->gpuAt && cpu > device->cpuAt;
        device->period = told ? (double)(cpu - device->cpuAt) / (double)(gpu - device->gpuAt) : 1.0;
    }
    return device->period;
}

// Metal keeps its own cache of compiled functions: the driver's is
// empty, so it takes an empty one and declines any other.
static bool ImportPipelineCache(void* self, const void* bytes, size_t size)
{
    (void)self;
    (void)bytes;
    return size == 0;
}

static size_t ExportPipelineCache(void* self, void* bytes, size_t capacity)
{
    (void)self;
    (void)bytes;
    (void)capacity;
    return 0;
}

static void TextureMemory(const void* self, const mrhiTextureDef* def, uint64_t* bytesOut,
                          uint64_t* alignmentOut)
{
    const MetalDevice* device = self;
    mrhiMetalTextureMemory(device->device, def, bytesOut, alignmentOut);
}

static void BufferMemory(const void* self, const mrhiBufferDef* def, uint64_t* bytesOut,
                         uint64_t* alignmentOut)
{
    const MetalDevice* device = self;
    mrhiMetalBufferMemory(device->device, def, bytesOut, alignmentOut);
}

static uint8_t* UploadRegion(void* self, uint32_t region)
{
    const MetalDevice* device = self;
    MRHI_ASSERT(region < device->frames.uploadRegions);
    return device->frames.slots[region].staging.contents;
}

// Metal places each resource itself, so there is nothing to make ahead.
static mrhiResult ReserveMemory(void* self, uint64_t bufferBytes, uint64_t textureBytes)
{
    (void)self;
    (void)bufferBytes;
    (void)textureBytes;
    return mrhi_success;
}

// The kernel that guards dispatches was made with the device, and draws need
// none.
static mrhiResult PrepareIndirect(void* self, bool dispatches, bool draws)
{
    (void)self;
    (void)dispatches;
    (void)draws;
    return mrhi_success;
}

static void DeviceMemory(void* self, mrhiDeviceMemory* memoryOut)
{
    const MetalDevice* device = self;
    if (@available(macOS 10.12, iOS 16.0, *))
    {
        memoryOut->budgetBytes = device->device.recommendedMaxWorkingSetSize;
    }
    memoryOut->usedBytes = device->device.currentAllocatedSize;
}

static mrhiResult SubmitFrame(void* self, const mrhiDriverFrame* frame, uint64_t tag,
                              mrhiDiagnosticCode* budgetOut)
{
    MetalDevice* device = self;
    if (device->residentChanged)
    {
        if (@available(macOS 15.0, iOS 18.0, *))
        {
            [(id<MTLResidencySet>)device->resident commit];
        }
        device->residentChanged = false;
    }
    mrhiResult status = mrhiMetalSubmitFrame(&device->frames, frame, tag);
    // Metal runs out only of the memory a frame's buffers and transients
    // take.
    if (status == mrhi_errorMemory)
    {
        *budgetOut = mrhi_diagnosticSubmitMemory;
    }
    if (status == mrhi_success)
    {
        ReleaseRetirees(device, false);
    }
    return status;
}

static size_t Poll(void* self, mrhiDriverEvent* events, size_t capacity)
{
    MetalDevice* device = self;
    size_t moved = mrhiMetalPollPipelines(&device->pipelines, events, capacity);
    moved += mrhiMetalPollFrames(&device->frames, events + moved, capacity - moved);
    ReleaseRetirees(device, false);
    return moved;
}

static bool WaitFrame(void* self, uint64_t tag, uint64_t timeoutNs)
{
    MetalDevice* device = self;
    return mrhiMetalWaitFrame(&device->frames, tag, timeoutNs);
}

static mrhiResult CreateHeap(void* self, const mrhiHeapDef* def, uint64_t* handleOut)
{
    MetalDevice* device = self;
    *handleOut = 0;
    return HasRoom(device, KIND_HEAP)
               ? Held(device, KIND_HEAP,
                      mrhiMetalCreateHeap(device->device, device->frames.heapResourcesAt,
                                          def->entries, def->label, def->labelLength, handleOut))
               : mrhi_errorCapacity;
}

static void DestroyHeap(void* self, uint64_t handle)
{
    Retire(self, handle, KIND_HEAP);
}

static void WriteHeapEntry(void* self, uint64_t heap, uint32_t index,
                           const mrhiDriverHeapEntry* entry)
{
    MetalDevice* device = self;
    mrhiMetalWriteHeapEntry(heap, device->frames.heapResourcesAt, index, entry);
    KeepResident(device, entry->handle);
}

static void WriteHeapSampler(void* self, uint64_t heap, uint32_t index, uint64_t sampler)
{
    (void)self;
    mrhiMetalWriteHeapSampler(heap, index, sampler);
}

static const mrhiDeviceDriverVtable s_vtable = {
    .spiVersion = MRHI_SPI_VERSION,
    .size = sizeof(mrhiDeviceDriverVtable),
    .destroy = Destroy,
    .createSampler = CreateSampler,
    .destroySampler = DestroySampler,
    .createBuffer = CreateBuffer,
    .destroyBuffer = DestroyBuffer,
    .createTexture = CreateTexture,
    .destroyTexture = DestroyTexture,
    .createView = CreateView,
    .destroyView = DestroyView,
    .configureSurface = ConfigureSurface,
    .unconfigureSurface = UnconfigureSurface,
    .createShader = CreateShader,
    .destroyShader = DestroyShader,
    .createComputePipeline = CreateComputePipeline,
    .createGraphicsPipeline = CreateGraphicsPipeline,
    .buildPipeline = BuildPipeline,
    .destroyPipeline = DestroyPipeline,
    .lossReport = LossReport,
    .acquireImage = AcquireImage,
    .releaseImage = ReleaseImage,
    .createQuerySet = CreateQuerySet,
    .destroyQuerySet = DestroyQuerySet,
    .timestampPeriod = TimestampPeriod,
    .importPipelineCache = ImportPipelineCache,
    .exportPipelineCache = ExportPipelineCache,
    .textureMemory = TextureMemory,
    .bufferMemory = BufferMemory,
    .uploadRegion = UploadRegion,
    .reserveMemory = ReserveMemory,
    .prepareIndirect = PrepareIndirect,
    .deviceMemory = DeviceMemory,
    .submitFrame = SubmitFrame,
    .poll = Poll,
    .waitFrame = WaitFrame,
    .createHeap = CreateHeap,
    .destroyHeap = DestroyHeap,
    .writeHeapEntry = WriteHeapEntry,
    .writeHeapSampler = WriteHeapSampler,
    .exportTexture = ExportTexture,
    .importTexture = ImportTexture,
    .sharedReady = SharedReady,
    .presentTimes = PresentTimes,
};

// The room a device takes: itself, the pipelines' answers, a frame's
// objects, encoding and batches, the passes' lanes, the objects' last uses, each slot's
// committed command buffers, and the retirees.
typedef struct Room
{
    mrhiLayout layout;
    size_t pending;
    size_t handles;
    size_t objects;
    size_t transients;
    size_t encoder;
    size_t batches;
    size_t passLanes;
    size_t passBatches;
    size_t followed;
    size_t uses;
    size_t usePlaces;
    size_t earlierUses;
    size_t commits;
    size_t handOvers;
    uint32_t handOverLimit;
    uint32_t batchLimit;
    uint32_t commitLimit;
    size_t retirees;
    uint32_t retireeLimit;
} Room;

static Room RoomOf(const mrhiDeviceDef* def)
{
    const mrhiDeviceBudgets* limits = &def->budgets;
    Room room = {.layout = {.size = sizeof(MetalDevice)}};
    mrhiLayout* layout = &room.layout;
    room.pending =
        mrhiLayoutAdd(layout, limits->pipelines, sizeof(mrhiDriverEvent), alignof(mrhiDriverEvent));
    room.handles = mrhiLayoutAdd(layout, limits->pipelines, sizeof(uint64_t), alignof(uint64_t));
    room.objects = mrhiLayoutAdd(layout, limits->frameResources, sizeof(id), alignof(id));
    // Each set's used and kept transients.
    room.transients = mrhiLayoutAdd(
        layout, mrhiLayoutTimes(layout, (size_t)MRHI_METAL_FRAMES * 2, limits->frameResources),
        sizeof(mrhiMetalTransient), alignof(mrhiMetalTransient));
    room.encoder = mrhiLayoutAdd(layout, 1, sizeof(mrhiMetalEncoder), alignof(mrhiMetalEncoder));
    // A pass opens one batch at most, beside the frame's first and last,
    // and each native pass commits one more command buffer before its own.
    room.batchLimit = limits->framePasses + 2;
    room.commitLimit = room.batchLimit + MRHI_MAX_NATIVE_PASSES;
    room.batches =
        mrhiLayoutAdd(layout, room.batchLimit, sizeof(mrhiMetalBatch), alignof(mrhiMetalBatch));
    size_t passes = (size_t)limits->framePasses + 1;
    room.passLanes = mrhiLayoutAdd(layout, passes, sizeof(mrhiMetalLane), alignof(mrhiMetalLane));
    room.passBatches = mrhiLayoutAdd(layout, passes, sizeof(uint32_t), alignof(uint32_t));
    room.followed = mrhiLayoutAdd(layout, passes, sizeof(bool), alignof(bool));
    room.uses =
        mrhiLayoutAdd(layout, mrhiLayoutTimes(layout, MRHI_METAL_FRAMES, limits->frameResources),
                      sizeof(mrhiMetalUse), alignof(mrhiMetalUse));
    room.usePlaces = mrhiLayoutAdd(layout, mrhiMetalUsePlaces(limits->frameResources),
                                   sizeof(uint32_t), alignof(uint32_t));
    room.earlierUses =
        mrhiLayoutAdd(layout, limits->frameResources, sizeof(uint32_t), alignof(uint32_t));
    room.commits = mrhiLayoutAdd(layout, (size_t)MRHI_METAL_FRAMES * room.commitLimit, sizeof(id),
                                 alignof(id));
    // A frame hands over its shared textures at most, each a resource.
    room.handOverLimit = def->features.sharedTextures ? limits->frameResources : 0;
    room.handOvers = mrhiLayoutAdd(layout, (size_t)MRHI_METAL_FRAMES * room.handOverLimit,
                                   sizeof(mrhiMetalHandOver), alignof(mrhiMetalHandOver));
    uint64_t retirees = (uint64_t)limits->buffers + limits->textures + limits->views +
                        limits->samplers + limits->querySets + limits->pipelines + limits->heaps;
    room.retireeLimit = retirees < UINT32_MAX ? (uint32_t)retirees : UINT32_MAX;
    room.retirees = mrhiLayoutAdd(layout, room.retireeLimit, sizeof(Retiree), alignof(Retiree));
    return room;
}

// Lays out a device's parts in its block, around its Metal device and
// queue.
static void Lay(MetalDevice* made, const Room* room, const mrhiDeviceBudgets* limits)
{
    unsigned char* block = (unsigned char*)made;
    made->pipelines = (mrhiMetalPipelines){
        .allocator = &made->allocator,
        .device = made->device,
        .pending = (mrhiDriverEvent*)(block + room->pending),
        .pendingHandles = (uint64_t*)(block + room->handles),
        .pendingLimit = limits->pipelines,
    };
    made->frames = (mrhiMetalFrames){
        .device = made->device,
        .lanes =
            {
                .commitLimit = room->commitLimit,
                .batchLimit = room->batchLimit,
                .batches = (mrhiMetalBatch*)(void*)(block + room->batches),
                .passLanes = (mrhiMetalLane*)(void*)(block + room->passLanes),
                .passBatches = (uint32_t*)(void*)(block + room->passBatches),
                .followed = (bool*)(block + room->followed),
                .uses =
                    {
                        .uses = (mrhiMetalUse*)(void*)(block + room->uses),
                        .limit = limits->frameResources,
                        .places = (uint32_t*)(void*)(block + room->usePlaces),
                        .placeCount = mrhiMetalUsePlaces(limits->frameResources),
                        .earlier = (uint32_t*)(void*)(block + room->earlierUses),
                    },
            },
        .objects = (id*)(void*)(block + room->objects),
        .objectLimit = limits->frameResources,
        .encoder = (mrhiMetalEncoder*)(void*)(block + room->encoder),
    };
    for (int i = 0; i < MRHI_METAL_FRAMES; ++i)
    {
        mrhiMetalTransient* transients = (mrhiMetalTransient*)(void*)(block + room->transients) +
                                         (size_t)i * 2 * limits->frameResources;
        made->frames.sets[i] = (mrhiMetalTransients){
            .used = transients,
            .kept = transients + limits->frameResources,
            .limit = limits->frameResources,
        };
        made->frames.slots[i].commits.buffers =
            (id<MTLCommandBuffer>*)(void*)(block + room->commits) + (size_t)i * room->commitLimit;
        made->frames.slots[i].commits.handOvers =
            (mrhiMetalHandOver*)(void*)(block + room->handOvers) + (size_t)i * room->handOverLimit;
    }
    made->retirees = (Retiree*)(void*)(block + room->retirees);
    made->retireeLimit = room->retireeLimit;
}

// Opens a placed device's queues, what its frames share and, for heaps, its
// residency set.
static mrhiResult OpenParts(MetalDevice* device, bool heaps, mrhiDeviceRefusal* refusal)
{
    if (!mrhiMetalOpenLanes(&device->frames.lanes, device->device, device->queue,
                            device->queue.label))
    {
        mrhiRefusePart(refusal, mrhi_refusedQueue, 0, 0);
        return mrhi_errorPlatform;
    }
    mrhiResult status = mrhiMetalOpenFrames(&device->frames, refusal);
    if (status != mrhi_success)
    {
        return status;
    }
    if (heaps && !OpenResidency(device))
    {
        mrhiRefusePart(refusal, mrhi_refusedProgram, 0, 0);
        return mrhi_errorPlatform;
    }
    return mrhi_success;
}

mrhiResult mrhiCreateMetalDevice(const mrhiAllocator* allocator, id<MTLDevice> device,
                                 const mrhiDeviceDef* def, mrhiDeviceDriver* deviceOut,
                                 mrhiDeviceRefusal* refusalOut)
{
    Room room = RoomOf(def);
    MetalDevice* made = room.layout.overflow
                            ? nullptr
                            : mrhiAllocate(allocator, room.layout.size, alignof(MetalDevice));
    if (made == nullptr)
    {
        mrhiRefusePart(refusalOut, mrhi_refusedHostMemory, room.layout.size, 0);
        return mrhi_errorCapacity;
    }
    @autoreleasepool
    {
        id<MTLCommandQueue> queue = [device newCommandQueue];
        if (queue == nil)
        {
            mrhiRelease(allocator, made, room.layout.size, alignof(MetalDevice));
            mrhiRefusePart(refusalOut, mrhi_refusedQueue, 0, 0);
            return mrhi_errorPlatform;
        }
        if (def->labelLength > 0)
        {
            queue.label = [[[NSString alloc] initWithBytes:def->label
                                                    length:def->labelLength
                                                  encoding:NSUTF8StringEncoding] autorelease];
        }
        *made = (MetalDevice){
            .allocator = *allocator,
            .bytes = room.layout.size,
            .device = [device retain],
            .queue = queue,
        };
    }
    Lay(made, &room, &def->budgets);
    const mrhiDeviceBudgets* budgets = &def->budgets;
    made->budgets[KIND_SAMPLER] = budgets->samplers;
    made->budgets[KIND_BUFFER] = budgets->buffers;
    made->budgets[KIND_TEXTURE] = budgets->textures;
    made->budgets[KIND_VIEW] = budgets->views;
    made->budgets[KIND_QUERY_SET] = budgets->querySets;
    made->budgets[KIND_PIPELINE] = budgets->pipelines;
    made->budgets[KIND_HEAP] = budgets->heaps;
    made->frames.counted = def->features.multiDrawIndirectCount;
    made->frames.fills = def->fillTransients;
    made->frames.uploadBytes = budgets->frameUploadBytes;
    made->frames.uploadRegions = def->limits.framesInFlight;
    if (def->features.timestampQuery)
    {
        [made->device sampleTimestamps:&made->cpuAt gpuTimestamp:&made->gpuAt];
    }
    made->frames.workgroupsPerDimension = def->limits.workgroupsPerDimension;
    // The resource entries start on a boundary any buffer offset takes.
    uint64_t samplerBytes = (uint64_t)def->limits.samplerHeapSize * MRHI_METAL_HEAP_ENTRY_BYTES;
    made->frames.heapResourcesAt = def->features.bindlessSampling
                                       ? (samplerBytes + METAL_OFFSET_ALIGNMENT - 1) /
                                             METAL_OFFSET_ALIGNMENT * METAL_OFFSET_ALIGNMENT
                                       : 0;
    mrhiResult status = OpenParts(made, def->features.bindlessSampling, refusalOut);
    if (status != mrhi_success)
    {
        Destroy(made);
        return status;
    }
    *deviceOut = (mrhiDeviceDriver){.vtable = &s_vtable, .self = made};
    return mrhi_success;
}

bool mrhiMetalDeviceNative(const mrhiDeviceDriver* driver, void** deviceOut, void** queueOut)
{
    if (driver->vtable != &s_vtable)
    {
        return false;
    }
    const MetalDevice* device = driver->self;
    *deviceOut = (void*)device->device;
    *queueOut = (void*)device->queue;
    return true;
}

void* mrhiMetalTextureNative(uint64_t handle)
{
    return (void*)mrhiMetalObject(handle);
}
