// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's copies. Metal copies one slice of an array or cube
// texture at a time, so such a copy is a copy per layer, its images a
// stride apart in the buffer; a 3D texture's copy takes its depth at
// once. A depth and stencil texture's aspect is a blit option. An
// occlusion query's result is 8 bytes, as the contract's.

#include "metal_copy.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "metal_resource.h"

#include <string.h>

// A copy side's buffer: the frame's object, or for object 0 the staging
// buffer uploads read or the readback buffer readbacks write.
static id<MTLBuffer> BufferOf(const mrhiMetalEncoder* encoder, uint32_t object, bool readback)
{
    if (object == 0)
    {
        return readback ? encoder->readback : encoder->staging;
    }
    return encoder->objects[object - 1];
}

static const mrhiTextureDef* TextureOf(const mrhiMetalEncoder* encoder, uint32_t object)
{
    MRHI_ASSERT(object != 0 && object <= encoder->frame->resourceCount);
    return encoder->frame->resources[object - 1].texture;
}

static void Widen(mrhiMetalEncoder* encoder, uint64_t offset, uint64_t bytes)
{
    encoder->low = offset < encoder->low ? offset : encoder->low;
    encoder->high = offset + bytes > encoder->high ? offset + bytes : encoder->high;
}

// The option that picks one aspect of a depth and stencil texture.
static MTLBlitOption AspectOf(const mrhiTextureDef* def, uint8_t aspect)
{
    if (def->format != mrhi_formatDepthStencil)
    {
        return MTLBlitOptionNone;
    }
    return aspect == mrhi_aspectStencilOnly ? MTLBlitOptionStencilFromDepthStencil
                                            : MTLBlitOptionDepthFromDepthStencil;
}

// The bytes a copy into a buffer spans there, its last row only as long
// as the texels it holds.
static uint64_t SpanOf(const mrhiTextureDef* def, const mrhiCommandBufferSide* buffer,
                       const mrhiCommandTextureSide* texture, const mrhiCommand* command)
{
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    uint32_t texelBytes = mrhiGetFormatCopy(def->format, texture->aspect).bytes;
    MRHI_ASSERT(texelBytes > 0);
    uint64_t rows = (uint32_t)command->c / block.height;
    uint64_t rowBytes = (uint64_t)((uint32_t)command->b / block.width) * texelBytes;
    uint64_t depth = (uint32_t)command->d;
    return (uint64_t)buffer->bytesPerRow * buffer->rowsPerImage * (depth - 1) +
           (uint64_t)buffer->bytesPerRow * (rows - 1) + rowBytes;
}

static void CopyWithTexture(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    bool toTexture =
        command->type == mrhiCommandCopyBufferToTexture || command->type == mrhiCommandWriteTexture;
    bool readback = command->type == mrhiCommandReadTexture;
    mrhiCommandBufferSide buffer;
    mrhiCommandTextureSide texture;
    memcpy(&buffer, toTexture ? &command[1] : &command[2], sizeof(buffer));
    memcpy(&texture, toTexture ? &command[2] : &command[1], sizeof(texture));
    const mrhiTextureDef* def = TextureOf(encoder, texture.object);
    id<MTLTexture> image = encoder->objects[texture.object - 1];
    id<MTLBuffer> bytes = BufferOf(encoder, buffer.object, readback);
    bool volume = def->kind == mrhi_texture3d;
    uint32_t depth = (uint32_t)command->d;
    MTLSize size = MTLSizeMake((uint32_t)command->b, (uint32_t)command->c, volume ? depth : 1);
    // A layout of 0, for a copy of one row or one layer, is the copy's
    // own rows packed, as Metal takes no 0.
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    uint32_t rowBytes =
        (uint32_t)command->b / block.width * mrhiGetFormatCopy(def->format, texture.aspect).bytes;
    uint32_t pitch = buffer.bytesPerRow != 0 ? buffer.bytesPerRow : rowBytes;
    uint32_t rows =
        buffer.rowsPerImage != 0 ? buffer.rowsPerImage : (uint32_t)command->c / block.height;
    uint64_t imageBytes = (uint64_t)pitch * rows;
    MTLBlitOption option = AspectOf(def, texture.aspect);
    if (readback)
    {
        Widen(encoder, buffer.offset, SpanOf(def, &buffer, &texture, command));
    }
    for (uint32_t layer = 0; layer < (volume ? 1 : depth); ++layer)
    {
        NSUInteger slice = volume ? 0 : texture.z + layer;
        MTLOrigin origin = MTLOriginMake(texture.x, texture.y, volume ? texture.z : 0);
        NSUInteger offset = buffer.offset + layer * imageBytes;
        NSUInteger stride = volume ? imageBytes : 0;
        if (toTexture)
        {
            [encoder->blit copyFromBuffer:bytes
                             sourceOffset:offset
                        sourceBytesPerRow:pitch
                      sourceBytesPerImage:stride
                               sourceSize:size
                                toTexture:image
                         destinationSlice:slice
                         destinationLevel:texture.mip
                        destinationOrigin:origin
                                  options:option];
        }
        else
        {
            [encoder->blit copyFromTexture:image
                               sourceSlice:slice
                               sourceLevel:texture.mip
                              sourceOrigin:origin
                                sourceSize:size
                                  toBuffer:bytes
                         destinationOffset:offset
                    destinationBytesPerRow:pitch
                  destinationBytesPerImage:stride
                                   options:option];
        }
    }
}

