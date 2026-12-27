// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's tables, buffers, textures and query sets; views
// and samplers are in d3d12_view.c. Buffers and textures lie in the GPU's
// default memory, as the frame graph fills and reads them, placed in the
// device's heaps (d3d12_memory.c) or committed, and start in the common
// state. A buffer's size rounds up to 256 bytes, so that a uniform
// binding's constant buffer view, whose size D3D12 rounds up alike, stays
// inside it. A texture whose views see it in other formats, or a depth
// texture, which views read as a color format, is made in its typeless
// family.

#include "d3d12_resource.h"

#include "d3d12_names.h"
#include "d3d12_refusal.h"
#include "invariant.h"

#include <stdalign.h>
#include <string.h>

// The bytes D3D12 reads a constant buffer view in.
#define CONSTANT_BYTES 256

static const D3D12_HEAP_PROPERTIES s_defaultHeap = {.Type = D3D12_HEAP_TYPE_DEFAULT};

mrhiD3d12ObjectRoom mrhiD3d12PlanObjects(mrhiLayout* layout, const mrhiDeviceBudgets* limits)
{
    uint64_t slots = (uint64_t)limits->buffers + limits->textures + limits->views +
                     limits->samplers + limits->querySets + limits->heaps;
    return (mrhiD3d12ObjectRoom){
        .buffers = mrhiLayoutAdd(layout, limits->buffers, sizeof(mrhiD3d12Buffer),
                                 alignof(mrhiD3d12Buffer)),
        .textures = mrhiLayoutAdd(layout, limits->textures, sizeof(mrhiD3d12Texture),
                                  alignof(mrhiD3d12Texture)),
        .views =
            mrhiLayoutAdd(layout, limits->views, sizeof(mrhiD3d12View), alignof(mrhiD3d12View)),
        .samplers = mrhiLayoutAdd(layout, limits->samplers, sizeof(mrhiD3d12Sampler),
                                  alignof(mrhiD3d12Sampler)),
        .querySets = mrhiLayoutAdd(layout, limits->querySets, sizeof(mrhiD3d12QuerySet),
                                   alignof(mrhiD3d12QuerySet)),
        .slots = mrhiLayoutAdd(layout, (size_t)slots, sizeof(uint32_t), alignof(uint32_t)),
        .kept = mrhiLayoutAdd(layout, mrhiD3d12KeptCount(limits), sizeof(mrhiD3d12KeptView),
                              alignof(mrhiD3d12KeptView)),
        .memory = mrhiD3d12PlanMemory(layout, (uint64_t)limits->buffers + limits->textures),
    };
}

void mrhiD3d12LayObjects(mrhiD3d12Objects* objects, unsigned char* block,
                         const mrhiD3d12ObjectRoom* room, const mrhiDeviceBudgets* limits)
{
    objects->buffers = (mrhiD3d12Buffer*)(block + room->buffers);
    objects->textures = (mrhiD3d12Texture*)(block + room->textures);
    objects->views = (mrhiD3d12View*)(block + room->views);
    objects->samplers = (mrhiD3d12Sampler*)(block + room->samplers);
    // The memory comes from the program's allocator as it is, and may hold
    // the numbers of a device that ended.
    memset(objects->samplers, 0, limits->samplers * sizeof(*objects->samplers));
    objects->querySets = (mrhiD3d12QuerySet*)(block + room->querySets);
    uint32_t* next = (uint32_t*)(block + room->slots);
    next = mrhiD3d12InitSlots(&objects->bufferSlots, next, limits->buffers);
    next = mrhiD3d12InitSlots(&objects->textureSlots, next, limits->textures);
    next = mrhiD3d12InitSlots(&objects->viewSlots, next, limits->views);
    next = mrhiD3d12InitSlots(&objects->samplerSlots, next, limits->samplers);
    next = mrhiD3d12InitSlots(&objects->querySetSlots, next, limits->querySets);
    (void)mrhiD3d12InitSlots(&objects->heapSlots, next, limits->heaps);
    mrhiD3d12LayKept(&objects->kept, (mrhiD3d12KeptView*)(block + room->kept),
                     mrhiD3d12KeptCount(limits));
    mrhiD3d12LayMemory(&objects->memory, objects->device, block, &room->memory);
}

