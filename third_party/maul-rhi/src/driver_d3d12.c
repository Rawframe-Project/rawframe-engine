// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's instance: every DXGI adapter that opens a feature
// level 12_0 device with shader model 6.0 and typed UAV loads of the
// floor's storage formats, each under its LUID, so an
// adapter found again keeps its id; WARP, DXGI's software adapter, is
// one of them. A search opens a device on each adapter to read it, which
// D3D12 keeps as the adapter's one device while it is held. Making it takes
// a tenth of a second and more, so a search for the best adapters opens no
// more than it needs, in DXGI's order for the preference, and the driver
// holds those until the program opens one. Other searches leave nothing
// held, since a lost device that someone holds keeps the whole process
// from opening its adapter again. Searches and device openings are
// answered at the next poll. Limits are WebGPU's
// floor, raised where every device at the floor goes further. Feature
// level 12_0 grants timestamps on the direct queue, BC textures,
// filtering of 32-bit floats, rg11b10ufloat targets, dual-source
// blending, unclipped depth and first instances in indirect draws on
// every device (the format tables of feature level 11_0 require the
// formats' parts); 64-bit integers and wave operations are the device's
// to report. Resource binding tier 3 grants bindless heaps of every
// kind: 65536 entries, the portable ceiling, and 256 samplers, since the
// heaps and the frames' rings share D3D12's 2048 shader-visible
// samplers. Surfaces are Win32 windows (d3d12_surface.c).

#include "driver_d3d12.h"

#include "allocator.h"
#include "d3d12_device.h"
#include "d3d12_refusal.h"
#include "d3d12_surface.h"
#include "d3d12_visible.h"
#include "format_caps.h"
#include "invariant.h"
#include "version_text.h"

#include <stdalign.h>
#include <string.h>

// The root block's bytes: 32 of the root signature's 64 DWORDs, the
// others left for the constants, the vertex information and the tables.
#define D3D12_ROOT_BLOCK_BYTES 128

// A heap's resource and sampler entries at most.
#define D3D12_HEAP_SIZE         65536
#define D3D12_SAMPLER_HEAP_SIZE 256

// Microsoft's Basic Render Driver (WARP) by its PCI identity.
#define D3D12_WARP_VENDOR_ID 0x1414
#define D3D12_WARP_DEVICE_ID 0x8C

// The devices of a search that the driver holds at most; an adapter past
// them has its device made again when the program opens it.
#define MOST_HELD 8

// The devices a search for the best adapters made, by their adapters'
// handles.
typedef struct Held
{
    uint32_t count;
    uint64_t handles[MOST_HELD];
    ID3D12Device* devices[MOST_HELD];
} Held;

typedef struct D3d12Driver
{
    mrhiAllocator allocator;
    size_t bytes;
    mrhiD3d12Api api;
    IDXGIFactory4* factory;
    Held held;
    mrhiDriverEvent* pending;
    uint32_t pendingCount;
    uint32_t pendingLimit;
} D3d12Driver;

// An adapter's handle: its LUID, never zero.
static uint64_t HandleOf(const DXGI_ADAPTER_DESC1* desc, UINT index)
{
    uint64_t luid =
        (uint64_t)(uint32_t)desc->AdapterLuid.HighPart << 32 | desc->AdapterLuid.LowPart;
    return luid != 0 ? luid : (uint64_t)index + 1;
}

// Whether a device stores to and loads from typed UAVs of each storage
// format of the floor, through which storage textures are bound, the
// read-only ones too. Feature level 12_0 promises stores and the 32-bit
// single-channel formats' loads; D3D12 grants the loads of rgba8unorm,
// rgba16float and rgba32float together, and of rg32float on its own.
MRHI_NODISCARD static bool HasStorageFormats(ID3D12Device* device, HRESULT* resultOut)
{
    static const DXGI_FORMAT formats[] = {
        DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32_FLOAT,
        DXGI_FORMAT_R32G32_FLOAT,   DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32_UINT,
        DXGI_FORMAT_R32_SINT,
    };
    const UINT typed = D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD | D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE;
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i)
    {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {.Format = formats[i]};
        *resultOut = ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_FORMAT_SUPPORT,
                                                      &support, sizeof(support));
        if (FAILED(*resultOut) ||
            (support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) == 0 ||
            (support.Support2 & typed) != typed)
        {
            return false;
        }
    }
    return true;
}

