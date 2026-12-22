// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's shared textures (d3d12_shared.h). The adapter is
// named by its LUID. An opened resource is checked against the
// description before it is taken: its dimension, size, format, one mip,
// layer and sample, and the bytes D3D12 says it takes. Between frames a
// shared texture rests in the common state, the only one another device
// may find it in (d3d12_barrier.c).

#include "d3d12_shared.h"

#include "d3d12_names.h"
#include "invariant.h"

#include <string.h>

// BCryptGenRandom, read from bcrypt.dll for each export, which is rare.
typedef LONG(WINAPI* GenRandom)(void* algorithm, PUCHAR bytes, ULONG count, ULONG flags);
#define SYSTEM_PREFERRED_RNG 0x00000002u

// An export's id from the system's random source: 0 when there is none.
static uint64_t DrawId(void)
{
    HMODULE library = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library == nullptr)
    {
        return 0;
    }
    FARPROC address = GetProcAddress(library, "BCryptGenRandom");
    GenRandom generate = nullptr;
    static_assert(sizeof(generate) == sizeof(address), "a function pointer");
    memcpy(&generate, &address, sizeof(generate));
    uint64_t id = 0;
    if (generate == nullptr || generate(nullptr, (PUCHAR)&id, sizeof(id), SYSTEM_PREFERRED_RNG) < 0)
    {
        id = 0;
    }
    FreeLibrary(library);
    return id;
}

// The adapter's identity in a description: its LUID, zeros after.
static void Identify(ID3D12Device* device, uint8_t adapterOut[MRHI_SHARED_ADAPTER_BYTES])
{
    LUID luid = {0};
    (void)ID3D12Device_GetAdapterLuid(device, &luid);
    static_assert(sizeof(luid) <= MRHI_SHARED_ADAPTER_BYTES, "a LUID fits");
    memset(adapterOut, 0, MRHI_SHARED_ADAPTER_BYTES);
    memcpy(adapterOut, &luid, sizeof(luid));
}

// The bytes D3D12 says a resource of a description takes.
static uint64_t BytesOf(ID3D12Device* device, const D3D12_RESOURCE_DESC* desc)
{
    D3D12_RESOURCE_ALLOCATION_INFO info = {0};
    (void)ID3D12Device_GetResourceAllocationInfo(device, &info, 0, 1, desc);
    return info.SizeInBytes;
}

mrhiResult mrhiD3d12ExportTexture(const mrhiD3d12Objects* objects, uint64_t texture,
                                  mrhiSharedTexture* sharedOut)
{
    const mrhiD3d12Texture* shared = &objects->textures[texture - 1];
    MRHI_ASSERT(shared->fence != nullptr);
    D3D12_RESOURCE_DESC desc = {0};
    (void)ID3D12Resource_GetDesc(shared->resource, &desc);
    uint64_t id = DrawId();
    HANDLE memory = nullptr;
    HANDLE timeline = nullptr;
    if (id == 0 || FAILED(ID3D12Device_CreateSharedHandle(objects->device,
                                                          (ID3D12DeviceChild*)shared->resource,
                                                          nullptr, GENERIC_ALL, nullptr, &memory)))
    {
        return mrhi_errorPlatform;
    }
    if (FAILED(ID3D12Device_CreateSharedHandle(objects->device, (ID3D12DeviceChild*)shared->fence,
                                               nullptr, GENERIC_ALL, nullptr, &timeline)))
    {
        CloseHandle(memory);
        return mrhi_errorPlatform;
    }
    Identify(objects->device, sharedOut->adapter);
    sharedOut->bytes = BytesOf(objects->device, &desc);
    sharedOut->memory = (uint64_t)(uintptr_t)memory;
    sharedOut->timeline = (uint64_t)(uintptr_t)timeline;
    sharedOut->id = id;
    return mrhi_success;
}

// The answer to an NT handle D3D12 would not open: mrhi_errorInvalid
// for one that names nothing D3D12 shares, mrhi_errorPlatform for
// another failure.
static mrhiResult Refused(HRESULT result)
{
    return result == E_INVALIDARG || result == E_HANDLE || result == E_NOINTERFACE
               ? mrhi_errorInvalid
               : mrhi_errorPlatform;
}

