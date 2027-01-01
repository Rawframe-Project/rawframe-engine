// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's devices: a D3D12 device, its direct command
// queue, its objects (d3d12_resource.c), its shaders and pipelines
// (d3d12_pipeline.c), its swapchains (d3d12_swapchain.c), its frames
// (d3d12_frame.c), its heaps (d3d12_heap.c) and its present times
// (d3d12_timing.c). A destroyed
// object, pipeline or heap waits until no frame can name it. A device
// whose heaps would leave the frames too few descriptors is
// refused. A window holds one swapchain at a time, so configuring a
// surface again and unconfiguring it wait for the frames to finish and
// release the swapchain at once.

#include "d3d12_device.h"

#include "allocator.h"
#include "d3d12_expand.h"
#include "d3d12_frame.h"
#include "d3d12_heap.h"
#include "d3d12_names.h"
#include "d3d12_pipeline.h"
#include "d3d12_refusal.h"
#include "d3d12_resource.h"
#include "d3d12_shared.h"
#include "d3d12_swapchain.h"
#include "d3d12_timing.h"
#include "invariant.h"

#include <stdalign.h>

typedef struct D3d12Device
{
    mrhiAllocator allocator;
    size_t bytes;
    mrhiD3d12Api api;
    ID3D12Device* device;
    ID3D12CommandQueue* queue;
    mrhiD3d12Objects objects;
    mrhiD3d12Pipelines pipelines;
    mrhiD3d12Swapchains swapchains;
    mrhiD3d12Frames frames;
    mrhiD3d12Timing timing;
} D3d12Device;

static void Retire(D3d12Device* device, uint64_t handle, mrhiD3d12Kind kind)
{
    mrhiD3d12RetireLater(&device->frames, kind, handle);
}

static void Destroy(void* self)
{
    D3d12Device* device = self;
    mrhiD3d12CloseFrames(&device->frames);
    for (uint32_t i = 1; i <= device->swapchains.slots.capacity; ++i)
    {
        if (device->swapchains.swapchains[i - 1].swapchain != nullptr)
        {
            mrhiD3d12ReleaseSwapchain(&device->swapchains, i);
        }
    }
    mrhiD3d12CloseObjects(&device->objects);
    IDXGIFactory4_Release(device->swapchains.factory);
    ID3D12CommandQueue_Release(device->queue);
    ID3D12Device_Release(device->device);
    mrhiAllocator allocator = device->allocator;
    mrhiRelease(&allocator, device, device->bytes, alignof(D3d12Device));
}

// What a call that failed answers. A removed device refuses every object and
// every byte, which looks like a lack of memory until D3D12 is asked: a program
// told so would let go of what it holds, for nothing.
static mrhiResult AnswerOf(const D3d12Device* device, mrhiResult status)
{
    return status != mrhi_success && FAILED(ID3D12Device_GetDeviceRemovedReason(device->device))
               ? mrhi_errorDeviceLost
               : status;
}

static mrhiResult CreateSampler(void* self, const mrhiSamplerDef* def, uint64_t* handleOut)
{
    D3d12Device* device = self;
    return mrhiD3d12CreateSampler(&device->objects, def, handleOut);
}

static mrhiResult CreateBuffer(void* self, const mrhiBufferDef* def, uint64_t* handleOut)
{
    D3d12Device* device = self;
    return AnswerOf(device, mrhiD3d12CreateBuffer(&device->objects, def, handleOut));
}

static mrhiResult CreateTexture(void* self, const mrhiTextureDef* def, uint64_t* handleOut)
{
    D3d12Device* device = self;
    return AnswerOf(device, mrhiD3d12CreateTexture(&device->objects, def, handleOut));
}

static mrhiResult ExportTexture(void* self, uint64_t texture, mrhiSharedTexture* sharedOut)
{
    D3d12Device* device = self;
    return AnswerOf(device, mrhiD3d12ExportTexture(&device->objects, texture, sharedOut));
}