// What an adapter lacks of the driver's floor, and D3D12's answer where it
// refused a call.
typedef struct Lack
{
    mrhiLeftOutReason reason;
    HRESULT result;
} Lack;

// Opens a device on an adapter at the floor: nullptr below it, with what the
// adapter lacks.
static ID3D12Device* OpenDevice(const D3d12Driver* driver, IDXGIAdapter1* adapter, Lack* lackOut)
{
    ID3D12Device* device = nullptr;
    HRESULT result = driver->api.createDevice((IUnknown*)adapter, D3D_FEATURE_LEVEL_12_0,
                                              &IID_ID3D12Device, (void**)&device);
    if (FAILED(result))
    {
        // D3D12's answer for an adapter below the feature level.
        bool old = result == DXGI_ERROR_UNSUPPORTED;
        *lackOut = (Lack){old ? mrhi_leftOutVersion : mrhi_leftOutOpen, result};
        return nullptr;
    }
    D3D12_FEATURE_DATA_SHADER_MODEL model = {.HighestShaderModel = D3D_SHADER_MODEL_6_0};
    result =
        ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model));
    *lackOut = (Lack){0};
    if (FAILED(result) || model.HighestShaderModel < D3D_SHADER_MODEL_6_0)
    {
        *lackOut = (Lack){mrhi_leftOutShaderModel, FAILED(result) ? result : S_OK};
    }
    else if (!HasStorageFormats(device, &result))
    {
        *lackOut = (Lack){mrhi_leftOutFormat, FAILED(result) ? result : S_OK};
    }
    if (lackOut->reason != 0)
    {
        ID3D12Device_Release(device);
        return nullptr;
    }
    return device;
}

// Whether an adapter is software. WARP is by its identity too: on
// GitHub's hosted Windows runner it is listed without DXGI's software
// flag.
MRHI_NODISCARD static bool IsSoftware(const DXGI_ADAPTER_DESC1* desc)
{
    return (desc->Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
           (desc->VendorId == D3D12_WARP_VENDOR_ID && desc->DeviceId == D3D12_WARP_DEVICE_ID);
}

// An adapter's kind, unknown without a device where it is no software one.
static mrhiAdapterKind KindOf(const DXGI_ADAPTER_DESC1* desc, ID3D12Device* device)
{
    if (IsSoftware(desc))
    {
        return mrhi_adapterSoftware;
    }
    D3D12_FEATURE_DATA_ARCHITECTURE architecture = {0};
    if (device == nullptr ||
        FAILED(ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_ARCHITECTURE, &architecture,
                                                sizeof(architecture))))
    {
        return mrhi_adapterUnknown;
    }
    return architecture.UMA ? mrhi_adapterIntegrated : mrhi_adapterDiscrete;
}

// What an adapter is, read with its device or without one: DXGI's name in
// UTF-8, cut at a character's boundary, and the version of its driver, as
// Windows shows it.
static mrhiAdapterInfo InfoOf(IDXGIAdapter1* adapter, const DXGI_ADAPTER_DESC1* desc,
                              ID3D12Device* device)
{
    mrhiAdapterInfo info = {
        .driver = mrhi_driverD3d12,
        .kind = KindOf(desc, device),
        .vendorId = desc->VendorId,
        .deviceId = desc->DeviceId,
    };
    // Each UTF-16 unit of the name takes at most 3 bytes of UTF-8.
    char name[3 * sizeof(desc->Description) / sizeof(desc->Description[0])];
    int written = WideCharToMultiByte(CP_UTF8, 0, desc->Description, -1, name, (int)sizeof(name),
                                      nullptr, nullptr);
    size_t length = written > 1 ? (size_t)written - 1 : 0;
    if (length > MRHI_ADAPTER_NAME_BYTES)
    {
        length = MRHI_ADAPTER_NAME_BYTES;
        while (length > 0 && ((unsigned char)name[length] & 0xC0) == 0x80)
        {
            --length;
        }
    }
    if (length > 0)
    {
        memcpy(info.name, name, length);
    }
    info.nameLength = length;
    LARGE_INTEGER version;
    if (SUCCEEDED(IDXGIAdapter1_CheckInterfaceSupport(adapter, &IID_IDXGIDevice, &version)))
    {
        const uint32_t high = (uint32_t)version.HighPart;
        const uint32_t numbers[4] = {high >> 16, high & 0xFFFF, version.LowPart >> 16,
                                     version.LowPart & 0xFFFF};
        mrhiWriteDriverVersion(&info, numbers, 4, 1);
    }
    return info;
}

