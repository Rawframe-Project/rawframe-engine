// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's barriers: the core's barriers of textures as
// transitions of their subresources, and buffers moved to the state
// each use needs, since the core's plan only orders a buffer's
// writes. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_BARRIER_H
#define MAUL_RHI_SRC_D3D12_BARRIER_H

#include "d3d12_state.h"

// The D3D12 state a texture is in for a resource state.
D3D12_RESOURCE_STATES mrhiD3d12TextureState(mrhiResourceState state);

// The D3D12 state a buffer is in for a resource state; the common state
// for one no buffer is in. A sealed buffer is in every read it allows.
D3D12_RESOURCE_STATES mrhiD3d12BufferState(mrhiResourceState state);

// The states a compute list takes, and whether it takes one.
#define MRHI_D3D12_COMPUTE_STATES                                                                  \
    (D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_UNORDERED_ACCESS |     \
     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT |     \
     D3D12_RESOURCE_STATE_COPY_DEST | D3D12_RESOURCE_STATE_COPY_SOURCE)
MRHI_NODISCARD bool mrhiD3d12ComputeTakes(D3D12_RESOURCE_STATES state);

// Moves the buffers a pass declares to the states it declares them in,
// since a heap may reach them unbound, and the shared textures, which
// rest in the common state, and records the moves with the barriers
// queued before them.
void mrhiD3d12UseDeclared(mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass);

// Moves only the shared textures a pass declares to the states it
// declares them in, for a native pass, which finds its textures in their
// accesses' states and its buffers where the plan left them, and records
// the moves with the barriers queued before them.
void mrhiD3d12UseShared(mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass);

// Queues the frame's barriers that come before a pass, or with a null id
// those at the frame's end.
void mrhiD3d12QueuePlanned(mrhiD3d12Recorder* recorder, mrhiPassId pass);

// Moves a frame's buffer, by slot plus one, to a state a use needs: to
// that state, or to the read states it holds and that one together. From
// the common state it queues no barrier, as D3D12 moves it by itself.
void mrhiD3d12Use(mrhiD3d12Recorder* recorder, uint32_t object, D3D12_RESOURCE_STATES needed);

// Whether a buffer is in a state a use needs, so that mrhiD3d12Use would do
// nothing.
MRHI_NODISCARD bool mrhiD3d12IsReady(const mrhiD3d12Recorder* recorder, uint32_t object,
                                     D3D12_RESOURCE_STATES needed);

// Queues a transition of a resource's subresource; and records the
// queued ones in one call, then the discards that wait for them.
void mrhiD3d12Transition(mrhiD3d12Recorder* recorder, ID3D12Resource* resource, UINT subresource,
                         D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
void mrhiD3d12FlushBarriers(mrhiD3d12Recorder* recorder);

// Orders a pass's dispatch after those before it, unless the core found
// that it may overlap them: a UAV barrier on every resource when the pass
// has dispatched, since D3D12 lets dispatches on a resource that stays in
// the unordered access state overlap.
void mrhiD3d12OrderDispatch(mrhiD3d12Recorder* recorder, const mrhiCommand* command);

#endif // MAUL_RHI_SRC_D3D12_BARRIER_H