static mrhiResult ImportTexture(void* self, const mrhiSharedTexture* shared,
                                const mrhiTextureDef* def, uint64_t* handleOut)
{
    D3d12Device* device = self;
    return AnswerOf(device, mrhiD3d12ImportTexture(&device->objects, shared, def, handleOut));
}

MRHI_NODISCARD static bool SharedReady(void* self, uint64_t texture, uint64_t value)
{
    D3d12Device* device = self;
    return mrhiD3d12SharedReady(&device->objects, texture, value);
}

static mrhiResult CreateView(void* self, uint64_t texture, const mrhiViewDef* def,
                             uint64_t* handleOut)
{
    D3d12Device* device = self;
    return mrhiD3d12CreateView(&device->objects, texture, def, handleOut);
}

static void DestroySampler(void* self, uint64_t handle)
{
    Retire(self, handle, mrhiD3d12KindSampler);
}

static void DestroyBuffer(void* self, uint64_t handle)
{
    Retire(self, handle, mrhiD3d12KindBuffer);
}

static void DestroyTexture(void* self, uint64_t handle)
{
    Retire(self, handle, mrhiD3d12KindTexture);
}

static void DestroyView(void* self, uint64_t handle)
{
    Retire(self, handle, mrhiD3d12KindView);
}

static void DestroyQuerySet(void* self, uint64_t handle)
{
    Retire(self, handle, mrhiD3d12KindQuerySet);
}

static mrhiResult ConfigureSurface(void* self, uint64_t surface, const mrhiSurfaceConfig* config,
                                   uint64_t oldSwapchain, uint64_t* swapchainOut)
{
    D3d12Device* device = self;
    // A window holds one swapchain, so the old one goes before
    // CreateSwapChainForHwnd; nothing checked alone comes before that call,
    // and a failure leaves swapchainOut 0, the old one retired.
    if (oldSwapchain != 0)
    {
        (void)mrhiD3d12WaitIdle(&device->frames);
        mrhiD3d12EndTiming(&device->timing, oldSwapchain);
        mrhiD3d12ReleaseSwapchain(&device->swapchains, oldSwapchain);
    }
    return AnswerOf(device, mrhiD3d12Configure(&device->swapchains, surface, config, swapchainOut));
}

static void UnconfigureSurface(void* self, uint64_t swapchain)
{
    D3d12Device* device = self;
    (void)mrhiD3d12WaitIdle(&device->frames);
    mrhiD3d12EndTiming(&device->timing, swapchain);
    mrhiD3d12ReleaseSwapchain(&device->swapchains, swapchain);
}

static mrhiResult CreateShader(void* self, const mrhiShaderDef* def, const mrhiContainer* container,
                               uint64_t* handleOut)
{
    D3d12Device* device = self;
    return AnswerOf(device, mrhiD3d12CreateShader(&device->pipelines, def, container, handleOut));
}

static void DestroyShader(void* self, uint64_t handle)
{
    D3d12Device* device = self;
    mrhiD3d12DestroyShader(&device->pipelines, handle);
}

// Makes the kernel a compiled pipeline may need, on the thread that compiled
// it. So a device that needs none opens where the graphics card's driver
// refuses one, no frame waits for its compile, and a pipeline the program
// builds costs its creation nothing. A refusal fails the frames that need the
// kernel, and not the pipeline.
static void MakeKernelFor(D3d12Device* device, uint64_t handle, bool compute)
{
    if (compute)
    {
        mrhiD3d12MakeKernel(device->device, &device->frames.guard);
    }
    else if (device->pipelines.pipelines[handle - 1].vertexInfo)
    {
        mrhiD3d12MakeKernel(device->device, &device->frames.expand);
    }
}