// The optional features every device at the floor grants, which hold
// all that formats' caps depend on.
static const mrhiFeatures s_floorFeatures = {
    .timestampQuery = true,
    .pipelineStatisticsQuery = true,
    .textureCompressionBc = true,
    .float32Filterable = true,
    .rg11b10Renderable = true,
    .dualSourceBlending = true,
    .unclippedDepth = true,
    .indirectFirstInstance = true,
    .multiDrawIndirectCount = true,
    // A committed resource in a shared heap and a shared fence, each
    // shared through an NT handle.
    .sharedTextures = true,
};

// The optional features a device grants.
static mrhiFeatures FeaturesOf(ID3D12Device* device)
{
    mrhiFeatures features = s_floorFeatures;
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {0};
    bool heaps = SUCCEEDED(ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_D3D12_OPTIONS,
                                                            &options, sizeof(options))) &&
                 options.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_3;
    features.bindlessSampling = heaps;
    features.bindlessHeterogeneous = heaps;
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1 = {0};
    if (SUCCEEDED(ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_D3D12_OPTIONS1, &options1,
                                                   sizeof(options1))))
    {
        features.shaderInt64 = options1.Int64ShaderOps;
        features.subgroups = options1.WaveOps;
    }
    // 16-bit floats through native 16-bit operations, which shader model
    // 6.2 brings.
    D3D12_FEATURE_DATA_D3D12_OPTIONS4 options4 = {0};
    D3D12_FEATURE_DATA_SHADER_MODEL model62 = {.HighestShaderModel = D3D_SHADER_MODEL_6_2};
    features.shaderF16 = SUCCEEDED(ID3D12Device_CheckFeatureSupport(
                             device, D3D12_FEATURE_D3D12_OPTIONS4, &options4, sizeof(options4))) &&
                         options4.Native16BitShaderOpsSupported &&
                         SUCCEEDED(ID3D12Device_CheckFeatureSupport(
                             device, D3D12_FEATURE_SHADER_MODEL, &model62, sizeof(model62))) &&
                         model62.HighestShaderModel >= D3D_SHADER_MODEL_6_2;
    // Multiview through view instancing, its shaders reading SV_ViewID
    // of shader model 6.1.
    D3D12_FEATURE_DATA_D3D12_OPTIONS3 options3 = {0};
    D3D12_FEATURE_DATA_SHADER_MODEL model = {.HighestShaderModel = D3D_SHADER_MODEL_6_1};
    features.multiview = SUCCEEDED(ID3D12Device_CheckFeatureSupport(
                             device, D3D12_FEATURE_D3D12_OPTIONS3, &options3, sizeof(options3))) &&
                         options3.ViewInstancingTier >= D3D12_VIEW_INSTANCING_TIER_1 &&
                         SUCCEEDED(ID3D12Device_CheckFeatureSupport(
                             device, D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) &&
                         model.HighestShaderModel >= D3D_SHADER_MODEL_6_1;
    return features;
}

// Whether an adapter drives a display, where DXGI's frame statistics
// tell when a present reached it: a GPU without a screen has no output.
// A software adapter, WARP, does not either, though on a machine whose
// only display has a display-only driver, as a virtual machine, DXGI
// gives it that display's outputs, of which no present is ever reported
// shown.
MRHI_NODISCARD static bool DrivesDisplay(IDXGIAdapter1* adapter, const DXGI_ADAPTER_DESC1* desc)
{
    if (IsSoftware(desc))
    {
        return false;
    }
    IDXGIOutput* output = nullptr;
    if (IDXGIAdapter1_EnumOutputs(adapter, 0, &output) != S_OK)
    {
        return false;
    }
    IDXGIOutput_Release(output);
    return true;
}

