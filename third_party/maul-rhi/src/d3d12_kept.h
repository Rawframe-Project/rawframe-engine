// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The views a D3D12 device's tables name, kept in a CPU-only descriptor
// heap that tables are copied from. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_KEPT_H
#define MAUL_RHI_SRC_D3D12_KEPT_H

#include "command.h"
#include "d3d12_api.h"

#include "maul-rhi/device.h"

// What a kept view is of: its resource's number, which the device gives
// no other, and the binding's offset, size and shape; and the last table
// that took it.
typedef struct mrhiD3d12KeptView
{
    uint64_t number;
    uint64_t offset;
    uint64_t size;
    uint64_t shape;
    uint64_t table;
} mrhiD3d12KeptView;

typedef struct mrhiD3d12KeptViews
{
    ID3D12DescriptorHeap* heap;
    D3D12_CPU_DESCRIPTOR_HANDLE start;
    UINT step;
    // The entries, in sets of a few that a view's hash chooses from; a
    // power of two of them. An entry of number 0 is free.
    mrhiD3d12KeptView* entries;
    uint32_t count;
    // The tables begun.
    uint64_t table;
} mrhiD3d12KeptViews;

// The entries a device of these budgets keeps.
uint32_t mrhiD3d12KeptCount(const mrhiDeviceBudgets* limits);

// Lays out the entries of a device, of that count, every one free: the
// memory comes from the program's allocator as it is, and may hold those
// of a device that ended, whose resources had the same numbers.
void mrhiD3d12LayKept(mrhiD3d12KeptViews* kept, mrhiD3d12KeptView* entries, uint32_t count);

// Makes the heap of the laid out entries: false when D3D12 makes none.
MRHI_NODISCARD bool mrhiD3d12OpenKept(mrhiD3d12KeptViews* kept, ID3D12Device* device,
                                      mrhiDeviceRefusal* refusal);
void mrhiD3d12CloseKept(mrhiD3d12KeptViews* kept);

// Begins a table: the views it finds stay as they are until the next.
void mrhiD3d12BeginKept(mrhiD3d12KeptViews* kept);

// Finds the view of a binding of the resource of a number: whether it is
// kept, with where it is. Where it is not, the caller writes it at the
// place given, or elsewhere when that is null, as the table under way
// uses every place the view could take.
MRHI_NODISCARD bool mrhiD3d12FindKept(mrhiD3d12KeptViews* kept, uint64_t number,
                                      const mrhiCommandBinding* binding,
                                      D3D12_CPU_DESCRIPTOR_HANDLE* atOut);

#endif // MAUL_RHI_SRC_D3D12_KEPT_H
