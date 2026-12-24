// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's bindings. A pass's bindings, root block and buffer
// sizes are kept as the stream sets them and applied before each draw or
// dispatch, through the pipeline's map, so their order against the
// pipeline does not matter. A texture binding is a view of its texture
// unless it sees the whole of it as it is. A heap pass binds its heap's
// buffer at the pipeline's heap indices, and each of its encoders names
// to Metal the resources the pass declares, which its shaders reach
// through heap entries Metal does not see. Vertex buffers lie at the
// vertex stage's highest indices and are placed last, those the pipeline
// reads, since its own buffers may take the index of another.

#include "metal_bind.h"

#include "invariant.h"
#include "metal_names.h"
#include "metal_resource.h"

#include <string.h>

// The declared resources a heap pass's encoder names to Metal at once.
#define USE_BATCH 32

// Names a batch of declared resources to an encoder with their usage, so
// that Metal keeps them resident and orders the pass's work against
// theirs, as it does for bound ones.
static void UseBatch(const mrhiMetalEncoder* encoder, const id* objects, uint32_t count, bool write)
{
    MTLResourceUsage usage = MTLResourceUsageRead | (write ? MTLResourceUsageWrite : 0);
    if (encoder->compute != nil)
    {
        [encoder->compute useResources:objects count:count usage:usage];
    }
    else
    {
        [encoder->render useResources:objects
                                count:count
                                usage:usage
                               stages:MTLRenderStageVertex | MTLRenderStageFragment];
    }
}

void mrhiMetalUseDeclared(const mrhiMetalEncoder* encoder)
{
    const mrhiDriverPass* pass = encoder->pass;
    if (pass->heap == 0)
    {
        return;
    }
    id batches[2][USE_BATCH];
    uint32_t counts[2] = {0, 0};
    for (uint32_t i = 0; i < pass->accessCount; ++i)
    {
        mrhiResourceState state = pass->accesses[i].state;
        bool write = state == mrhi_stateStorageWrite || state == mrhi_stateStorageReadWrite;
        id object = encoder->objects[pass->accesses[i].resource - 1];
        if ((!write && state != mrhi_stateSampled && state != mrhi_stateStorageRead) ||
            object == nil)
        {
            continue;
        }
        batches[write][counts[write]++] = object;
        if (counts[write] == USE_BATCH)
        {
            UseBatch(encoder, batches[write], USE_BATCH, write);
            counts[write] = 0;
        }
    }
    for (int write = 0; write < 2; ++write)
    {
        if (counts[write] > 0)
        {
            UseBatch(encoder, batches[write], counts[write], write == 1);
        }
    }
}

// The texture a binding sees: the texture itself when the binding sees
// all of it as it is, otherwise a view the frame's pool releases.
static id<MTLTexture> ViewOf(id<MTLTexture> texture, const mrhiCommandBinding* binding)
{
    MTLPixelFormat format =
        mrhiMetalAspectFormat(mrhiMetalFormat(binding->viewFormat), binding->aspect);
    MTLTextureType type = mrhiMetalTextureType(binding->viewKind, (uint32_t)texture.sampleCount);
    NSRange levels = NSMakeRange(binding->baseMip, binding->mipCount);
    NSRange slices = NSMakeRange((NSUInteger)binding->offset, (NSUInteger)binding->size);
    bool cube =
        texture.textureType == MTLTextureTypeCube || texture.textureType == MTLTextureTypeCubeArray;
    NSUInteger all = texture.arrayLength * (cube ? 6 : 1);
    if (format == texture.pixelFormat && type == texture.textureType && levels.location == 0 &&
        levels.length == texture.mipmapLevelCount && slices.location == 0 && slices.length == all)
    {
        return texture;
    }
    return [[texture newTextureViewWithPixelFormat:format
                                       textureType:type
                                            levels:levels
                                            slices:slices] autorelease];
}