// WebGPU's floor, raised to what every feature level 12_0 device takes,
// with heaps where the features grant them.
static mrhiLimits LimitsOf(const mrhiFeatures* features)
{
    mrhiLimits limits = mrhiDefaultLimits();
    limits.textureDimension2d = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    limits.textureArrayLayers = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
    limits.rootBlockBytes = D3D12_ROOT_BLOCK_BYTES;
    limits.framesInFlight = MRHI_D3D12_FRAMES;
    if (features->bindlessSampling)
    {
        limits.heapSize = D3D12_HEAP_SIZE;
        limits.samplerHeapSize = D3D12_SAMPLER_HEAP_SIZE;
    }
    limits.multiviewViews = features->multiview ? D3D12_MAX_VIEW_INSTANCE_COUNT : 1;
    return limits;
}

static void LetGo(Held* held)
{
    for (uint32_t i = 0; i < held->count; ++i)
    {
        ID3D12Device_Release(held->devices[i]);
    }
    held->count = 0;
}

// DXGI's factory. One lists the cards and screens there were when it was
// made, so after a card or its driver changed it goes on naming a card that
// is gone: it is made again once it says it is no longer current, and stays
// where that fails. Open devices keep the one they were made with.
static IDXGIFactory4* CurrentFactory(D3d12Driver* driver)
{
    IDXGIFactory4* made = nullptr;
    if (!IDXGIFactory4_IsCurrent(driver->factory) &&
        SUCCEEDED(driver->api.createFactory(0, &IID_IDXGIFactory4, (void**)&made)))
    {
        IDXGIFactory4_Release(driver->factory);
        driver->factory = made;
    }
    return driver->factory;
}

static mrhiResult RequestAdapters(void* self, const mrhiDriverSearch* search, uint64_t tag)
{
    (void)search;
    D3d12Driver* driver = self;
    if (driver->pendingCount == driver->pendingLimit)
    {
        return mrhi_errorCapacity;
    }
    LetGo(&driver->held);
    driver->pending[driver->pendingCount++] =
        (mrhiDriverEvent){.tag = tag, .outcome = mrhi_success};
    return mrhi_success;
}

static size_t Poll(void* self, mrhiDriverEvent* events, size_t capacity)
{
    D3d12Driver* driver = self;
    size_t moved = driver->pendingCount < capacity ? driver->pendingCount : capacity;
    memcpy(events, driver->pending, moved * sizeof(mrhiDriverEvent));
    memmove(driver->pending, driver->pending + moved,
            (driver->pendingCount - moved) * sizeof(mrhiDriverEvent));
    driver->pendingCount -= (uint32_t)moved;
    return moved;
}

// Keeps a device the search has read, or releases it when there is no
// room.
static void Hold(Held* held, uint64_t handle, ID3D12Device* device)
{
    if (held->count == MOST_HELD)
    {
        ID3D12Device_Release(device);
        return;
    }
    held->handles[held->count] = handle;
    held->devices[held->count++] = device;
}

// The device held for an adapter, with a reference for the caller:
// nullptr when there is none, or when it was lost meanwhile.
static ID3D12Device* HeldFor(const Held* held, uint64_t handle)
{
    for (uint32_t i = 0; i < held->count; ++i)
    {
        if (held->handles[i] == handle &&
            ID3D12Device_GetDeviceRemovedReason(held->devices[i]) == S_OK)
        {
            ID3D12Device_AddRef(held->devices[i]);
            return held->devices[i];
        }
    }
    return nullptr;
}

// An adapter by its place in DXGI's order for a preference, which Windows
// has from its version 1803 on: false past the last.
MRHI_NODISCARD static bool AdapterAt(const D3d12Driver* driver, IDXGIFactory6* factory, UINT place,
                                     mrhiPowerPreference preference, IDXGIAdapter1** adapterOut)
{
    if (factory == nullptr || preference == mrhi_powerDefault)
    {
        return IDXGIFactory4_EnumAdapters1(driver->factory, place, adapterOut) == S_OK;
    }
    return IDXGIFactory6_EnumAdapterByGpuPreference(factory, place,
                                                    preference == mrhi_powerHigh
                                                        ? DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE
                                                        : DXGI_GPU_PREFERENCE_MINIMUM_POWER,
                                                    &IID_IDXGIAdapter1, (void**)adapterOut) == S_OK;
}