static void CopyTexture(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    mrhiCommandTextureSide sides[2];
    memcpy(&sides[0], &command[1], sizeof(sides[0]));
    memcpy(&sides[1], &command[2], sizeof(sides[1]));
    id<MTLTexture> source = encoder->objects[sides[0].object - 1];
    id<MTLTexture> target = encoder->objects[sides[1].object - 1];
    bool volume = TextureOf(encoder, sides[0].object)->kind == mrhi_texture3d;
    uint32_t depth = (uint32_t)command->d;
    MTLSize size = MTLSizeMake((uint32_t)command->b, (uint32_t)command->c, volume ? depth : 1);
    for (uint32_t layer = 0; layer < (volume ? 1 : depth); ++layer)
    {
        [encoder->blit
              copyFromTexture:source
                  sourceSlice:volume ? 0 : sides[0].z + layer
                  sourceLevel:sides[0].mip
                 sourceOrigin:MTLOriginMake(sides[0].x, sides[0].y, volume ? sides[0].z : 0)
                   sourceSize:size
                    toTexture:target
             destinationSlice:volume ? 0 : sides[1].z + layer
             destinationLevel:sides[1].mip
            destinationOrigin:MTLOriginMake(sides[1].x, sides[1].y, volume ? sides[1].z : 0)];
    }
}

void mrhiMetalCopy(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    MRHI_ASSERT(encoder->blit != nil);
    switch (command->type)
    {
    case mrhiCommandCopyBuffer:
    case mrhiCommandWriteBuffer:
    case mrhiCommandReadBuffer:
    {
        mrhiCommandBufferSide sides[2];
        memcpy(&sides[0], &command[1], sizeof(sides[0]));
        memcpy(&sides[1], &command[2], sizeof(sides[1]));
        bool readback = command->type == mrhiCommandReadBuffer;
        if (readback)
        {
            Widen(encoder, sides[1].offset, command->b);
        }
        [encoder->blit copyFromBuffer:BufferOf(encoder, sides[0].object, false)
                         sourceOffset:sides[0].offset
                             toBuffer:BufferOf(encoder, sides[1].object, readback)
                    destinationOffset:sides[1].offset
                                 size:command->b];
        break;
    }
    case mrhiCommandCopyTexture:
        CopyTexture(encoder, command);
        break;
    case mrhiCommandClearBuffer:
        [encoder->blit fillBuffer:BufferOf(encoder, command->a, false)
                            range:NSMakeRange((NSUInteger)command->c, (NSUInteger)command->d)
                            value:command->b == mrhiClearOnes ? 0xFF : 0];
        break;
    default:
        CopyWithTexture(encoder, command);
        break;
    }
}

// Copies the device's zeros, or the set bytes `from` bytes into the same
// buffer, over a mip's layer or depth slice, in bands
// of as many rows of blocks as the zeros hold, which hold a row of the
// widest texture.
static void CopyZerosToMip(const mrhiMetalEncoder* encoder, id<MTLTexture> texture,
                           const mrhiTextureDef* def, NSUInteger from, uint32_t mip, uint32_t z)
{
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    bool volume = def->kind == mrhi_texture3d;
    uint32_t width = def->width >> mip > 0 ? def->width >> mip : 1;
    uint32_t height = def->height >> mip > 0 ? def->height >> mip : 1;
    uint32_t rowBytes = (width + block.width - 1) / block.width *
                        mrhiGetFormatCopy(def->format, mrhi_aspectAll).bytes;
    MRHI_ASSERT(rowBytes > 0 && rowBytes <= MRHI_METAL_ZERO_BYTES);
    uint32_t band = MRHI_METAL_ZERO_BYTES / rowBytes * block.height;
    for (uint32_t y = 0; y < height; y += band)
    {
        uint32_t h = height - y < band ? height - y : band;
        uint32_t rows = (h + block.height - 1) / block.height;
        [encoder->blit copyFromBuffer:encoder->zeros
                         sourceOffset:from
                    sourceBytesPerRow:rowBytes
                  sourceBytesPerImage:volume ? rowBytes * rows : 0
                           sourceSize:MTLSizeMake(width, h, 1)
                            toTexture:texture
                     destinationSlice:volume ? 0 : z
                     destinationLevel:mip
                    destinationOrigin:MTLOriginMake(0, y, volume ? z : 0)
                              options:MTLBlitOptionNone];
    }
}

