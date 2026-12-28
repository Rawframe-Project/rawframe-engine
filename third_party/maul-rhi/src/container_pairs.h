// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A container's sampled pairs: which textures each entry reads through which
// samplers (docs/user/shader-container-format.md).

#ifndef MAUL_RHI_SRC_CONTAINER_PAIRS_H
#define MAUL_RHI_SRC_CONTAINER_PAIRS_H

#include "maul-rhi/shader.h"

#include <stdint.h>

// The bytes of an entry's and of a binding's record.
#define MRHI_ENTRY_BYTES   48
#define MRHI_BINDING_BYTES 24

// Whether a section of sampled pairs, 0 bytes for none, is well formed and
// holds no pair WebGPU refuses. The entries' and the bindings' records have been
// checked.
MRHI_NODISCARD bool mrhiAreSampledPairsValid(const uint8_t* pairs, uint64_t bytes,
                                             const uint8_t* entries, uint32_t entryCount,
                                             const uint8_t* bindings, uint32_t bindingCount);

#endif // MAUL_RHI_SRC_CONTAINER_PAIRS_H
