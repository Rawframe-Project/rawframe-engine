// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's bindings: a pass's kept bindings, root block, buffer
// sizes and heap, applied to its open encoder through the pipeline's map.
// Included by the driver's Objective-C files only.

#ifndef MAUL_RHI_SRC_METAL_BIND_H
#define MAUL_RHI_SRC_METAL_BIND_H

#include "metal_state.h"

// Keeps a table's bindings from a bind command and its payload.
void mrhiMetalBind(mrhiMetalEncoder* encoder, const mrhiCommand* command);

// Applies the bindings, the root block, the buffer sizes and the heap
// through the pipeline's map, when anything changed.
void mrhiMetalFlush(mrhiMetalEncoder* encoder);

// Names to a heap pass's new encoder the resources it declares that a
// heap may reach: shaders reach heap entries through no binding that
// Metal sees.
void mrhiMetalUseDeclared(const mrhiMetalEncoder* encoder);

#endif // MAUL_RHI_SRC_METAL_BIND_H
