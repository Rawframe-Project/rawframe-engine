// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's guards ahead of a pass, in a compute encoder of the
// library's before the pass's own: counted multi-draws' records clamped
// to their counts, and indirect dispatches' counts guarded as WebGPU
// does. Both write into the frame's clamped buffer, which the pass then
// reads its indirect arguments from. Included by the driver's
// Objective-C files only.

#ifndef MAUL_RHI_SRC_METAL_GUARD_H
#define MAUL_RHI_SRC_METAL_GUARD_H

#include "metal_state.h"

// The bytes an indirect dispatch's guarded counts take.
#define MRHI_METAL_GUARDED_BYTES 12

// The bytes one record of a counted multi-draw takes.
uint64_t mrhiMetalRecordBytes(const mrhiCommand* command);

// The bytes a frame's counted multi-draws' records take
// clamped, and its indirect dispatches' counts guarded.
uint64_t mrhiMetalClampedBytes(const mrhiDriverFrame* frame);

// Clamps the records of the pass's counted multi-draws into the clamped
// buffer, in a compute encoder before the pass's render encoder, so that
// each record past its draw's count draws no instances. Metal orders the
// render encoder's indirect reads after the writes.
void mrhiMetalClampPass(const mrhiMetalEncoder* encoder);

// Guards the counts of the pass's indirect dispatches into the clamped
// buffer, in a compute encoder before the pass's own, as WebGPU's
// dispatchWorkgroupsIndirect does: zeros for a dispatch past the
// workgroup limit, which Metal leaves undefined, or past 2^32 - 1
// workgroups, or invocations, for a pipeline reading a flattened index,
// each dispatch's the last set before it. A pass never writes a
// buffer it reads counts from, so they are final here; Metal orders the
// pass's indirect reads after the writes.
void mrhiMetalGuardPass(const mrhiMetalEncoder* encoder);

#endif // MAUL_RHI_SRC_METAL_GUARD_H
