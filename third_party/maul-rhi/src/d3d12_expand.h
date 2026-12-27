// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The arguments the D3D12 driver writes for indirect work, in the
// slot's scratch buffer: those of a pass's indirect draws that read the
// vertex information, all written before the pass's first draw, and the
// checked counts of its indirect dispatches, all before its first
// dispatch. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_EXPAND_H
#define MAUL_RHI_SRC_D3D12_EXPAND_H

#include "command.h"
#include "d3d12_state.h"

// Has D3D12 make a kernel, unless it was asked before, from any thread: a
// call returns only once the kernel is made or refused, by itself or by
// another. One refused is not asked for again, since a try costs a compile,
// and a driver that fails on a program may do worse the next time. A frame
// reads the kernel without a lock, since the pipeline that needs it is ready
// only after this.
void mrhiD3d12MakeKernel(ID3D12Device* device, mrhiD3d12Kernel* kernel);

// Writes the arguments of every indirect draw in the pass whose pipeline
// reads the vertex information, each record after its base vertex and
// first instance, before the pass sets or draws anything. A pass never
// writes a buffer it reads arguments from, so they are final here.
void mrhiD3d12ExpandPass(mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass);

// Where in the scratch buffer the arguments of the pass's next such draw
// lie, or of the next draws of one type, one after another: asked once for
// each, in the pass's order.
uint64_t mrhiD3d12TakeExpanded(mrhiD3d12Recorder* recorder, const mrhiCommand* command,
                               uint32_t draws);

// Copies the counts of every indirect dispatch in the pass, before the
// pass sets anything, or zeros where one passes workgroupsPerDimension,
// since D3D12 leaves such a dispatch undefined, or where they pass
// 2^32 - 1 workgroups, or invocations, for a pipeline reading a
// flattened index. They are final here too.
void mrhiD3d12GuardPass(mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass);

// Where in the scratch buffer the counts of the pass's next indirect
// dispatch lie: asked once for each, in the pass's order.
uint64_t mrhiD3d12TakeGuarded(mrhiD3d12Recorder* recorder);

#endif // MAUL_RHI_SRC_D3D12_EXPAND_H