static mrhiMetalBound BoundOf(const mrhiMetalEncoder* encoder, const mrhiCommandBinding* binding)
{
    mrhiMetalBound bound = {.slot = binding->slot, .kind = binding->kind};
    switch (binding->kind)
    {
    case mrhi_bindingUniformBuffer:
    case mrhi_bindingStorageBuffer:
    case mrhi_bindingReadOnlyStorageBuffer:
        bound.object = encoder->objects[binding->object - 1];
        bound.offset = binding->offset;
        bound.size = binding->size;
        break;
    case mrhi_bindingSampler:
        bound.object = mrhiMetalObject(binding->offset);
        break;
    default:
        bound.object = ViewOf(encoder->objects[binding->object - 1], binding);
        break;
    }
    return bound;
}

void mrhiMetalBind(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    uint32_t table = command->a;
    uint32_t count = (uint32_t)command->b;
    MRHI_ASSERT(table < MRHI_METAL_TABLES && count <= MRHI_MAX_TABLE_BINDINGS);
    for (uint32_t i = 0; i < count; ++i)
    {
        mrhiCommandBinding binding;
        memcpy(&binding, &command[1 + i], sizeof(binding));
        encoder->tables[table][i] = BoundOf(encoder, &binding);
    }
    encoder->tableCounts[table] = count;
    encoder->dirty = true;
}

static const mrhiMetalBound* FindBound(const mrhiMetalEncoder* encoder,
                                       const mrhiMetalBinding* binding)
{
    for (uint32_t i = 0; i < encoder->tableCounts[binding->table]; ++i)
    {
        const mrhiMetalBound* bound = &encoder->tables[binding->table][i];
        if (bound->slot == binding->slot)
        {
            return bound;
        }
    }
    return nullptr;
}

static void SetOnCompute(id<MTLComputeCommandEncoder> compute, const mrhiMetalBinding* binding,
                         const mrhiMetalBound* bound)
{
    if (binding->kind == mrhi_bindingSampler)
    {
        [compute setSamplerState:bound->object atIndex:binding->index];
    }
    else if (binding->kind <= mrhi_bindingReadOnlyStorageBuffer)
    {
        [compute setBuffer:bound->object offset:bound->offset atIndex:binding->index];
    }
    else
    {
        [compute setTexture:bound->object atIndex:binding->index];
    }
}

// Notes that the vertex stage's buffer index holds something else than the
// vertex buffer that may have been there.
static void Taken(mrhiMetalEncoder* encoder, uint32_t index)
{
    encoder->verticesPlaced &= ~(1u << (MRHI_METAL_VERTEX_BUFFER_TOP - index));
}

static void SetOnRender(mrhiMetalEncoder* encoder, const mrhiMetalBinding* binding,
                        const mrhiMetalBound* bound)
{
    id<MTLRenderCommandEncoder> render = encoder->render;
    bool vertex = (binding->stages & mrhi_stageVertex) != 0;
    bool fragment = (binding->stages & mrhi_stageFragment) != 0;
    bool sampler = binding->kind == mrhi_bindingSampler;
    bool buffer = binding->kind <= mrhi_bindingReadOnlyStorageBuffer;
    if (vertex && sampler)
    {
        [render setVertexSamplerState:bound->object atIndex:binding->index];
    }
    if (fragment && sampler)
    {
        [render setFragmentSamplerState:bound->object atIndex:binding->index];
    }
    if (vertex && buffer)
    {
        [render setVertexBuffer:bound->object offset:bound->offset atIndex:binding->index];
        Taken(encoder, binding->index);
    }
    if (fragment && buffer)
    {
        [render setFragmentBuffer:bound->object offset:bound->offset atIndex:binding->index];
    }
    if (vertex && !sampler && !buffer)
    {
        [render setVertexTexture:bound->object atIndex:binding->index];
    }
    if (fragment && !sampler && !buffer)
    {
        [render setFragmentTexture:bound->object atIndex:binding->index];
    }
}