// Reads an adapter at the floor into its description, with a device that
// is held for it or made: false below the floor, told of as left out. The
// device stays held for a search that asks for a number of adapters.
MRHI_NODISCARD static bool Describe(D3d12Driver* driver, IDXGIAdapter1* adapter, UINT place,
                                    const mrhiDriverSearch* search, mrhiDriverAdapter* describedOut,
                                    mrhiDriverLeftOut* leftOut)
{
    DXGI_ADAPTER_DESC1 desc;
    if (FAILED(IDXGIAdapter1_GetDesc1(adapter, &desc)) ||
        (IsSoftware(&desc) && !search->allowSoftware))
    {
        return false;
    }
    const uint64_t handle = HandleOf(&desc, place);
    ID3D12Device* device = HeldFor(&driver->held, handle);
    bool held = device != nullptr;
    Lack lack = {0};
    device = held ? device : OpenDevice(driver, adapter, &lack);
    if (device == nullptr)
    {
        const mrhiAdapterInfo info = InfoOf(adapter, &desc, nullptr);
        mrhiLeaveOut(leftOut, &info, lack.reason, lack.result);
        return false;
    }
    mrhiFeatures features = FeaturesOf(device);
    features.presentTiming = DrivesDisplay(adapter, &desc);
    *describedOut = (mrhiDriverAdapter){
        .handle = handle,
        .info = InfoOf(adapter, &desc, device),
        .features = features,
        .limits = LimitsOf(&features),
        .mapsUploads = true,
    };
    if (search->most > 0 && !held)
    {
        Hold(&driver->held, handle, device);
    }
    else
    {
        ID3D12Device_Release(device);
    }
    return true;
}

// Lists the adapters at the floor, in DXGI's order for the preference, and
// no more than the search asks for where that order is known.
static size_t GetAdapters(void* self, const mrhiDriverSearch* search, mrhiDriverAdapter* adapters,
                          size_t capacity, mrhiDriverLeftOut* leftOut)
{
    D3d12Driver* driver = self;
    IDXGIFactory6* factory = nullptr;
    if (FAILED(IDXGIFactory4_QueryInterface(CurrentFactory(driver), &IID_IDXGIFactory6,
                                            (void**)&factory)))
    {
        factory = nullptr;
    }
    bool ordered = factory != nullptr || search->preference == mrhi_powerDefault;
    size_t stop = ordered && search->most > 0 ? search->most : SIZE_MAX;
    size_t found = 0;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; found < stop && AdapterAt(driver, factory, i, search->preference, &adapter);
         ++i)
    {
        mrhiDriverAdapter described;
        if (Describe(driver, adapter, i, search, &described, leftOut))
        {
            if (found < capacity)
            {
                adapters[found] = described;
            }
            ++found;
        }
        IDXGIAdapter1_Release(adapter);
    }
    if (factory != nullptr)
    {
        IDXGIFactory6_Release(factory);
    }
    return found;
}

// What the floor promises, with the features every device grants.
static void GetFormatCaps(const void* self, uint64_t adapter, mrhiFormat format,
                          mrhiFormatCaps* capsOut)
{
    (void)self;
    (void)adapter;
    *capsOut = mrhiGrantedFormatCaps(format, &s_floorFeatures);
}

static mrhiResult CreateSurface(void* self, const mrhiChain* source, const mrhiSurfaceDef* def,
                                uint64_t* handleOut)
{
    (void)self;
    (void)def;
    return mrhiD3d12CreateSurface(source, handleOut);
}

// A surface holds only its window, which the program keeps.
static void DestroySurface(void* self, uint64_t handle)
{
    (void)self;
    (void)handle;
}

// Every adapter presents to a window, through DXGI's compositor.
static void GetSurfaceCaps(const void* self, uint64_t surface, uint64_t adapter,
                           mrhiSurfaceCaps* capsOut)
{
    // The driver's own memory, const only in what the caller sees.
    D3d12Driver* driver = (D3d12Driver*)self;
    (void)adapter;
    mrhiD3d12SurfaceCaps(CurrentFactory(driver), surface, capsOut);
}

// The adapter an adapter handle names: nullptr when it is gone.
static IDXGIAdapter1* AdapterOf(D3d12Driver* driver, uint64_t handle)
{
    IDXGIFactory4* factory = CurrentFactory(driver);
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; IDXGIFactory4_EnumAdapters1(factory, i, &adapter) == S_OK; ++i)
    {
        DXGI_ADAPTER_DESC1 desc;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &desc)) && HandleOf(&desc, i) == handle)
        {
            return adapter;
        }
        IDXGIAdapter1_Release(adapter);
    }
    return nullptr;
}