// A CPU-only descriptor heap of count descriptors, and where it starts.
static ID3D12DescriptorHeap* MakeHeap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
                                      uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE* startOut,
                                      mrhiDeviceRefusal* refusal)
{
    // At least one descriptor, which D3D12 requires of a heap.
    D3D12_DESCRIPTOR_HEAP_DESC desc = {.Type = type, .NumDescriptors = count > 0 ? count : 1};
    ID3D12DescriptorHeap* heap = nullptr;
    if (!mrhiD3d12Took(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap,
                                                         (void**)&heap),
                       refusal, mrhi_refusedDescriptors, desc.NumDescriptors))
    {
        return nullptr;
    }
    (void)ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap, startOut);
    return heap;
}

mrhiResult mrhiD3d12OpenObjects(mrhiD3d12Objects* objects, mrhiDeviceRefusal* refusal)
{
    ID3D12Device* device = objects->device;
    objects->viewHeap = MakeHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                 2 * objects->viewSlots.capacity, &objects->viewStart, refusal);
    objects->samplerHeap =
        MakeHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, objects->samplerSlots.capacity,
                 &objects->samplerStart, refusal);
    if (objects->viewHeap == nullptr || objects->samplerHeap == nullptr ||
        !mrhiD3d12OpenKept(&objects->kept, device, refusal))
    {
        mrhiD3d12CloseObjects(objects);
        return mrhi_errorCapacity;
    }
    objects->viewStep = ID3D12Device_GetDescriptorHandleIncrementSize(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    objects->samplerStep =
        ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    return mrhi_success;
}

void mrhiD3d12CloseObjects(mrhiD3d12Objects* objects)
{
    if (objects->viewHeap != nullptr)
    {
        ID3D12DescriptorHeap_Release(objects->viewHeap);
    }
    if (objects->samplerHeap != nullptr)
    {
        ID3D12DescriptorHeap_Release(objects->samplerHeap);
    }
    objects->viewHeap = nullptr;
    objects->samplerHeap = nullptr;
    mrhiD3d12CloseKept(&objects->kept);
    mrhiD3d12CloseMemory(&objects->memory);
}

// A committed resource in the default heap, shared with other devices
// or not: nullptr when D3D12 makes none.
static ID3D12Resource* CommitIn(const mrhiD3d12Objects* objects, const D3D12_RESOURCE_DESC* desc,
                                D3D12_HEAP_FLAGS flags, const char* label, size_t labelLength)
{
    ID3D12Resource* resource = nullptr;
    if (FAILED(ID3D12Device_CreateCommittedResource(objects->device, &s_defaultHeap, flags, desc,
                                                    D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                    &IID_ID3D12Resource, (void**)&resource)))
    {
        return nullptr;
    }
    mrhiD3d12Label((ID3D12Object*)resource, label, labelLength);
    return resource;
}

static ID3D12Resource* Commit(const mrhiD3d12Objects* objects, const D3D12_RESOURCE_DESC* desc,
                              const char* label, size_t labelLength)
{
    return CommitIn(objects, desc, D3D12_HEAP_FLAG_NONE, label, labelLength);
}

// A resource in the device's memory, placed in a range or committed.
static ID3D12Resource* Make(mrhiD3d12Objects* objects, const D3D12_RESOURCE_DESC* desc,
                            const char* label, size_t labelLength, mrhiD3d12Allocation* rangeOut)
{
    ID3D12Resource* resource = mrhiD3d12PlaceResource(&objects->memory, desc, rangeOut);
    if (resource == nullptr)
    {
        return Commit(objects, desc, label, labelLength);
    }
    mrhiD3d12Label((ID3D12Object*)resource, label, labelLength);
    return resource;
}