void mrhiMetalCopyZeros(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    MRHI_ASSERT(encoder->blit != nil);
    const mrhiTextureDef* def = TextureOf(encoder, command->a);
    id<MTLTexture> texture = encoder->objects[command->a - 1];
    for (uint32_t mip = 0; mip < def->mipLevels; ++mip)
    {
        uint32_t depth = def->depthOrLayers >> mip > 0 ? def->depthOrLayers >> mip : 1;
        uint32_t slices = def->kind == mrhi_texture3d ? depth : def->depthOrLayers;
        for (uint32_t z = 0; z < slices; ++z)
        {
            CopyZerosToMip(encoder, texture, def,
                           command->b == mrhiClearOnes ? MRHI_METAL_ZERO_BYTES : 0, mip, z);
        }
    }
}

// Marks the queries of a timestamp set the frame's passes before the
// encoder's wrote.
static void Written(const mrhiMetalEncoder* encoder, uint64_t set, uint64_t* bits)
{
    const mrhiDriverFrame* frame = encoder->frame;
    for (const mrhiDriverPass* pass = frame->passes; pass != encoder->pass; ++pass)
    {
        if (pass->timestampSet != set)
        {
            continue;
        }
        const uint32_t ends[2] = {pass->timestampBegin, pass->timestampEnd};
        for (int i = 0; i < 2; ++i)
        {
            if (ends[i] != MRHI_NO_QUERY)
            {
                bits[ends[i] / 64] |= UINT64_C(1) << (ends[i] % 64);
            }
        }
    }
}

// Resolves a timestamp set's queries: a run the frame wrote from the
// counter sample buffer, a run it did not as zeros, since the buffer
// keeps the samples of frames before. The lanes have the resolve wait
// until the command buffers that wrote them have completed, before
// which Metal does not promise them written.
static void ResolveTimestamps(mrhiMetalEncoder* encoder, const mrhiCommand* command, uint32_t first,
                              uint32_t count)
{
    uint64_t bits[MRHI_MAX_QUERY_SET_QUERIES / 64] = {0};
    Written(encoder, command->b, bits);
    id<MTLCounterSampleBuffer> samples = mrhiMetalObject(command->b);
    id<MTLBuffer> destination = encoder->objects[command->a - 1];
    uint32_t run = first;
    while (run < first + count)
    {
        bool written = (bits[run / 64] >> (run % 64)) & 1;
        uint32_t end = run + 1;
        while (end < first + count && (((bits[end / 64] >> (end % 64)) & 1) != 0) == written)
        {
            ++end;
        }
        NSUInteger offset = (NSUInteger)(command->d + (uint64_t)(run - first) * 8);
        if (written)
        {
            [encoder->blit resolveCounters:samples
                                   inRange:NSMakeRange(run, end - run)
                         destinationBuffer:destination
                         destinationOffset:offset];
        }
        else
        {
            [encoder->blit fillBuffer:destination
                                range:NSMakeRange(offset, (NSUInteger)(end - run) * 8)
                                value:0];
        }
        run = end;
    }
}

void mrhiMetalResolve(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    MRHI_ASSERT(encoder->blit != nil);
    uint32_t first = (uint32_t)command->c;
    uint32_t count = (uint32_t)(command->c >> 32);
    if (mrhiMetalIsTimestamps(command->b))
    {
        ResolveTimestamps(encoder, command, first, count);
        return;
    }
    [encoder->blit copyFromBuffer:mrhiMetalObject(command->b)
                     sourceOffset:(NSUInteger)first * 8
                         toBuffer:encoder->objects[command->a - 1]
                destinationOffset:command->d
                             size:(NSUInteger)count * 8];
}
