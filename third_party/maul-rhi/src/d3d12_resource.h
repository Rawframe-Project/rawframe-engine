// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's objects: buffers, textures and query sets, each a D3D12 object in its
// table's slot, and views and samplers, whose slots are also their descriptors' in CPU-only
// descriptor heaps, copied to the GPU's heaps when bound. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_RESOURCE_H
#define MAUL_RHI_SRC_D3D12_RESOURCE_H

#include "allocator.h"
#include "d3d12_api.h"
#include "d3d12_kept.h"
#include "d3d12_memory.h"
#include "d3d12_slots.h"
#include "driver.h"
#include "vertex_range.h"

// A buffer, with a number the device gives no other resource. Its pointer
// alone would not do to know it by: D3D12 may give it again to a resource
// made after this one is gone. A placed one is fresh until the first frame
// submitted with it, which makes it the one its memory holds.
typedef struct mrhiD3d12Buffer
{
    ID3D12Resource* resource;
    uint64_t number;
    uint64_t size;
    mrhiD3d12Allocation range;
    bool fresh;
} mrhiD3d12Buffer;

// A texture, with its number and range as a buffer's, its def without its
// label, and a shared texture's timeline, a shared fence (nullptr for
// another texture).
typedef struct mrhiD3d12Texture
{
    ID3D12Resource* resource;
    uint64_t number;
    mrhiTextureDef def;
    ID3D12Fence* fence;
    mrhiD3d12Allocation range;
    bool fresh;
} mrhiD3d12Texture;

// A view: its texture's handle, its resolved def without its label,
// and whether its slot holds a shader resource view and an unordered
// access view.
typedef struct mrhiD3d12View
{
    uint64_t texture;
    mrhiViewDef def;
    bool read;
    bool write;
} mrhiD3d12View;

// The most queries a set has, and the words of a set's bits.
#define MRHI_D3D12_SET_QUERIES 4096
#define MRHI_D3D12_SET_WORDS   (MRHI_D3D12_SET_QUERIES / 64)

// A query set: its heap, the type its queries resolve as and the bytes
// each resolves to, its queries, and the queries a recording of a frame
// has written so far as it records.
typedef struct mrhiD3d12QuerySet
{
    ID3D12QueryHeap* heap;
    D3D12_QUERY_TYPE type;
    uint64_t stride;
    uint32_t count;
    uint64_t recording;
    uint64_t written[MRHI_D3D12_SET_WORDS];
} mrhiD3d12QuerySet;

// A sampler: its settings, and their number, which samplers of the same
// settings share and no others have, in all the device's life. A free slot
// keeps those it had, which stay true.
typedef struct mrhiD3d12Sampler
{
    uint64_t number;
    D3D12_SAMPLER_DESC desc;
} mrhiD3d12Sampler;

// What a handle names, for its release.
typedef enum mrhiD3d12Kind
{
    mrhiD3d12KindBuffer,
    mrhiD3d12KindTexture,
    mrhiD3d12KindView,
    mrhiD3d12KindSampler,
    mrhiD3d12KindQuerySet,
    // A heap (d3d12_heap.h), only its slot, which is its region.
    mrhiD3d12KindHeap,
    // A pipeline (d3d12_pipeline.h), which the frames retire too.
    mrhiD3d12KindPipeline,
} mrhiD3d12Kind;

// A device's objects: tables of each kind in the device's block, and
// the descriptor heaps of views and samplers, two descriptors a view
// slot (its shader resource view, then its unordered access view) and
// one a sampler slot.
typedef struct mrhiD3d12Objects
{
    ID3D12Device* device;
    ID3D12DescriptorHeap* viewHeap;
    ID3D12DescriptorHeap* samplerHeap;
    D3D12_CPU_DESCRIPTOR_HANDLE viewStart;
    D3D12_CPU_DESCRIPTOR_HANDLE samplerStart;
    UINT viewStep;
    UINT samplerStep;
    mrhiD3d12Buffer* buffers;
    mrhiD3d12Texture* textures;
    mrhiD3d12View* views;
    mrhiD3d12Sampler* samplers;
    mrhiD3d12QuerySet* querySets;
    mrhiD3d12Slots bufferSlots;
    mrhiD3d12Slots textureSlots;
    mrhiD3d12Slots viewSlots;
    mrhiD3d12Slots samplerSlots;
    mrhiD3d12Slots querySetSlots;
    mrhiD3d12Slots heapSlots;
    // The views tables name, kept for the tables after.
    mrhiD3d12KeptViews kept;
    // Where buffers and textures lie.
    mrhiD3d12Memory memory;
    // The numbers given to resources and to samplers' settings.
    uint64_t numbers;
    // The room past a vertex buffer's end (vertex_range.h).
    mrhiVertexRoom vertexRoom;
} mrhiD3d12Objects;