D3D12_RESOURCE_DESC mrhiD3d12DescribeBuffer(const mrhiD3d12Objects* objects,
                                            const mrhiBufferDef* def)
{
    uint64_t wanted = (def->usage & mrhi_bufferVertex) != 0
                          ? mrhiVertexBytes(def->size, &objects->vertexRoom)
                          : def->size;
    uint64_t size = (wanted + CONSTANT_BYTES - 1) & ~(uint64_t)(CONSTANT_BYTES - 1);
    return (D3D12_RESOURCE_DESC){
        .Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
        .Width = size > 0 ? size : CONSTANT_BYTES,
        .Height = 1,
        .DepthOrArraySize = 1,
        .MipLevels = 1,
        .SampleDesc = {.Count = 1},
        .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
        // Every buffer, so that a clear of it is ClearUnorderedAccessViewUint.
        .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
    };
}

mrhiResult mrhiD3d12CreateBuffer(mrhiD3d12Objects* objects, const mrhiBufferDef* def,
                                 uint64_t* handleOut)
{
    *handleOut = 0;
    uint32_t handle = mrhiD3d12TakeSlot(&objects->bufferSlots);
    if (handle == 0)
    {
        return mrhi_errorCapacity;
    }
    D3D12_RESOURCE_DESC desc = mrhiD3d12DescribeBuffer(objects, def);
    mrhiD3d12Allocation range;
    ID3D12Resource* resource = Make(objects, &desc, def->label, def->labelLength, &range);
    if (resource == nullptr)
    {
        mrhiD3d12GiveSlot(&objects->bufferSlots, handle);
        return mrhi_errorCapacity;
    }
    objects->buffers[handle - 1] = (mrhiD3d12Buffer){.resource = resource,
                                                     .number = ++objects->numbers,
                                                     .size = def->size,
                                                     .range = range,
                                                     .fresh = range.node != 0};
    *handleOut = handle;
    return mrhi_success;
}

MRHI_NODISCARD static bool IsDepth(mrhiFormat format)
{
    return format == mrhi_formatDepth32Float || format == mrhi_formatDepthStencil;
}

D3D12_RESOURCE_DESC mrhiD3d12DescribeTexture(const mrhiTextureDef* def)
{
    bool depth = IsDepth(def->format);
    bool views = false;
    for (int i = 0; i < MRHI_VIEW_FORMATS; ++i)
    {
        views = views || def->viewFormats[i] != mrhi_formatNone;
    }
    // Every depth texture takes a depth view, so that its first frame
    // clears it: D3D12 copies into a depth texture only whole
    // subresources at once, from a buffer as large.
    D3D12_RESOURCE_FLAGS flags =
        depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_NONE;
    if (!depth && (def->usage & mrhi_textureRenderTarget) != 0)
    {
        flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    }
    if ((def->usage & mrhi_textureStorage) != 0)
    {
        flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    }
    return (D3D12_RESOURCE_DESC){
        .Dimension = def->kind == mrhi_texture3d ? D3D12_RESOURCE_DIMENSION_TEXTURE3D
                                                 : D3D12_RESOURCE_DIMENSION_TEXTURE2D,
        .Width = def->width,
        .Height = def->height,
        .DepthOrArraySize = (UINT16)def->depthOrLayers,
        .MipLevels = (UINT16)def->mipLevels,
        .Format = depth || views ? mrhiD3d12Typeless(def->format) : mrhiD3d12Format(def->format),
        .SampleDesc = {.Count = def->sampleCount},
        .Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN,
        .Flags = flags,
    };
}