// Sets bytes on every stage of the open encoder at an index.
static void SetBytes(mrhiMetalEncoder* encoder, const void* bytes, size_t length, uint8_t index,
                     bool vertex, bool fragment)
{
    if (encoder->compute != nil)
    {
        [encoder->compute setBytes:bytes length:length atIndex:index];
        return;
    }
    if (vertex)
    {
        [encoder->render setVertexBytes:bytes length:length atIndex:index];
        Taken(encoder, index);
    }
    if (fragment)
    {
        [encoder->render setFragmentBytes:bytes length:length atIndex:index];
    }
}

// Binds the pass's heap at the pipeline's heap indices: its sampler
// entries from its start, its resource entries from their offset.
static void SetHeaps(mrhiMetalEncoder* encoder, const mrhiMetalPipeline* pipeline)
{
    if (encoder->pass->heap == 0)
    {
        return;
    }
    id<MTLBuffer> heap = mrhiMetalObject(encoder->pass->heap);
    const uint8_t indices[2] = {pipeline->heaps.resources, pipeline->heaps.samplers};
    const uint64_t offsets[2] = {encoder->heapResourcesAt, 0};
    for (int i = 0; i < 2; ++i)
    {
        if (indices[i] == MRHI_METAL_NONE)
        {
            continue;
        }
        if (encoder->compute != nil)
        {
            [encoder->compute setBuffer:heap offset:offsets[i] atIndex:indices[i]];
        }
        else
        {
            [encoder->render setVertexBuffer:heap offset:offsets[i] atIndex:indices[i]];
            Taken(encoder, indices[i]);
            [encoder->render setFragmentBuffer:heap offset:offsets[i] atIndex:indices[i]];
        }
    }
}

static void SetBindings(mrhiMetalEncoder* encoder)
{
    const mrhiMetalPipeline* pipeline = encoder->pipeline;
    for (uint32_t i = 0; i < pipeline->bindingCount; ++i)
    {
        const mrhiMetalBinding* binding = &pipeline->bindings[i];
        const mrhiMetalBound* bound = FindBound(encoder, binding);
        if (bound == nullptr)
        {
            continue;
        }
        if (binding->kind <= mrhi_bindingReadOnlyStorageBuffer)
        {
            encoder->sizes[binding->index] = (uint32_t)bound->size;
        }
        if (encoder->compute != nil)
        {
            SetOnCompute(encoder->compute, binding, bound);
        }
        else
        {
            SetOnRender(encoder, binding, bound);
        }
    }
    SetHeaps(encoder, pipeline);
    if (pipeline->rootBytes > 0 && pipeline->root != MRHI_METAL_NONE)
    {
        SetBytes(encoder, encoder->root, pipeline->rootBytes, pipeline->root, true, true);
    }
    for (int stage = 0; stage < 2; ++stage)
    {
        if (pipeline->sizes[stage] != MRHI_METAL_NONE)
        {
            SetBytes(encoder, encoder->sizes, sizeof(encoder->sizes), pipeline->sizes[stage],
                     stage == 0, stage == 1);
        }
    }
}

// Places the vertex buffers the pipeline reads where their indices do not
// hold them. The core refuses a draw that lacks one, and a pipeline that
// reads one has nothing else at its index. The rest stay out of the way.
static void SetVertices(mrhiMetalEncoder* encoder)
{
    for (uint32_t i = 0; i < encoder->pipeline->vertexBuffers; ++i)
    {
        if ((encoder->verticesPlaced & (1u << i)) == 0)
        {
            [encoder->render setVertexBuffer:encoder->vertices[i].buffer
                                      offset:(NSUInteger)encoder->vertices[i].offset
                                     atIndex:MRHI_METAL_VERTEX_BUFFER_TOP - i];
            encoder->verticesPlaced |= 1u << i;
        }
    }
}

void mrhiMetalFlush(mrhiMetalEncoder* encoder)
{
    MRHI_ASSERT(encoder->pipeline != nullptr);
    if (encoder->dirty)
    {
        SetBindings(encoder);
        encoder->dirty = false;
    }
    if (encoder->render != nil)
    {
        SetVertices(encoder);
    }
}