static mrhiResult CreateComputePipeline(void* self, const mrhiDriverComputePipeline* pipeline,
                                        uint64_t tag, uint64_t* handleOut)
{
    D3d12Device* device = self;
    mrhiResult status = mrhiD3d12CreateCompute(&device->pipelines, pipeline, tag, handleOut);
    if (status == mrhi_success && !pipeline->byProgram)
    {
        MakeKernelFor(device, *handleOut, true);
    }
    return AnswerOf(device, status);
}

static mrhiResult CreateGraphicsPipeline(void* self, const mrhiDriverGraphicsPipeline* pipeline,
                                         uint64_t tag, uint64_t* handleOut)
{
    D3d12Device* device = self;
    mrhiResult status = mrhiD3d12CreateGraphics(&device->pipelines, pipeline, tag, handleOut);
    if (status == mrhi_success && !pipeline->byProgram)
    {
        MakeKernelFor(device, *handleOut, false);
    }
    return AnswerOf(device, status);
}

static mrhiResult BuildPipeline(void* self, uint64_t handle,
                                const mrhiDriverComputePipeline* compute,
                                const mrhiDriverGraphicsPipeline* graphics)
{
    D3d12Device* device = self;
    mrhiResult status = mrhiD3d12Build(&device->pipelines, handle, compute, graphics);
    if (status == mrhi_success)
    {
        MakeKernelFor(device, handle, compute != nullptr);
    }
    return AnswerOf(device, status);
}

static void DestroyPipeline(void* self, uint64_t handle)
{
    D3d12Device* device = self;
    mrhiD3d12ForgetPipeline(&device->pipelines, handle);
    mrhiD3d12RetireLater(&device->frames, mrhiD3d12KindPipeline, handle);
}

static void LossReport(void* self, mrhiDeviceLossReport* reportOut)
{
    const D3d12Device* device = self;
    mrhiD3d12LossReport(&device->frames, reportOut);
}

static mrhiResult AcquireImage(void* self, uint64_t swapchain, uint64_t* imageOut)
{
    D3d12Device* device = self;
    return mrhiD3d12Acquire(&device->swapchains, swapchain, imageOut);
}

static void ReleaseImage(void* self, uint64_t swapchain, uint64_t image)
{
    D3d12Device* device = self;
    mrhiD3d12GiveBack(&device->swapchains, swapchain, image);
}

static mrhiResult CreateQuerySet(void* self, const mrhiQuerySetDef* def, uint64_t* handleOut)
{
    D3d12Device* device = self;
    return AnswerOf(device, mrhiD3d12CreateQuerySet(&device->objects, def, handleOut));
}

// Nanoseconds per tick of the queue's timestamps.
static double TimestampPeriod(void* self)
{
    const D3d12Device* device = self;
    UINT64 frequency = 0;
    return SUCCEEDED(ID3D12CommandQueue_GetTimestampFrequency(device->queue, &frequency)) &&
                   frequency > 0
               ? 1e9 / (double)frequency
               : 0.0;
}

// The driver keeps no cache, as the GPU's own driver keeps its compiled
// pipelines: it takes an empty one and declines any other.
MRHI_NODISCARD static bool ImportPipelineCache(void* self, const void* bytes, size_t size)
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
    const D3d12Device* device = self;
    mrhiD3d12TextureMemory(&device->objects, def, bytesOut, alignmentOut);
}

static void BufferMemory(const void* self, const mrhiBufferDef* def, uint64_t* bytesOut,
                         uint64_t* alignmentOut)
{
    const D3d12Device* device = self;
    mrhiD3d12BufferMemory(&device->objects, def, bytesOut, alignmentOut);
}

static uint8_t* UploadRegion(void* self, uint32_t region)
{
    const D3d12Device* device = self;
    MRHI_ASSERT(region < device->frames.slotCount);
    return device->frames.slots[region].stagingBytes;
}

