// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's shared textures (metal_shared.m), on macOS: a
// texture on an IOSurface, and a second IOSurface of 8 bytes beside it
// whose first 8 bytes are its timeline, a 64-bit value both processes
// map. Each is shared through a mach port's send right, which the
// program moves by a mach message. Metal shares an MTLSharedEvent only
// through XPC, which plain data cannot carry, so the timeline is the
// library's own: the completion of the frame that hands a texture over
// moves it on (metal_lanes.h). Included by the driver's Objective-C
// files only.

#ifndef MAUL_RHI_SRC_METAL_SHARED_H
#define MAUL_RHI_SRC_METAL_SHARED_H

#include "driver.h"

#include <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>

// Whether the driver shares textures here: on macOS.
#if TARGET_OS_OSX
#define MRHI_METAL_SHARES true
#else
#define MRHI_METAL_SHARES false
#endif

// Makes a texture with mrhi_textureShared on a new IOSurface, its
// timeline at 0: success with its handle, mrhi_errorCapacity when there
// is no memory for either surface or the texture.
mrhiResult mrhiMetalMakeShared(id<MTLDevice> device, const mrhiTextureDef* def,
                               uint64_t* handleOut);

// Describes a shared texture: the device's registryID, the surface's
// bytes, new send rights to the two surfaces' mach ports, and an id from
// the system's random source. mrhi_errorPlatform when the system makes
// no port.
mrhiResult mrhiMetalExportShared(id<MTLDevice> device, uint64_t texture,
                                 mrhiSharedTexture* sharedOut);

// Opens a texture another device shares as a texture of the def: its
// handle, never zero. The ports stay the program's. mrhi_errorUnsupported
// for another device's, mrhi_errorInvalid for a port that names no
// surface, mrhi_errorPlatform for a surface other than described, and
// mrhi_errorCapacity when Metal makes no texture.
mrhiResult mrhiMetalImportShared(id<MTLDevice> device, const mrhiSharedTexture* shared,
                                 const mrhiTextureDef* def, uint64_t* handleOut);

// Whether a shared texture's timeline holds exactly a value.
MRHI_NODISCARD bool mrhiMetalSharedReady(uint64_t texture, uint64_t value);

// A texture's timeline surface, not retained again; NULL for a texture
// that is not shared.
IOSurfaceRef mrhiMetalTimelineOf(uint64_t texture);

#endif // MAUL_RHI_SRC_METAL_SHARED_H
