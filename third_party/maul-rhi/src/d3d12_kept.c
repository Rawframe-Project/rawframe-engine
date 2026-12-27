// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 device's kept views (d3d12_kept.h). Writing a view costs the
// CPU ten to twenty times what copying one does, and a frame's tables name
// the same few again and again. D3D12 takes what a copy reads at the call,
// so a view may be given up as soon as its table is copied, with no frame
// to wait for.
//
// A view is found by its resource's number, never by the pointer, which
// may come back for another resource. So nothing is told when a resource
// goes: its views are never found again, and give way to others.

#include "d3d12_kept.h"

#include "d3d12_refusal.h"
#include "invariant.h"

#include <string.h>

// The entries a view's hash chooses from.
#define WAYS 4u
// The most entries, which hold the views of a frame many times the size of
// a game's.
#define MOST 4096u

uint32_t mrhiD3d12KeptCount(const mrhiDeviceBudgets* limits)
{
    uint64_t resources = (uint64_t)limits->buffers + limits->textures;
    uint32_t count = WAYS;
    while (count < resources && count < MOST)
    {
        count *= 2;
    }
    return count;
}

void mrhiD3d12LayKept(mrhiD3d12KeptViews* kept, mrhiD3d12KeptView* entries, uint32_t count)
{
    memset(entries, 0, count * sizeof(*entries));
    *kept = (mrhiD3d12KeptViews){.entries = entries, .count = count};
}

bool mrhiD3d12OpenKept(mrhiD3d12KeptViews* kept, ID3D12Device* device, mrhiDeviceRefusal* refusal)
{
    const D3D12_DESCRIPTOR_HEAP_DESC desc = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                             .NumDescriptors = kept->count};
    if (!mrhiD3d12Took(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap,
                                                         (void**)&kept->heap),
                       refusal, mrhi_refusedDescriptors, kept->count))
    {
        kept->heap = nullptr;
        return false;
    }
    (void)ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(kept->heap, &kept->start);
    kept->step = ID3D12Device_GetDescriptorHandleIncrementSize(device, desc.Type);
    return true;
}

void mrhiD3d12CloseKept(mrhiD3d12KeptViews* kept)
{
    if (kept->heap != nullptr)
    {
        ID3D12DescriptorHeap_Release(kept->heap);
        kept->heap = nullptr;
    }
}

void mrhiD3d12BeginKept(mrhiD3d12KeptViews* kept)
{
    ++kept->table;
}

static uint64_t Mix(uint64_t hash, uint64_t value)
{
    hash = (hash ^ value) * UINT64_C(0x9E3779B97F4A7C15);
    return hash ^ (hash >> 32);
}

bool mrhiD3d12FindKept(mrhiD3d12KeptViews* kept, uint64_t number, const mrhiCommandBinding* binding,
                       D3D12_CPU_DESCRIPTOR_HANDLE* atOut)
{
    MRHI_ASSERT(number != 0);
    const mrhiD3d12KeptView wanted = {
        .number = number,
        .offset = binding->offset,
        .size = binding->size,
        .shape = (uint64_t)binding->viewFormat | (uint64_t)binding->viewKind << 16 |
                 (uint64_t)binding->aspect << 24 | (uint64_t)binding->baseMip << 32 |
                 (uint64_t)binding->mipCount << 40 | (uint64_t)binding->kind << 48,
        .table = kept->table,
    };
    uint64_t hash = Mix(Mix(Mix(Mix(0, number), wanted.offset), wanted.size), wanted.shape);
    uint32_t first = (uint32_t)hash & (kept->count - 1) & ~(WAYS - 1);
    uint32_t oldest = first;
    for (uint32_t i = first; i < first + WAYS; ++i)
    {
        mrhiD3d12KeptView* entry = &kept->entries[i];
        if (entry->number == wanted.number && entry->offset == wanted.offset &&
            entry->size == wanted.size && entry->shape == wanted.shape)
        {
            entry->table = kept->table;
            atOut->ptr = kept->start.ptr + (SIZE_T)kept->step * i;
            return true;
        }
        oldest = entry->table < kept->entries[oldest].table ? i : oldest;
    }
    // A view this table takes is still to be copied.
    if (kept->entries[oldest].table == kept->table)
    {
        atOut->ptr = 0;
        return false;
    }
    kept->entries[oldest] = wanted;
    atOut->ptr = kept->start.ptr + (SIZE_T)kept->step * oldest;
    return false;
}
