// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The arguments the D3D12 driver writes for indirect work, in the
// slot's scratch buffer: those of a pass's indirect draws that read the
// vertex information, all written before the pass's first draw, and the
// room a guarded dispatch takes. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_EXPAND_H
#define MAUL_RHI_SRC_D3D12_EXPAND_H

#include "command.h"
#include "d3d12_state.h"

// Writes the arguments of every indirect draw in the pass whose pipeline
// reads the vertex information, each record after its base vertex and
// first instance, before the pass sets or draws anything. A pass never
// writes a buffer it reads arguments from, so they are final here.
void mrhiD3d12ExpandPass(mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass);

// Where in the scratch buffer the arguments of the pass's next such draw
// lie: asked once for each, in the pass's order.
uint64_t mrhiD3d12TakeExpanded(mrhiD3d12Recorder* recorder, const mrhiCommand* command);

// Takes bytes of the slot's scratch buffer, making it at its first use:
// false, failing the frame, when it cannot.
MRHI_NODISCARD bool mrhiD3d12TakeScratch(mrhiD3d12Recorder* recorder, uint64_t bytes,
                                         uint64_t* offsetOut);

// Queues the scratch buffer's transition to a state it is not in.
void mrhiD3d12MoveScratch(mrhiD3d12Recorder* recorder, D3D12_RESOURCE_STATES state);

#endif // MAUL_RHI_SRC_D3D12_EXPAND_H