static mrhiResult PrepareIndirect(void* self, bool dispatches, bool draws)
{
    D3d12Device* device = self;
    mrhiD3d12Kernel* const kernels[2] = {
        dispatches ? &device->frames.guard : nullptr,
        draws ? &device->frames.expand : nullptr,
    };
    bool made = true;
    for (int i = 0; i < 2; ++i)
    {
        if (kernels[i] != nullptr)
        {
            mrhiD3d12MakeKernel(device->device, kernels[i]);
            made = made && kernels[i]->state != nullptr;
        }
    }
    return made ? mrhi_success : AnswerOf(device, mrhi_errorUnsupported);
}

static mrhiResult ReserveMemory(void* self, uint64_t bufferBytes, uint64_t textureBytes)
{
    D3d12Device* device = self;
    const uint64_t bytes[mrhiD3d12PoolCount] = {
        [mrhiD3d12PoolBuffers] = bufferBytes,
        [mrhiD3d12PoolTextures] = textureBytes,
    };
    return AnswerOf(device, mrhiD3d12KeepHeaps(&device->objects.memory, bytes));
}

static void DeviceMemory(void* self, mrhiDeviceMemory* memoryOut)
{
    const D3d12Device* device = self;
    mrhiD3d12ReportMemory(&device->objects.memory, memoryOut);
    for (uint32_t i = 0; i < device->frames.slotCount; ++i)
    {
        mrhiCountBlocks(&device->frames.slots[i].transients.blocks, memoryOut);
    }
}

static mrhiResult SubmitFrame(void* self, const mrhiDriverFrame* frame, uint64_t tag,
                              mrhiDiagnosticCode* budgetOut)
{
    D3d12Device* device = self;
    mrhiResult status = mrhiD3d12Submit(&device->frames, frame, tag, budgetOut);
    if (status == mrhi_success)
    {
        mrhiD3d12KeepTimed(&device->timing, frame, tag, device->frames.submitted);
    }
    return status;
}

// The present times of frames poll reported, none once the device is
// lost.
static size_t PresentTimes(void* self, mrhiDriverPresentTime* times, size_t capacity)
{
    D3d12Device* device = self;
    return device->frames.lost
               ? 0
               : mrhiD3d12AnswerTimed(&device->timing, device->frames.finished, times, capacity);
}

static size_t Poll(void* self, mrhiDriverEvent* events, size_t capacity)
{
    D3d12Device* device = self;
    size_t moved = mrhiD3d12PollPipelines(&device->pipelines, events, capacity);
    return moved + mrhiD3d12PollFrames(&device->frames, events + moved, capacity - moved);
}

MRHI_NODISCARD static bool WaitFrame(void* self, uint64_t tag, uint64_t timeoutNs)
{
    D3d12Device* device = self;
    return mrhiD3d12WaitFrame(&device->frames, tag, timeoutNs);
}

// A heap's regions are the device's heap limits whatever it asks.
static mrhiResult CreateHeap(void* self, const mrhiHeapDef* def, uint64_t* handleOut)
{
    D3d12Device* device = self;
    (void)def;
    return mrhiD3d12CreateHeap(&device->frames, handleOut);
}

static void DestroyHeap(void* self, uint64_t handle)
{
    Retire(self, handle, mrhiD3d12KindHeap);
}

static void WriteHeapEntry(void* self, uint64_t heap, uint32_t index,
                           const mrhiDriverHeapEntry* entry)
{
    const D3d12Device* device = self;
    mrhiD3d12WriteHeapEntry(&device->frames, heap, index, entry);
}