// Whether an opened resource is the texture the description and the def
// say, in the layout a maker's shared texture has and with no flag it
// lacks: other memory, such as a row-major texture shared across
// adapters, would be sampled as if it were one of this device's own.
MRHI_NODISCARD static bool IsDescribed(ID3D12Device* device, ID3D12Resource* resource,
                                       const mrhiSharedTexture* shared, const mrhiTextureDef* def)
{
    const D3D12_RESOURCE_FLAGS made =
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_RESOURCE_DESC desc = {0};
    (void)ID3D12Resource_GetDesc(resource, &desc);
    return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width == def->width &&
           desc.Height == def->height && desc.DepthOrArraySize == 1 && desc.MipLevels == 1 &&
           desc.SampleDesc.Count == 1 && desc.Format == mrhiD3d12Format(def->format) &&
           desc.Layout == D3D12_TEXTURE_LAYOUT_UNKNOWN && (desc.Flags & ~made) == 0 &&
           BytesOf(device, &desc) == shared->bytes;
}

mrhiResult mrhiD3d12ImportTexture(mrhiD3d12Objects* objects, const mrhiSharedTexture* shared,
                                  const mrhiTextureDef* def, uint64_t* handleOut)
{
    *handleOut = 0;
    uint8_t mine[MRHI_SHARED_ADAPTER_BYTES];
    Identify(objects->device, mine);
    if (memcmp(mine, shared->adapter, sizeof(mine)) != 0)
    {
        return mrhi_errorUnsupported;
    }
    ID3D12Resource* resource = nullptr;
    ID3D12Fence* fence = nullptr;
    HRESULT result = ID3D12Device_OpenSharedHandle(
        objects->device, (HANDLE)(uintptr_t)shared->memory, &IID_ID3D12Resource, (void**)&resource);
    if (SUCCEEDED(result))
    {
        result = ID3D12Device_OpenSharedHandle(objects->device, (HANDLE)(uintptr_t)shared->timeline,
                                               &IID_ID3D12Fence, (void**)&fence);
    }
    mrhiResult status = SUCCEEDED(result) ? mrhi_success : Refused(result);
    if (status == mrhi_success && !IsDescribed(objects->device, resource, shared, def))
    {
        status = mrhi_errorPlatform;
    }
    uint32_t handle = status == mrhi_success ? mrhiD3d12TakeSlot(&objects->textureSlots) : 0;
    if (status == mrhi_success && handle == 0)
    {
        status = mrhi_errorCapacity;
    }
    if (status != mrhi_success)
    {
        if (fence != nullptr)
        {
            ID3D12Fence_Release(fence);
        }
        if (resource != nullptr)
        {
            ID3D12Resource_Release(resource);
        }
        return status;
    }
    mrhiD3d12Label((ID3D12Object*)resource, def->label, def->labelLength);
    *handleOut = mrhiD3d12HoldTexture(objects, handle, resource, def, fence);
    return mrhi_success;
}

bool mrhiD3d12SharedReady(const mrhiD3d12Objects* objects, uint64_t texture, uint64_t value)
{
    ID3D12Fence* fence = objects->textures[texture - 1].fence;
    MRHI_ASSERT(fence != nullptr);
    return ID3D12Fence_GetCompletedValue(fence) == value;
}

bool mrhiD3d12SignalShared(const mrhiD3d12Objects* objects, ID3D12CommandQueue* queue,
                           const mrhiDriverFrame* frame)
{
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (resource->sharedSignal == 0)
        {
            continue;
        }
        ID3D12Fence* fence = objects->textures[resource->handle - 1].fence;
        MRHI_ASSERT(resource->kind == mrhiDriverDeviceTexture && fence != nullptr);
        if (FAILED(ID3D12CommandQueue_Signal(queue, fence, resource->sharedSignal)))
        {
            return false;
        }
    }
    return true;
}
