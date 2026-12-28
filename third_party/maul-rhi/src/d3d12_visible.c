// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 device's shader-visible heaps (d3d12_visible.h). D3D12 bounds one
// such heap, and a card's driver may bound the descriptors of all of them
// together without telling, so a device has one heap of each kind and not
// one a frame slot. Where the driver refuses a heap still, the frames get
// half as many places, and so on down to the floor: a frame that needs more
// than there are is refused, which is better than no device.
//
// Frames take views as they need them, each table the next in the ring, and
// a finished frame gives its own back, so one heavy frame may have most of
// them. Where the ring is full, the recording waits for the oldest frame
// and goes on.

#include "d3d12_visible.h"

#include "d3d12_refusal.h"
#include "d3d12_wait.h"
#include "invariant.h"

// The descriptors a heap of total leaves past regions: 0 when they fill it.
static uint32_t RoomPast(uint32_t total, uint64_t regions)
{
    return regions < total ? total - (uint32_t)regions : 0;
}

uint32_t mrhiD3d12VisibleViews(uint64_t wanted, uint32_t regions)
{
    uint32_t room = RoomPast(D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1, regions);
    return wanted < room ? (uint32_t)wanted : room;
}

uint32_t mrhiD3d12VisibleSamplers(uint32_t regions)
{
    return RoomPast(D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE, regions);
}

bool mrhiD3d12HeapsFit(uint32_t count, uint32_t entries, uint32_t samplers)
{
    return RoomPast(D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1,
                    (uint64_t)count * entries) >= MRHI_D3D12_VISIBLE_FLOOR &&
           RoomPast(D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE, (uint64_t)count * samplers) >=
               MRHI_D3D12_VISIBLE_FLOOR;
}

// Makes a heap of regions descriptors and the places past them, with half as
// many places as long as D3D12 refuses it, down to the floor: whether it
// made one.
MRHI_NODISCARD static bool Make(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
                                uint32_t regions, mrhiD3d12Places* places,
                                mrhiDeviceRefusal* refusal)
{
    for (;;)
    {
        const D3D12_DESCRIPTOR_HEAP_DESC desc = {
            .Type = type,
            .NumDescriptors = regions + places->capacity,
            .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
        };
        HRESULT result = ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap,
                                                           (void**)&places->heap);
        if (SUCCEEDED(result))
        {
            break;
        }
        places->heap = nullptr;
        // A refusal of more than the floor is none of the device's.
        if (places->capacity <= MRHI_D3D12_VISIBLE_FLOOR)
        {
            return mrhiD3d12Took(result, refusal, mrhi_refusedDescriptors, desc.NumDescriptors);
        }
        uint32_t half = places->capacity / 2;
        places->capacity = half > MRHI_D3D12_VISIBLE_FLOOR ? half : MRHI_D3D12_VISIBLE_FLOOR;
    }
    places->step = ID3D12Device_GetDescriptorHandleIncrementSize(device, type);
    (void)ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(places->heap, &places->cpu);
    (void)ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(places->heap, &places->gpu);
    places->cpu.ptr += (SIZE_T)places->step * regions;
    places->gpu.ptr += (UINT64)places->step * regions;
    return true;
}

bool mrhiD3d12OpenVisible(mrhiD3d12Visible* visible, ID3D12Device* device,
                          mrhiDeviceRefusal* refusal)
{
    bool made = Make(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, visible->viewRegions,
                     &visible->views.places, refusal) &&
                Make(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, visible->samplerRegions,
                     &visible->samplers, refusal);
    visible->samplerRuns.capacity = visible->samplers.capacity;
    return made;
}

static void Drop(mrhiD3d12Places* places)
{
    if (places->heap != nullptr)
    {
        ID3D12DescriptorHeap_Release(places->heap);
    }
    places->heap = nullptr;
}

void mrhiD3d12CloseVisible(mrhiD3d12Visible* visible)
{
    Drop(&visible->views.places);
    Drop(&visible->samplers);
}

void mrhiD3d12BeginViews(mrhiD3d12ViewRing* ring, uint64_t serial)
{
    if (ring->serial == serial)
    {
        // No list of the recording before ran.
        ring->next = ring->begun;
    }
    // The frame whose slot this one takes has finished, and those before it.
    while (ring->oldest + MRHI_D3D12_FRAMES <= serial)
    {
        ring->kept = ring->ends[ring->oldest % MRHI_D3D12_FRAMES];
        ++ring->oldest;
    }
    ring->serial = serial;
    ring->begun = ring->next;
}

void mrhiD3d12EndViews(mrhiD3d12ViewRing* ring)
{
    ring->ends[ring->serial % MRHI_D3D12_FRAMES] = ring->next;
}

bool mrhiD3d12TakeViews(mrhiD3d12ViewRing* ring, uint32_t count, uint32_t* firstOut)
{
    uint32_t capacity = ring->places.capacity;
    uint32_t at = (uint32_t)(ring->next % capacity);
    // A table lies in one piece: what is left before the end is passed over.
    uint64_t first = count <= capacity - at ? ring->next : ring->next + (capacity - at);
    while (first + count - ring->kept > capacity)
    {
        if (ring->oldest == ring->serial || !mrhiD3d12Await(ring->fence, ring->oldest, ring->event))
        {
            return false;
        }
        ring->kept = ring->ends[ring->oldest % MRHI_D3D12_FRAMES];
        ++ring->oldest;
    }
    ring->next = first + count;
    *firstOut = (uint32_t)(first % capacity);
    return true;
}

bool mrhiD3d12ViewsLeft(const mrhiD3d12ViewRing* ring, uint32_t count)
{
    return ring->next - ring->begun + count <= ring->places.capacity;
}

bool mrhiD3d12Shared(const mrhiD3d12Visible* visible)
{
    return visible->samplerRuns.taken > 0 ||
           visible->views.begun % visible->views.places.capacity != 0;
}

void mrhiD3d12EmptyVisible(mrhiD3d12Visible* visible)
{
    mrhiD3d12ViewRing* ring = &visible->views;
    // The next position that lies at the heap's start.
    uint32_t capacity = ring->places.capacity;
    ring->next = (ring->next + capacity - 1) / capacity * capacity;
    ring->begun = ring->next;
    ring->kept = ring->next;
    ring->oldest = ring->serial;
    mrhiD3d12ForgetSamplers(&visible->samplerRuns);
}
