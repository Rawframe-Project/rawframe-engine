// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's shared textures: a committed resource in a shared
// heap and a shared fence, its timeline, each shared through an NT
// handle. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_SHARED_H
#define MAUL_RHI_SRC_D3D12_SHARED_H

#include "d3d12_resource.h"

// Describes a shared texture: its adapter's LUID, its memory's bytes and
// new NT handles to its resource and fence. mrhi_errorPlatform when
// D3D12 makes no handle.
mrhiResult mrhiD3d12ExportTexture(const mrhiD3d12Objects* objects, uint64_t texture,
                                  mrhiSharedTexture* sharedOut);

// Opens a texture another device shares: success with its handle;
// mrhi_errorUnsupported for another adapter's, mrhi_errorInvalid for a
// handle that names no shared resource or fence, mrhi_errorPlatform for
// a resource other than described or another failure, mrhi_errorMemory when
// D3D12 has none for it, and mrhi_errorCapacity when the table is full.
mrhiResult mrhiD3d12ImportTexture(mrhiD3d12Objects* objects, const mrhiSharedTexture* shared,
                                  const mrhiTextureDef* def, uint64_t* handleOut);

// Whether a shared texture's fence has reached a value.
MRHI_NODISCARD bool mrhiD3d12SharedReady(const mrhiD3d12Objects* objects, uint64_t texture,
                                         uint64_t value);

// Queues the signals of the frame's hand-overs on a queue after the
// frame's work: whether D3D12 took them.
MRHI_NODISCARD bool mrhiD3d12SignalShared(const mrhiD3d12Objects* objects,
                                          ID3D12CommandQueue* queue, const mrhiDriverFrame* frame);

#endif // MAUL_RHI_SRC_D3D12_SHARED_H
