// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What a declared resource of a frame is made from, by which a driver that
// keeps its transients finds one for a later frame. Included by drivers'
// files only.

#ifndef MAUL_RHI_SRC_TRANSIENT_SHAPE_H
#define MAUL_RHI_SRC_TRANSIENT_SHAPE_H

#include "driver.h"

// A buffer's size and usage, or, with a size of 0, a texture's def
// without its label and with the usage its frame makes of it.
typedef struct mrhiTransientShape
{
    uint64_t size;
    uint32_t usage;
    mrhiTextureKind kind;
    mrhiFormat format;
    uint32_t width;
    uint32_t height;
    uint32_t depthOrLayers;
    uint32_t mipLevels;
    uint32_t sampleCount;
    mrhiFormat viewFormats[MRHI_VIEW_FORMATS];
} mrhiTransientShape;

// The shape of a declared buffer or texture.
mrhiTransientShape mrhiShapeOfTransient(const mrhiDriverResource* resource);

MRHI_NODISCARD bool mrhiIsSameShape(const mrhiTransientShape* a, const mrhiTransientShape* b);

#endif // MAUL_RHI_SRC_TRANSIENT_SHAPE_H