// Where the tables lie in a device's block.
typedef struct mrhiD3d12ObjectRoom
{
    size_t buffers;
    size_t textures;
    size_t views;
    size_t samplers;
    size_t querySets;
    size_t slots;
    size_t kept;
    mrhiD3d12MemoryRoom memory;
} mrhiD3d12ObjectRoom;

// Adds the tables a device's budgets need to its layout, and sets them
// up in its block, every slot free.
mrhiD3d12ObjectRoom mrhiD3d12PlanObjects(mrhiLayout* layout, const mrhiDeviceBudgets* limits);
void mrhiD3d12LayObjects(mrhiD3d12Objects* objects, unsigned char* block,
                         const mrhiD3d12ObjectRoom* room, const mrhiDeviceBudgets* limits);

// Makes the descriptor heaps of the laid out tables: success, or
// what D3D12 says when it makes one not.
mrhiResult mrhiD3d12OpenObjects(mrhiD3d12Objects* objects, mrhiDeviceRefusal* refusal);
void mrhiD3d12CloseObjects(mrhiD3d12Objects* objects);

// Each maker answers success with the handle, never zero, or
// mrhi_errorCapacity when the table is full, or what D3D12 says when it makes
// nothing.
mrhiResult mrhiD3d12CreateBuffer(mrhiD3d12Objects* objects, const mrhiBufferDef* def,
                                 uint64_t* handleOut);
mrhiResult mrhiD3d12CreateTexture(mrhiD3d12Objects* objects, const mrhiTextureDef* def,
                                  uint64_t* handleOut);
mrhiResult mrhiD3d12CreateView(mrhiD3d12Objects* objects, uint64_t texture, const mrhiViewDef* def,
                               uint64_t* handleOut);
mrhiResult mrhiD3d12CreateSampler(mrhiD3d12Objects* objects, const mrhiSamplerDef* def,
                                  uint64_t* handleOut);
mrhiResult mrhiD3d12CreateQuerySet(mrhiD3d12Objects* objects, const mrhiQuerySetDef* def,
                                   uint64_t* handleOut);
// What D3D12 makes a buffer or a texture from.
D3D12_RESOURCE_DESC mrhiD3d12DescribeBuffer(const mrhiD3d12Objects* objects,
                                            const mrhiBufferDef* def);
D3D12_RESOURCE_DESC mrhiD3d12DescribeTexture(const mrhiTextureDef* def);
// A frame's transient, placed in a heap at an offset, or committed, and
// a committed buffer of the driver's own, each in the common state
// without a table slot; the last keeps in refusal, nullptr for none, what
// D3D12 says as a device opens, and is nullptr when it makes none.
mrhiResult mrhiD3d12PlaceTransient(const mrhiD3d12Objects* objects, ID3D12Heap* heap,
                                   const D3D12_RESOURCE_DESC* desc, uint64_t offset,
                                   ID3D12Resource** resourceOut);
mrhiResult mrhiD3d12CommitTransient(const mrhiD3d12Objects* objects,
                                    const D3D12_RESOURCE_DESC* desc, ID3D12Resource** resourceOut);
ID3D12Resource* mrhiD3d12CommitBuffer(const mrhiD3d12Objects* objects, const mrhiBufferDef* def,
                                      mrhiDeviceRefusal* refusal);
void mrhiD3d12ReleaseObject(mrhiD3d12Objects* objects, mrhiD3d12Kind kind, uint64_t handle);

// Fills a texture's slot with a resource and its def, and a shared
// texture's fence: its handle.
uint32_t mrhiD3d12HoldTexture(mrhiD3d12Objects* objects, uint32_t handle, ID3D12Resource* resource,
                              const mrhiTextureDef* def, ID3D12Fence* fence);

// The CPU descriptors of a view (its shader resource view, or its
// unordered access view) and of a sampler.
D3D12_CPU_DESCRIPTOR_HANDLE mrhiD3d12ViewDescriptor(const mrhiD3d12Objects* objects, uint64_t view,
                                                    bool write);
D3D12_CPU_DESCRIPTOR_HANDLE mrhiD3d12SamplerDescriptor(const mrhiD3d12Objects* objects,
                                                       uint64_t sampler);

// A texture view's shader resource view, on a texture of that many
// samples, and its unordered access view.
D3D12_SHADER_RESOURCE_VIEW_DESC mrhiD3d12DescribeRead(const mrhiViewDef* def, uint32_t samples);
D3D12_UNORDERED_ACCESS_VIEW_DESC mrhiD3d12DescribeWrite(const mrhiViewDef* def);

// The bytes and alignment a texture or buffer takes in a D3D12 heap.
void mrhiD3d12TextureMemory(const mrhiD3d12Objects* objects, const mrhiTextureDef* def,
                            uint64_t* bytesOut, uint64_t* alignmentOut);
void mrhiD3d12BufferMemory(const mrhiD3d12Objects* objects, const mrhiBufferDef* def,
                           uint64_t* bytesOut, uint64_t* alignmentOut);

#endif // MAUL_RHI_SRC_D3D12_RESOURCE_H
