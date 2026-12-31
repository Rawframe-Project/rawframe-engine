// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 frame slot's transients: the heaps the core's plan places them
// in, the resources the slot's running frame made, and those of its
// frames before, kept to be used again. Included by the driver's files
// only.

#ifndef MAUL_RHI_SRC_D3D12_TRANSIENT_H
#define MAUL_RHI_SRC_D3D12_TRANSIENT_H

#include "d3d12_state.h"
#include "transient_blocks.h"

// A transient, with its number as a buffer's (d3d12_resource.h): what it
// was made from and the block it lies in, by which a later frame knows it,
// the state a texture was left in whole, whether a later frame may use
// it, whether another transient of its frame lay over its bytes (none
// where it was not placed), whether the slot's last frame left it unused,
// when one last used it, and the
// frame slot of the one placed before it, plus 1, while they are compared.
typedef struct mrhiD3d12Transient
{
    ID3D12Resource* resource;
    uint64_t number;
    D3D12_RESOURCE_DESC desc;
    uint64_t offset;
    uint64_t bytes;
    uint32_t block;
    D3D12_RESOURCE_STATES state;
    bool idle;
    uint64_t usedNs;
    uint32_t before;
    bool keep;
    bool shared;
} mrhiD3d12Transient;

typedef struct mrhiD3d12Transients
{
    // The blocks they are placed in, each with its heap and whether a frame
    // was placed in it before, and whether the heaps take multisampled
    // textures.
    mrhiFrameBlocks blocks;
    ID3D12Heap* heaps[MRHI_FRAME_BLOCKS];
    bool heapsUsed[MRHI_FRAME_BLOCKS];
    bool samples;
    // The host's clock as the slot's last frame took its transients.
    uint64_t nowNs;
    // The frame's, by frame slot, null where it has none. Where each lay
    // stays there after the frame, for placedCount slots, so that a frame
    // placed the same knows which of its transients share memory.
    mrhiD3d12Transient* used;
    uint32_t usedCount;
    uint32_t placedCount;
    // Those kept, in the order of their last use, the last frame's last and
    // in its order, from next on; a
    // frame like it finds each where it looks first. Both tables have a
    // place for each resource a frame may have.
    mrhiD3d12Transient* kept;
    uint32_t keptCount;
    uint32_t next;
    uint32_t limit;
} mrhiD3d12Transients;

// Gives each of a frame's transients that a pass uses its resource, in
// the table by frame slot: a kept one made the same at the same place,
// or a new one, placed where the core put it when placing, else
// committed. The table's entries are set and hold no transient's
// resource yet. False when D3D12 makes one not, with those taken still
// in the set.
MRHI_NODISCARD bool mrhiD3d12TakeTransients(mrhiD3d12Transients* set, mrhiD3d12Objects* objects,
                                            const mrhiDriverFrame* frame, bool placing,
                                            mrhiD3d12Object* table);

// Notes the states a frame submitted leaves its transients in, from its
// table, which the next frame's submit takes.
void mrhiD3d12NoteTransients(mrhiD3d12Transients* set, const mrhiD3d12Object* table);

// Keeps a finished frame's transients for the slot's next frame, and
// releases those that cannot be used again or went unused too long.
void mrhiD3d12KeepTransients(mrhiD3d12Transients* set);

// Releases the transients of a frame that did not run, or did in part
// and finished.
void mrhiD3d12DropTransients(mrhiD3d12Transients* set);

// Releases every transient and the heaps.
void mrhiD3d12CloseTransients(mrhiD3d12Transients* set);

#endif // MAUL_RHI_SRC_D3D12_TRANSIENT_H