static void WriteHeapSampler(void* self, uint64_t heap, uint32_t index, uint64_t sampler)
{
    const D3d12Device* device = self;
    mrhiD3d12WriteHeapSampler(&device->frames, heap, index, sampler);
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

// The room a device takes: itself, and its object, pipeline and frame
// tables.
typedef struct Room
{
    mrhiLayout layout;
    mrhiD3d12ObjectRoom objects;
    mrhiD3d12PipelineRoom pipelines;
    mrhiD3d12SwapchainRoom swapchains;
    mrhiD3d12FrameRoom frames;
    mrhiD3d12TimingRoom timing;
} Room;

static Room RoomOf(const mrhiDeviceBudgets* limits, bool timed)
{
    Room room = {.layout = {.size = sizeof(D3d12Device)}};
    room.objects = mrhiD3d12PlanObjects(&room.layout, limits);
    room.pipelines = mrhiD3d12PlanPipelines(&room.layout, limits);
    room.swapchains = mrhiD3d12PlanSwapchains(&room.layout, limits);
    room.frames = mrhiD3d12PlanFrames(&room.layout, limits, MRHI_D3D12_FRAMES);
    room.timing = mrhiD3d12PlanTiming(&room.layout, limits, timed);
    return room;
}

// Lays out a device's parts in its block, around its D3D12 device and
// queue.
static void Lay(D3d12Device* made, const Room* room, const mrhiDeviceDef* def)
{
    const mrhiDeviceBudgets* limits = &def->budgets;
    bool heaps = def->features.bindlessSampling;
    unsigned char* block = (unsigned char*)made;
    made->objects = (mrhiD3d12Objects){.device = made->device};
    mrhiD3d12LayObjects(&made->objects, block, &room->objects, limits);
    made->pipelines = (mrhiD3d12Pipelines){
        .allocator = &made->allocator,
        .api = &made->api,
        .device = made->device,
    };
    mrhiD3d12LayPipelines(&made->pipelines, block, &room->pipelines, limits);
    mrhiD3d12LaySwapchains(&made->swapchains, block, &room->swapchains, limits);
    made->frames = (mrhiD3d12Frames){
        .device = made->device,
        .queue = made->queue,
        .objects = &made->objects,
        .pipelines = &made->pipelines,
        .swapchains = &made->swapchains,
        .heapCount = heaps ? limits->heaps : 0,
        .heapEntries = heaps ? def->limits.heapSize : 0,
        .heapSamplers = heaps ? def->limits.samplerHeapSize : 0,
        .workgroupsPerDimension = def->limits.workgroupsPerDimension,
    };
    mrhiD3d12LayFrames(&made->frames, block, &room->frames, limits, MRHI_D3D12_FRAMES);
    made->timing = (mrhiD3d12Timing){.swapchains = &made->swapchains};
    mrhiD3d12LayTiming(&made->timing, block, &room->timing, limits, def->features.presentTiming);
}

// What DXGI tells of a device's adapter, zeros where it tells nothing.
static DXGI_ADAPTER_DESC1 AdapterOf(IDXGIFactory4* factory, ID3D12Device* device)
{
    LUID luid = {0};
    (void)ID3D12Device_GetAdapterLuid(device, &luid);
    IDXGIAdapter1* adapter = nullptr;
    DXGI_ADAPTER_DESC1 desc = {0};
    if (SUCCEEDED(
            IDXGIFactory4_EnumAdapterByLuid(factory, luid, &IID_IDXGIAdapter1, (void**)&adapter)))
    {
        (void)IDXGIAdapter1_GetDesc1(adapter, &desc);
        IDXGIAdapter1_Release(adapter);
    }
    return desc;
}

// The device's adapter as the interface that tells its memory's budget,
// nullptr where DXGI has none.
static IDXGIAdapter3* BudgetAdapterOf(IDXGIFactory4* factory, ID3D12Device* device)
{
    LUID luid = {0};
    (void)ID3D12Device_GetAdapterLuid(device, &luid);
    IDXGIAdapter3* adapter = nullptr;
    return SUCCEEDED(
               IDXGIFactory4_EnumAdapterByLuid(factory, luid, &IID_IDXGIAdapter3, (void**)&adapter))
               ? adapter
               : nullptr;
}

// The memory a device's resources lie in: the card's own, with the
// system's for a graphics processor that shares it.
static uint64_t MemoryOf(ID3D12Device* device, const DXGI_ADAPTER_DESC1* adapter)
{
    D3D12_FEATURE_DATA_ARCHITECTURE architecture = {0};
    (void)ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_ARCHITECTURE, &architecture,
                                           sizeof(architecture));
    return (uint64_t)adapter->DedicatedVideoMemory +
           (architecture.UMA ? adapter->SharedSystemMemory : 0);
}

