// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The size a driver gives its API for a vertex buffer. WebGPU reads the
// last element of a range that ends with the element's attributes, short
// of its stride. Vulkan and Direct3D 12 allow that too, as they bound what
// is read, but AMD's drivers for both count whole strides and read zeros.
// So on an AMD card the size is given with the last stride whole where the
// range holds the attributes of its element, and a vertex buffer is made
// with room for that past its end, which nothing reads. Metal is given no
// size, but its validation wants the buffer to hold the last stride whole,
// so every vertex buffer has the room there.

#ifndef MAUL_RHI_SRC_VERTEX_RANGE_H
#define MAUL_RHI_SRC_VERTEX_RANGE_H

#include "capabilities_core.h"

#include "maul-rhi/pipeline.h"

#include <stdint.h>

// The room past a vertex buffer's end: the largest stride WebGPU has every
// device take.
#define MRHI_VERTEX_ROOM_BYTES 2048

// AMD's PCI vendor id.
#define MRHI_VENDOR_AMD 0x1002u

// The room a device's vertex buffers are made with, 0 for none, and the
// bytes of the largest buffer it makes, which the room stays within.
typedef struct mrhiVertexRoom
{
    uint32_t bytes;
    uint64_t largest;
} mrhiVertexRoom;

// An element of a pipeline's vertex buffer: its stride, 0 where the size
// is given as it is, and the bytes its attributes reach.
typedef struct mrhiVertexElement
{
    uint16_t stride;
    uint16_t reach;
} mrhiVertexElement;

// The room a card's vertex buffers need on Vulkan and Direct3D 12.
static inline mrhiVertexRoom mrhiVertexRoomOf(uint32_t vendor, uint64_t largest)
{
    return (mrhiVertexRoom){
        .bytes = vendor == MRHI_VENDOR_AMD ? MRHI_VERTEX_ROOM_BYTES : 0,
        .largest = largest,
    };
}

// Fills the elements of a def's vertex buffers, zeroed before: those no
// larger than the room.
static inline void mrhiVertexElements(const mrhiGraphicsPipelineDef* def,
                                      const mrhiVertexRoom* room, mrhiVertexElement* elements)
{
    for (uint32_t i = 0; i < def->vertexBufferCount; ++i)
    {
        uint32_t stride = def->vertexBuffers[i].stride;
        elements[i].stride = stride <= room->bytes ? (uint16_t)stride : 0;
    }
    for (uint32_t i = 0; i < def->vertexAttributeCount; ++i)
    {
        const mrhiVertexAttribute* attribute = &def->vertexAttributes[i];
        uint32_t end = attribute->offset + mrhiGetVertexLayout(attribute->format).bytes;
        mrhiVertexElement* element = &elements[attribute->buffer];
        element->reach =
            element->stride != 0 && end > element->reach ? (uint16_t)end : element->reach;
    }
}

// The bytes a vertex buffer of a size is made with.
static inline uint64_t mrhiVertexBytes(uint64_t size, const mrhiVertexRoom* room)
{
    uint64_t left = size < room->largest ? room->largest - size : 0;
    return size + (left < room->bytes ? left : room->bytes);
}

// The size to give for a range of a vertex buffer made with some bytes,
// read as elements.
static inline uint64_t mrhiVertexRange(uint64_t offset, uint64_t bytes, uint64_t made,
                                       const mrhiVertexElement* element)
{
    uint64_t rest = element->stride > 0 ? bytes % element->stride : 0;
    if (rest == 0 || rest < element->reach)
    {
        return bytes;
    }
    uint64_t whole = bytes - rest + element->stride;
    return whole <= made - offset ? whole : bytes;
}

#endif // MAUL_RHI_SRC_VERTEX_RANGE_H
