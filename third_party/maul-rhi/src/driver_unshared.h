// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The shared texture functions of a driver that does not grant
// shared_textures, which the core therefore never calls: each driver
// that includes it puts them in its device vtable.

#ifndef MAUL_RHI_SRC_DRIVER_UNSHARED_H
#define MAUL_RHI_SRC_DRIVER_UNSHARED_H

#include "driver.h"

static mrhiResult ExportTexture(void* self, uint64_t texture, mrhiSharedTexture* sharedOut)
{
    (void)self;
    (void)texture;
    (void)sharedOut;
    return mrhi_errorUnsupported;
}

static mrhiResult ImportTexture(void* self, const mrhiSharedTexture* shared,
                                const mrhiTextureDef* def, uint64_t* handleOut)
{
    (void)self;
    (void)shared;
    (void)def;
    *handleOut = 0;
    return mrhi_errorUnsupported;
}

MRHI_NODISCARD static bool SharedReady(void* self, uint64_t texture, uint64_t value)
{
    (void)self;
    (void)texture;
    (void)value;
    return false;
}

#endif // MAUL_RHI_SRC_DRIVER_UNSHARED_H