// Opens the device at once and answers the opening at the next poll.
static mrhiResult CreateDevice(void* self, uint64_t adapter, const mrhiDeviceDef* def, uint64_t tag,
                               mrhiDeviceDriver* deviceOut, mrhiDeviceRefusal* refusalOut)
{
    D3d12Driver* driver = self;
    if (driver->pendingCount == driver->pendingLimit)
    {
        return mrhi_errorCapacity;
    }
    ID3D12Device* device = HeldFor(&driver->held, adapter);
    // A lost device goes before another is made on its adapter, and a
    // program that has opened one needs the rest no longer.
    LetGo(&driver->held);
    IDXGIAdapter1* found = device == nullptr ? AdapterOf(driver, adapter) : nullptr;
    // The answer for an adapter that is gone.
    HRESULT refused = DXGI_ERROR_NOT_FOUND;
    if (found != nullptr)
    {
        Lack lack;
        device = OpenDevice(driver, found, &lack);
        IDXGIAdapter1_Release(found);
        refused = lack.result;
    }
    if (device == nullptr)
    {
        mrhiRefusePart(refusalOut, mrhi_refusedOpen, 0, refused);
        return mrhiD3d12Refused(refused);
    }
    mrhiResult status = mrhiCreateD3d12Device(&def->allocator, &driver->api, driver->factory,
                                              device, def, deviceOut, refusalOut);
    if (status == mrhi_success)
    {
        driver->pending[driver->pendingCount++] =
            (mrhiDriverEvent){.tag = tag, .outcome = mrhi_success};
    }
    return status;
}

static void Destroy(void* self)
{
    D3d12Driver* driver = self;
    LetGo(&driver->held);
    IDXGIFactory4_Release(driver->factory);
    mrhiCloseD3d12(&driver->api);
    mrhiAllocator allocator = driver->allocator;
    mrhiRelease(&allocator, driver, driver->bytes, alignof(D3d12Driver));
}

static const mrhiInstanceDriverVtable s_vtable = {
    .spiVersion = MRHI_SPI_VERSION,
    .size = sizeof(mrhiInstanceDriverVtable),
    .requestAdapters = RequestAdapters,
    .poll = Poll,
    .getAdapters = GetAdapters,
    .getFormatCaps = GetFormatCaps,
    .createSurface = CreateSurface,
    .destroySurface = DestroySurface,
    .getSurfaceCaps = GetSurfaceCaps,
    .createDevice = CreateDevice,
    .destroy = Destroy,
};

mrhiResult mrhiCreateD3d12Driver(const mrhiAllocator* allocator, uint32_t pendingLimit,
                                 mrhiInstanceDriver* driverOut)
{
    *driverOut = (mrhiInstanceDriver){0};
    mrhiD3d12Api api;
    if (!mrhiOpenD3d12(&api))
    {
        return mrhi_success;
    }
    IDXGIFactory4* factory = nullptr;
    if (FAILED(api.createFactory(0, &IID_IDXGIFactory4, (void**)&factory)))
    {
        mrhiCloseD3d12(&api);
        return mrhi_success;
    }
    mrhiLayout layout = {.size = sizeof(D3d12Driver)};
    size_t pendingAt =
        mrhiLayoutAdd(&layout, pendingLimit, sizeof(mrhiDriverEvent), alignof(mrhiDriverEvent));
    D3d12Driver* driver =
        layout.overflow ? nullptr : mrhiAllocate(allocator, layout.size, alignof(D3d12Driver));
    if (driver == nullptr)
    {
        IDXGIFactory4_Release(factory);
        mrhiCloseD3d12(&api);
        return mrhi_errorCapacity;
    }
    *driver = (D3d12Driver){
        .allocator = *allocator,
        .bytes = layout.size,
        .api = api,
        .factory = factory,
        .pending = (mrhiDriverEvent*)((unsigned char*)driver + pendingAt),
        .pendingLimit = pendingLimit,
    };
    *driverOut = (mrhiInstanceDriver){.vtable = &s_vtable, .self = driver};
    return mrhi_success;
}