mrhiResult mrhiD3d12CreateTexture(mrhiD3d12Objects* objects, const mrhiTextureDef* def,
                                  uint64_t* handleOut)
{
    *handleOut = 0;
    uint32_t handle = mrhiD3d12TakeSlot(&objects->textureSlots);
    if (handle == 0)
    {
        return mrhi_errorCapacity;
    }
    // A shared texture is made in a shared heap, with a shared fence for
    // its timeline, which starts at 0, the maker's first turn.
    bool shared = (def->usage & mrhi_textureShared) != 0;
    D3D12_RESOURCE_DESC desc = mrhiD3d12DescribeTexture(def);
    mrhiD3d12Allocation range = {0};
    ID3D12Resource* resource =
        shared ? CommitIn(objects, &desc, D3D12_HEAP_FLAG_SHARED, def->label, def->labelLength)
               : Make(objects, &desc, def->label, def->labelLength, &range);
    ID3D12Fence* fence = nullptr;
    if (resource != nullptr && shared &&
        FAILED(ID3D12Device_CreateFence(objects->device, 0, D3D12_FENCE_FLAG_SHARED,
                                        &IID_ID3D12Fence, (void**)&fence)))
    {
        ID3D12Resource_Release(resource);
        resource = nullptr;
    }
    if (resource == nullptr)
    {
        mrhiD3d12GiveSlot(&objects->textureSlots, handle);
        return mrhi_errorCapacity;
    }
    *handleOut = mrhiD3d12HoldTexture(objects, handle, resource, def, fence);
    objects->textures[handle - 1].range = range;
    objects->textures[handle - 1].fresh = range.node != 0;
    return mrhi_success;
}

uint32_t mrhiD3d12HoldTexture(mrhiD3d12Objects* objects, uint32_t handle, ID3D12Resource* resource,
                              const mrhiTextureDef* def, ID3D12Fence* fence)
{
    mrhiD3d12Texture* texture = &objects->textures[handle - 1];
    *texture = (mrhiD3d12Texture){
        .resource = resource, .number = ++objects->numbers, .def = *def, .fence = fence};
    texture->def.label = nullptr;
    texture->def.labelLength = 0;
    return handle;
}

ID3D12Resource* mrhiD3d12PlaceTransient(const mrhiD3d12Objects* objects, ID3D12Heap* heap,
                                        const D3D12_RESOURCE_DESC* desc, uint64_t offset)
{
    ID3D12Resource* resource = nullptr;
    return SUCCEEDED(ID3D12Device_CreatePlacedResource(objects->device, heap, offset, desc,
                                                       D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                       &IID_ID3D12Resource, (void**)&resource))
               ? resource
               : nullptr;
}

ID3D12Resource* mrhiD3d12CommitTransient(const mrhiD3d12Objects* objects,
                                         const D3D12_RESOURCE_DESC* desc)
{
    return Commit(objects, desc, nullptr, 0);
}

ID3D12Resource* mrhiD3d12CommitBuffer(const mrhiD3d12Objects* objects, const mrhiBufferDef* def,
                                      mrhiDeviceRefusal* refusal)
{
    D3D12_RESOURCE_DESC desc = mrhiD3d12DescribeBuffer(objects, def);
    ID3D12Resource* resource = nullptr;
    HRESULT result = ID3D12Device_CreateCommittedResource(
        objects->device, &s_defaultHeap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
        nullptr, &IID_ID3D12Resource, (void**)&resource);
    if (FAILED(result))
    {
        if (refusal != nullptr)
        {
            mrhiRefusePart(refusal, mrhi_refusedMemory, def->size, result);
        }
        return nullptr;
    }
    mrhiD3d12Label((ID3D12Object*)resource, def->label, def->labelLength);
    return resource;
}

