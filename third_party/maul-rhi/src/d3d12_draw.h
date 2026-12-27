// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's draws: dynamic state, draws and dispatches,
// direct and indirect, and occlusion queries. Included by the
// driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_DRAW_H
#define MAUL_RHI_SRC_D3D12_DRAW_H

#include "command.h"
#include "d3d12_state.h"

// Sets a viewport, scissor, blend constant or stencil reference from a
// command with its payload.
void mrhiD3d12SetState(const mrhiD3d12Recorder* recorder, const mrhiCommand* command);

// Records a draw or dispatch, but a single indirect draw.
void mrhiD3d12Draw(mrhiD3d12Recorder* recorder, const mrhiCommand* command);

// How many single indirect draws from a command on the list takes in one
// call, of the count that lie from it to the chunk's end: 0 for another
// command, else the draws of its type with nothing between them whose
// records follow one another.
MRHI_NODISCARD uint32_t mrhiD3d12RunOf(const mrhiD3d12Recorder* recorder,
                                       const mrhiCommand* command, uint32_t count);

// Records such a run of indirect draws. A call for each costs the
// processor and the GPU far more, most where the command signature sets
// the vertex information.
void mrhiD3d12DrawRun(mrhiD3d12Recorder* recorder, const mrhiCommand* command, uint32_t draws);

// Records an occlusion query's begin or end, or a resolve of queries.
void mrhiD3d12Query(mrhiD3d12Recorder* recorder, const mrhiCommand* command);

// Ends the queries a pass whose recording stopped short left open.
void mrhiD3d12EndQueries(mrhiD3d12Recorder* recorder);

// Writes the pass's timestamp at its start or its end, where it has one.
void mrhiD3d12PassTimestamp(const mrhiD3d12Recorder* recorder, bool end);

#endif // MAUL_RHI_SRC_D3D12_DRAW_H