mrhiResult mrhiCreateD3d12Device(const mrhiAllocator* allocator, const mrhiD3d12Api* api,
                                 IDXGIFactory4* factory, ID3D12Device* device,
                                 const mrhiDeviceDef* def, mrhiDeviceDriver* deviceOut,
                                 mrhiDeviceRefusal* refusalOut)
{
    if (def->features.bindlessSampling &&
        !mrhiD3d12HeapsFit(def->budgets.heaps, def->limits.heapSize, def->limits.samplerHeapSize))
    {
        ID3D12Device_Release(device);
        return mrhi_errorUnsupported;
    }
    Room room = RoomOf(&def->budgets, def->features.presentTiming);
    D3d12Device* made = room.layout.overflow
                            ? nullptr
                            : mrhiAllocate(allocator, room.layout.size, alignof(D3d12Device));
    if (made == nullptr)
    {
        ID3D12Device_Release(device);
        mrhiRefusePart(refusalOut, mrhi_refusedHostMemory, room.layout.size, 0);
        return mrhi_errorCapacity;
    }
    D3D12_COMMAND_QUEUE_DESC desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue* queue = nullptr;
    if (!mrhiD3d12Took(
            ID3D12Device_CreateCommandQueue(device, &desc, &IID_ID3D12CommandQueue, (void**)&queue),
            refusalOut, mrhi_refusedQueue, 0))
    {
        mrhiRelease(allocator, made, room.layout.size, alignof(D3d12Device));
        ID3D12Device_Release(device);
        return mrhiD3d12Refused(refusalOut->nativeResult);
    }
    mrhiD3d12Label((ID3D12Object*)queue, def->label, def->labelLength);
    IDXGIFactory4_AddRef(factory);
    *made = (D3d12Device){
        .allocator = *allocator,
        .bytes = room.layout.size,
        .api = *api,
        .device = device,
        .queue = queue,
        .swapchains = {.factory = factory, .queue = queue},
    };
    Lay(made, &room, def);
    const DXGI_ADAPTER_DESC1 adapter = AdapterOf(factory, device);
    mrhiD3d12SizeHeaps(&made->objects.memory, MemoryOf(device, &adapter));
    made->objects.memory.adapter = BudgetAdapterOf(factory, device);
    // A view's size has 32 bits.
    made->objects.vertexRoom = mrhiVertexRoomOf(adapter.VendorId, UINT32_MAX);
    made->pipelines.vertexRoom = made->objects.vertexRoom;
    made->frames.fills = def->fillTransients;
    mrhiResult status = mrhiD3d12OpenObjects(&made->objects, refusalOut);
    status = status == mrhi_success ? mrhiD3d12OpenFrames(&made->frames, refusalOut) : status;
    if (status != mrhi_success)
    {
        Destroy(made);
        return status;
    }
    *deviceOut = (mrhiDeviceDriver){.vtable = &s_vtable, .self = made};
    return mrhi_success;
}

bool mrhiD3d12DeviceNative(const mrhiDeviceDriver* driver, ID3D12Device** deviceOut,
                           ID3D12CommandQueue** queueOut)
{
    if (driver->vtable != &s_vtable)
    {
        return false;
    }
    const D3d12Device* device = driver->self;
    *deviceOut = device->device;
    *queueOut = device->queue;
    return true;
}

bool mrhiD3d12DeviceTexture(const mrhiDeviceDriver* driver, uint64_t handle,
                            ID3D12Resource** resourceOut)
{
    if (driver->vtable != &s_vtable)
    {
        return false;
    }
    const D3d12Device* device = driver->self;
    *resourceOut = device->objects.textures[handle - 1].resource;
    return true;
}