mrhiResult mrhiD3d12CreateQuerySet(mrhiD3d12Objects* objects, const mrhiQuerySetDef* def,
                                   uint64_t* handleOut)
{
    MRHI_ASSERT(def->count <= MRHI_D3D12_SET_QUERIES);
    static const D3D12_QUERY_HEAP_TYPE heapTypes[] = {
        [mrhi_queryOcclusion] = D3D12_QUERY_HEAP_TYPE_OCCLUSION,
        [mrhi_queryTimestamp] = D3D12_QUERY_HEAP_TYPE_TIMESTAMP,
        [mrhi_queryPipelineStatistics] = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS,
    };
    static const D3D12_QUERY_TYPE types[] = {
        [mrhi_queryOcclusion] = D3D12_QUERY_TYPE_BINARY_OCCLUSION,
        [mrhi_queryTimestamp] = D3D12_QUERY_TYPE_TIMESTAMP,
        [mrhi_queryPipelineStatistics] = D3D12_QUERY_TYPE_PIPELINE_STATISTICS,
    };
    // D3D12's record is Maul RHI's eleven counters in order.
    static_assert(sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS) ==
                      MRHI_STATISTICS_COUNTERS * sizeof(uint64_t),
                  "statistics resolve as D3D12 writes them");
    *handleOut = 0;
    uint32_t handle = mrhiD3d12TakeSlot(&objects->querySetSlots);
    if (handle == 0)
    {
        return mrhi_errorCapacity;
    }
    D3D12_QUERY_HEAP_DESC desc = {
        .Type = heapTypes[def->kind],
        .Count = def->count,
    };
    ID3D12QueryHeap* heap = nullptr;
    if (FAILED(ID3D12Device_CreateQueryHeap(objects->device, &desc, &IID_ID3D12QueryHeap,
                                            (void**)&heap)))
    {
        mrhiD3d12GiveSlot(&objects->querySetSlots, handle);
        return mrhi_errorCapacity;
    }
    mrhiD3d12Label((ID3D12Object*)heap, def->label, def->labelLength);
    objects->querySets[handle - 1] = (mrhiD3d12QuerySet){
        .heap = heap,
        .type = types[def->kind],
        .stride = mrhiQueryBytes(def->kind),
        .count = def->count,
    };
    *handleOut = handle;
    return mrhi_success;
}

void mrhiD3d12ReleaseObject(mrhiD3d12Objects* objects, mrhiD3d12Kind kind, uint64_t handle)
{
    MRHI_ASSERT(handle != 0);
    switch (kind)
    {
    case mrhiD3d12KindBuffer:
        ID3D12Resource_Release(objects->buffers[handle - 1].resource);
        mrhiD3d12GiveRange(&objects->memory, objects->buffers[handle - 1].range);
        mrhiD3d12GiveSlot(&objects->bufferSlots, handle);
        break;
    case mrhiD3d12KindTexture:
        ID3D12Resource_Release(objects->textures[handle - 1].resource);
        mrhiD3d12GiveRange(&objects->memory, objects->textures[handle - 1].range);
        if (objects->textures[handle - 1].fence != nullptr)
        {
            ID3D12Fence_Release(objects->textures[handle - 1].fence);
        }
        mrhiD3d12GiveSlot(&objects->textureSlots, handle);
        break;
    case mrhiD3d12KindQuerySet:
        ID3D12QueryHeap_Release(objects->querySets[handle - 1].heap);
        mrhiD3d12GiveSlot(&objects->querySetSlots, handle);
        break;
    case mrhiD3d12KindView:
        mrhiD3d12GiveSlot(&objects->viewSlots, handle);
        break;
    case mrhiD3d12KindHeap:
        mrhiD3d12GiveSlot(&objects->heapSlots, handle);
        break;
    default:
        mrhiD3d12GiveSlot(&objects->samplerSlots, handle);
        break;
    }
}

// What D3D12 says a resource takes in a heap.
static void MemoryOf(const mrhiD3d12Objects* objects, const D3D12_RESOURCE_DESC* desc,
                     uint64_t* bytesOut, uint64_t* alignmentOut)
{
    D3D12_RESOURCE_ALLOCATION_INFO info = {0};
    (void)ID3D12Device_GetResourceAllocationInfo(objects->device, &info, 0, 1, desc);
    *bytesOut = info.SizeInBytes;
    *alignmentOut = info.Alignment;
}

void mrhiD3d12TextureMemory(const mrhiD3d12Objects* objects, const mrhiTextureDef* def,
                            uint64_t* bytesOut, uint64_t* alignmentOut)
{
    D3D12_RESOURCE_DESC desc = mrhiD3d12DescribeTexture(def);
    MemoryOf(objects, &desc, bytesOut, alignmentOut);
}

void mrhiD3d12BufferMemory(const mrhiD3d12Objects* objects, const mrhiBufferDef* def,
                           uint64_t* bytesOut, uint64_t* alignmentOut)
{
    D3D12_RESOURCE_DESC desc = mrhiD3d12DescribeBuffer(objects, def);
    MemoryOf(objects, &desc, bytesOut, alignmentOut);
}
