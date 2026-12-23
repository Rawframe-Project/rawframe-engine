// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The shapes of a frame's transients (transient_shape.h).

#include "transient_shape.h"

#include "invariant.h"

mrhiTransientShape mrhiShapeOfTransient(const mrhiDriverResource* resource)
{
    mrhiTransientShape shape = {.usage = resource->usage};
    if (resource->kind == mrhiDriverTransientBuffer)
    {
        MRHI_ASSERT(resource->size != 0);
        shape.size = resource->size;
        return shape;
    }
    MRHI_ASSERT(resource->kind == mrhiDriverTransientTexture);
    const mrhiTextureDef* def = resource->texture;
    shape.kind = def->kind;
    shape.format = def->format;
    shape.width = def->width;
    shape.height = def->height;
    shape.depthOrLayers = def->depthOrLayers;
    shape.mipLevels = def->mipLevels;
    shape.sampleCount = def->sampleCount;
    for (uint32_t i = 0; i < MRHI_VIEW_FORMATS; ++i)
    {
        shape.viewFormats[i] = def->viewFormats[i];
    }
    return shape;
}

bool mrhiIsSameShape(const mrhiTransientShape* a, const mrhiTransientShape* b)
{
    bool same = a->size == b->size && a->usage == b->usage && a->kind == b->kind &&
                a->format == b->format && a->width == b->width && a->height == b->height &&
                a->depthOrLayers == b->depthOrLayers && a->mipLevels == b->mipLevels &&
                a->sampleCount == b->sampleCount;
    for (uint32_t i = 0; i < MRHI_VIEW_FORMATS; ++i)
    {
        same = same && a->viewFormats[i] == b->viewFormats[i];
    }
    return same;
}
