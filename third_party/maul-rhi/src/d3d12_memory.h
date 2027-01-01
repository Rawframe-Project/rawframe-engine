// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 device's memory for its buffers and textures: two pools of
// heaps in the default memory, one of buffers and one of textures that
// are only sampled and copied (which resource heap tier 1 wants apart),
// with ranges handed out by TLSF, so that making a resource does not ask
// the system for memory. What is over half a heap, a target, a storage
// or multisampled texture, and what no heap could be made for is not
// placed: the caller commits it. Its bookkeeping lies in arrays the
// device sizes from its limits when it is made.

#ifndef MAUL_RHI_SRC_D3D12_MEMORY_H
#define MAUL_RHI_SRC_D3D12_MEMORY_H

#include "allocator.h"
#include "d3d12_api.h"
#include "tlsf.h"

#include "maul-rhi/device.h"

// The most heaps a program can have kept ahead: 32 GiB of 64 MiB each.
#define MRHI_D3D12_KEPT_HEAPS 512

// What a pool holds.
typedef enum mrhiD3d12Pool
{
    mrhiD3d12PoolBuffers,
    mrhiD3d12PoolTextures,
    mrhiD3d12PoolCount,
} mrhiD3d12Pool;

// Where a resource lies: its range's node, 0 for a committed one, and
// the range's pool.
typedef struct mrhiD3d12Allocation
{
    uint32_t node;
    mrhiD3d12Pool pool;
} mrhiD3d12Allocation;

// A heap, nullptr in an unused entry, and how many resources lie in it.
typedef struct mrhiD3d12Block
{
    ID3D12Heap* heap;
    uint32_t resources;
} mrhiD3d12Block;

// A pool: its free ranges, its heaps, how many of them hold nothing, how
// many it keeps even so, and the bytes its resources take.
typedef struct mrhiD3d12HeapPool
{
    mrhiTlsf ranges;
    uint32_t heaps;
    uint32_t empty;
    uint32_t keptHeaps;
    uint64_t usedBytes;
} mrhiD3d12HeapPool;

typedef struct mrhiD3d12Memory
{
    ID3D12Device* device;
    // The adapter that tells the memory's budget, nullptr where none does.
    IDXGIAdapter3* adapter;
    // The bytes of each heap.
    uint64_t heapBytes;
    mrhiD3d12HeapPool pools[mrhiD3d12PoolCount];
    // Both pools' heaps.
    mrhiD3d12Block* heaps;
    uint32_t heapCapacity;
    mrhiTlsfNodes nodes;
} mrhiD3d12Memory;

// Where the bookkeeping lies in a device's block.
typedef struct mrhiD3d12MemoryRoom
{
    size_t heaps;
    size_t nodes;
    uint32_t heapCount;
    uint32_t nodeCount;
} mrhiD3d12MemoryRoom;

// Adds what a device with room for some buffers and textures needs to its
// layout, and sets it up in its block, without a heap.
mrhiD3d12MemoryRoom mrhiD3d12PlanMemory(mrhiLayout* layout, uint64_t resources);
void mrhiD3d12LayMemory(mrhiD3d12Memory* memory, ID3D12Device* device, unsigned char* block,
                        const mrhiD3d12MemoryRoom* room);

// Sizes the heaps for an adapter's memory: 64 MiB, or an eighth of it
// where that is less.
void mrhiD3d12SizeHeaps(mrhiD3d12Memory* memory, uint64_t adapterBytes);

// Places a resource in the common state: nullptr where it takes memory of
// its own, as where D3D12 makes no heap for it or does not place it.
ID3D12Resource* mrhiD3d12PlaceResource(mrhiD3d12Memory* memory, const D3D12_RESOURCE_DESC* desc,
                                       mrhiD3d12Allocation* rangeOut);

// Gives the range of a released resource back, and its heap if that
// empties it and another of its pool is empty already: one empty heap
// stays, so that a program on the edge of a heap does not make one again
// and again, and so do those kept ahead. A committed one has none.
void mrhiD3d12GiveRange(mrhiD3d12Memory* memory, mrhiD3d12Allocation range);

// Has each pool hold heaps of at least some bytes from now on, as
// mrhiPlanBlocks settles it. What D3D12 says where it refuses one,
// mrhi_errorMemory where its budget ends and mrhi_errorCapacity where the
// bookkeeping does; what was made stays.
mrhiResult mrhiD3d12KeepHeaps(mrhiD3d12Memory* memory, const uint64_t bytes[mrhiD3d12PoolCount]);

// Fills in the budget, its use and the pools' bytes.
void mrhiD3d12ReportMemory(const mrhiD3d12Memory* memory, mrhiDeviceMemory* memoryOut);

// Releases every heap; the resources in them are gone.
void mrhiD3d12CloseMemory(mrhiD3d12Memory* memory);

#endif // MAUL_RHI_SRC_D3D12_MEMORY_H
