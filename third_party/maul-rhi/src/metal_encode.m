// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's pass encoding. Bindings are applied before each
// draw or dispatch (metal_bind.m). Copies and query resolves in a compute
// pass leave its compute encoder for a blit encoder, and the compute
// encoder that follows takes up the pipeline and state again; the
// pass's open debug groups close on each encoder and open on the next,
// as Metal keeps them per encoder. Metal tracks the hazards between
// encoders of private resources, so the core's barriers need no
// commands.
//
// A pass's timestamps are its encoders' stage-boundary samples: the
// start on the first of its encoders that does work, the end on its
// last. An encoder that does no work writes no sample, so a blit
// encoder carrying one fills 4 bytes of the zeros with zeros, and a
// compute encoder carrying the end without work is followed by such a
// blit encoder, which carries it instead.

#include "metal_encode.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "metal_bind.h"
#include "metal_copy.h"
#include "metal_guard.h"
#include "metal_names.h"
#include "metal_resource.h"

#include "maul-rhi/encoder.h"

#include <string.h>

// Where a pass's commands go.
typedef enum Work
{
    WORK_TRANSFER,
    WORK_RENDER,
    WORK_COMPUTE,
} Work;

// A pass without targets that only copies or resolves is a transfer's work
// whatever its class.
static Work WorkOf(const mrhiDriverPass* pass)
{
    const uint64_t labels = MRHI_COMMAND_BIT(mrhiCommandPushDebugGroup) |
                            MRHI_COMMAND_BIT(mrhiCommandPopDebugGroup) |
                            MRHI_COMMAND_BIT(mrhiCommandDebugMarker);
    const uint64_t work = pass->commandTypes & ~labels;
    bool targets = pass->colorTargetCount > 0 || pass->depthTarget.resource.index1 != 0;
    bool copies = work != 0 && work % MRHI_COMMAND_BIT(mrhiCommandResolveQueries) == 0;
    if (pass->passClass == mrhi_passTransfer || (!targets && copies))
    {
        return WORK_TRANSFER;
    }
    return targets ? WORK_RENDER : WORK_COMPUTE;
}

static id<MTLCommandEncoder> Current(const mrhiMetalEncoder* encoder)
{
    if (encoder->render != nil)
    {
        return encoder->render;
    }
    return encoder->compute != nil ? (id<MTLCommandEncoder>)encoder->compute : encoder->blit;
}

// The least work a blit encoder can do, so that its samples are written.
static void Fill(const mrhiMetalEncoder* encoder, id<MTLBlitCommandEncoder> blit)
{
    [blit fillBuffer:encoder->zeros range:NSMakeRange(0, 4) value:0];
}

// A blit encoder of the library's that writes the pass's end sample, and
// its start while no encoder has, after a last encoder that did no work.
static void StampAfter(mrhiMetalEncoder* encoder)
{
    MTLBlitPassDescriptor* descriptor = [MTLBlitPassDescriptor blitPassDescriptor];
    MTLBlitPassSampleBufferAttachmentDescriptor* samples = descriptor.sampleBufferAttachments[0];
    samples.sampleBuffer = encoder->stamps;
    samples.startOfEncoderSampleIndex = encoder->begun ? MTLCounterDontSample : encoder->stampBegin;
    samples.endOfEncoderSampleIndex = encoder->stampEnd;
    id<MTLBlitCommandEncoder> blit =
        [encoder->commands blitCommandEncoderWithDescriptor:descriptor];
    Fill(encoder, blit);
    [blit endEncoding];
    encoder->begun = true;
}

// Ends the open encoder, closing the debug groups the next one opens,
// and seeing that the samples it carries are written.
static void EndEncoder(mrhiMetalEncoder* encoder)
{
    id<MTLCommandEncoder> current = Current(encoder);
    if (current == nil)
    {
        return;
    }
    bool carries = encoder->carriesBegin || encoder->carriesEnd;
    if (carries && !encoder->worked && encoder->blit != nil)
    {
        Fill(encoder, encoder->blit);
        encoder->worked = true;
    }
    for (uint32_t i = 0; i < encoder->labelCount; ++i)
    {
        [current popDebugGroup];
    }
    if (encoder->render != nil && encoder->pass == encoder->lastRender)
    {
        [encoder->render updateFence:encoder->turn afterStages:MTLRenderStageVertex];
    }
    [current endEncoding];
    encoder->render = nil;
    encoder->compute = nil;
    encoder->blit = nil;
    encoder->begun = encoder->begun || (encoder->carriesBegin && encoder->worked);
    if (encoder->carriesEnd && !encoder->worked)
    {
        StampAfter(encoder);
    }
    encoder->carriesBegin = false;
    encoder->carriesEnd = false;
}

// The samples the pass's next encoder carries: the start while no
// encoder that did work has written it, and the end on the pass's last.
static void NextSamples(mrhiMetalEncoder* encoder, NSUInteger* beginOut, NSUInteger* endOut)
{
    encoder->started += 1;
    bool stamped = encoder->stamps != nil;
    *beginOut = stamped && !encoder->begun ? encoder->stampBegin : MTLCounterDontSample;
    *endOut =
        stamped && encoder->started == encoder->starts ? encoder->stampEnd : MTLCounterDontSample;
    encoder->carriesBegin = *beginOut != MTLCounterDontSample;
    encoder->carriesEnd = *endOut != MTLCounterDontSample;
    encoder->worked = false;
}

// Names a new encoder for its pass and opens the pass's debug groups.
static void Opened(const mrhiMetalEncoder* encoder, id<MTLCommandEncoder> opened)
{
    const mrhiDriverPass* pass = encoder->pass;
    if (pass->labelLength > 0)
    {
        opened.label = mrhiMetalLabel(pass->label, pass->labelLength);
    }
    for (uint32_t i = 0; i < encoder->labelCount; ++i)
    {
        [opened pushDebugGroup:encoder->labels[i]];
    }
}

static void StartBlit(mrhiMetalEncoder* encoder)
{
    NSUInteger begin = 0;
    NSUInteger end = 0;
    NextSamples(encoder, &begin, &end);
    if (!encoder->carriesBegin && !encoder->carriesEnd)
    {
        encoder->blit = [encoder->commands blitCommandEncoder];
    }
    else
    {
        MTLBlitPassDescriptor* descriptor = [MTLBlitPassDescriptor blitPassDescriptor];
        MTLBlitPassSampleBufferAttachmentDescriptor* samples =
            descriptor.sampleBufferAttachments[0];
        samples.sampleBuffer = encoder->stamps;
        samples.startOfEncoderSampleIndex = begin;
        samples.endOfEncoderSampleIndex = end;
        encoder->blit = [encoder->commands blitCommandEncoderWithDescriptor:descriptor];
    }
    Opened(encoder, encoder->blit);
}

// A compute encoder whose dispatches may overlap: Metal's plain one runs
// each after the one before it, which OrderDispatch asks for where it is
// needed.
static void StartCompute(mrhiMetalEncoder* encoder)
{
    NSUInteger begin = 0;
    NSUInteger end = 0;
    NextSamples(encoder, &begin, &end);
    if (!encoder->carriesBegin && !encoder->carriesEnd)
    {
        encoder->compute =
            [encoder->commands computeCommandEncoderWithDispatchType:MTLDispatchTypeConcurrent];
    }
    else
    {
        MTLComputePassDescriptor* descriptor = [MTLComputePassDescriptor computePassDescriptor];
        descriptor.dispatchType = MTLDispatchTypeConcurrent;
        MTLComputePassSampleBufferAttachmentDescriptor* samples =
            descriptor.sampleBufferAttachments[0];
        samples.sampleBuffer = encoder->stamps;
        samples.startOfEncoderSampleIndex = begin;
        samples.endOfEncoderSampleIndex = end;
        encoder->compute = [encoder->commands computeCommandEncoderWithDescriptor:descriptor];
    }
    Opened(encoder, encoder->compute);
    encoder->dispatched = false;
    mrhiMetalUseDeclared(encoder);
    if (encoder->pipeline != nullptr)
    {
        [encoder->compute setComputePipelineState:encoder->pipeline->state];
    }
    encoder->dirty = true;
}

static MTLLoadAction LoadOf(mrhiLoadOp load)
{
    return load == mrhi_loadKeep    ? MTLLoadActionLoad
           : load == mrhi_loadClear ? MTLLoadActionClear
                                    : MTLLoadActionDontCare;
}

static id<MTLTexture> TargetOf(const mrhiMetalEncoder* encoder, mrhiResourceId resource)
{
    MRHI_ASSERT(resource.index1 != 0 && resource.index1 <= encoder->frame->resourceCount);
    return encoder->objects[resource.index1 - 1];
}

// Places an attachment on a mip and a layer, or a depth slice of a 3D
// texture.
static void Place(MTLRenderPassAttachmentDescriptor* attachment, id<MTLTexture> texture,
                  uint32_t mip, uint32_t layer)
{
    attachment.texture = texture;
    attachment.level = mip;
    if (texture.textureType == MTLTextureType3D)
    {
        attachment.depthPlane = layer;
    }
    else
    {
        attachment.slice = layer;
    }
}

// A target in its view format: the texture itself, or a view the
// frame's pool releases.
static id<MTLTexture> InFormat(id<MTLTexture> texture, mrhiFormat format)
{
    MTLPixelFormat viewed = mrhiMetalFormat(format);
    return viewed == texture.pixelFormat
               ? texture
               : [[texture newTextureViewWithPixelFormat:viewed] autorelease];
}

static void DescribeColor(const mrhiMetalEncoder* encoder, MTLRenderPassDescriptor* descriptor,
                          uint32_t index)
{
    const mrhiDriverPass* pass = encoder->pass;
    const mrhiColorTarget* target = &pass->colorTargets[index];
    MTLRenderPassColorAttachmentDescriptor* color = descriptor.colorAttachments[index];
    Place(color, InFormat(TargetOf(encoder, target->resource), target->viewFormat), target->mip,
          target->layer);
    color.loadAction = LoadOf(target->load);
    color.clearColor = MTLClearColorMake((double)target->clear.red, (double)target->clear.green,
                                         (double)target->clear.blue, (double)target->clear.alpha);
    bool keep = pass->colorStores[index] == mrhi_storeKeep;
    if (target->resolve.index1 == 0)
    {
        color.storeAction = keep ? MTLStoreActionStore : MTLStoreActionDontCare;
        return;
    }
    id<MTLTexture> resolve = InFormat(TargetOf(encoder, target->resolve), target->viewFormat);
    color.resolveTexture = resolve;
    color.resolveLevel = target->resolveMip;
    if (resolve.textureType == MTLTextureType3D)
    {
        color.resolveDepthPlane = target->resolveLayer;
    }
    else
    {
        color.resolveSlice = target->resolveLayer;
    }
    color.storeAction =
        keep ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionMultisampleResolve;
}

static void DescribeDepth(const mrhiMetalEncoder* encoder, MTLRenderPassDescriptor* descriptor)
{
    const mrhiDriverPass* pass = encoder->pass;
    const mrhiDepthTarget* target = &pass->depthTarget;
    id<MTLTexture> texture = TargetOf(encoder, target->resource);
    mrhiFormat format = encoder->frame->resources[target->resource.index1 - 1].texture->format;
    if (mrhiFormatHasDepth(format))
    {
        MTLRenderPassDepthAttachmentDescriptor* depth = descriptor.depthAttachment;
        Place(depth, texture, target->mip, target->layer);
        depth.loadAction = LoadOf(target->depthLoad);
        depth.clearDepth = (double)target->clearDepth;
        depth.storeAction =
            pass->depthStore == mrhi_storeKeep ? MTLStoreActionStore : MTLStoreActionDontCare;
    }
    if (mrhiFormatHasStencil(format))
    {
        MTLRenderPassStencilAttachmentDescriptor* stencil = descriptor.stencilAttachment;
        Place(stencil, texture, target->mip, target->layer);
        stencil.loadAction = LoadOf(target->stencilLoad);
        stencil.clearStencil = target->clearStencil;
        stencil.storeAction =
            pass->stencilStore == mrhi_storeKeep ? MTLStoreActionStore : MTLStoreActionDontCare;
    }
}

static void StartRender(mrhiMetalEncoder* encoder)
{
    const mrhiDriverPass* pass = encoder->pass;
    MTLRenderPassDescriptor* descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
    for (uint32_t i = 0; i < pass->colorTargetCount; ++i)
    {
        if (pass->colorTargets[i].resource.index1 != 0)
        {
            DescribeColor(encoder, descriptor, i);
        }
    }
    if (pass->depthTarget.resource.index1 != 0)
    {
        DescribeDepth(encoder, descriptor);
    }
    descriptor.renderTargetWidth = pass->width;
    descriptor.renderTargetHeight = pass->height;
    if (pass->viewCount > 1)
    {
        // A layer per view from the attachments' slices.
        descriptor.renderTargetArrayLength = pass->viewCount;
    }
    if (pass->occlusionSet != 0)
    {
        descriptor.visibilityResultBuffer = mrhiMetalObject(pass->occlusionSet);
    }
    // A render pass does work, its loads and stores, even without draws:
    // its start is the vertex stage's, its end the fragment stage's.
    NSUInteger begin = 0;
    NSUInteger end = 0;
    NextSamples(encoder, &begin, &end);
    encoder->worked = true;
    if (encoder->carriesBegin || encoder->carriesEnd)
    {
        MTLRenderPassSampleBufferAttachmentDescriptor* samples =
            descriptor.sampleBufferAttachments[0];
        samples.sampleBuffer = encoder->stamps;
        samples.startOfVertexSampleIndex = begin;
        samples.endOfVertexSampleIndex = MTLCounterDontSample;
        samples.startOfFragmentSampleIndex = MTLCounterDontSample;
        samples.endOfFragmentSampleIndex = end;
    }
    encoder->render = [encoder->commands renderCommandEncoderWithDescriptor:descriptor];
    if (encoder->follows)
    {
        // Metal may run the vertices of a later frame's passes before those
        // of a pass that still waits for something, and a large pass so gets
        // before the small ones at a frame's end. The pixels still overlap.
        [encoder->render waitForFence:encoder->turn beforeStages:MTLRenderStageVertex];
    }
    Opened(encoder, encoder->render);
    mrhiMetalUseDeclared(encoder);
    if (pass->viewCount > 1)
    {
        // View i amplifies the vertices onto the i-th layer.
        MTLVertexAmplificationViewMapping mappings[MRHI_METAL_VIEWS];
        for (uint32_t view = 0; view < pass->viewCount; ++view)
        {
            mappings[view] = (MTLVertexAmplificationViewMapping){
                .viewportArrayIndexOffset = 0,
                .renderTargetArrayIndexOffset = view,
            };
        }
        [encoder->render setVertexAmplificationCount:pass->viewCount viewMappings:mappings];
    }
}

static void SetPipeline(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    const mrhiMetalPipeline* pipeline = (const mrhiMetalPipeline*)(uintptr_t)command->b;
    encoder->pipeline = pipeline;
    encoder->dirty = true;
    if (pipeline->compute)
    {
        [encoder->compute setComputePipelineState:pipeline->state];
        return;
    }
    id<MTLRenderCommandEncoder> render = encoder->render;
    const mrhiMetalRaster* raster = &pipeline->raster;
    [render setRenderPipelineState:pipeline->state];
    [render setDepthStencilState:pipeline->depthStencil != nil ? pipeline->depthStencil
                                                               : encoder->noDepth];
    [render setCullMode:raster->cull];
    [render setFrontFacingWinding:raster->winding];
    [render setDepthClipMode:raster->clip];
    [render setDepthBias:raster->depthBias
              slopeScale:raster->depthBiasSlope
                   clamp:raster->depthBiasClamp];
}

// Sets the root block or render state from a command and its payload.
static void SetState(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    switch (command->type)
    {
    case mrhiCommandRootBlock:
        MRHI_ASSERT(command->a + command->b <= MRHI_METAL_ROOT_BYTES);
        memcpy(encoder->root + command->a, &command[1], (size_t)command->b);
        encoder->dirty = true;
        break;
    case mrhiCommandViewport:
    {
        mrhiViewport viewport;
        memcpy(&viewport, &command[1], sizeof(viewport));
        [encoder->render
            setViewport:(MTLViewport){(double)viewport.x, (double)viewport.y,
                                      (double)viewport.width, (double)viewport.height,
                                      (double)viewport.minDepth, (double)viewport.maxDepth}];
        break;
    }
    case mrhiCommandScissor:
        [encoder->render
            setScissorRect:(MTLScissorRect){command->a, (NSUInteger)command->b,
                                            (NSUInteger)command->c, (NSUInteger)command->d}];
        break;
    case mrhiCommandBlendConstant:
    {
        mrhiColor color;
        memcpy(&color, &command[1], sizeof(color));
        [encoder->render setBlendColorRed:color.red
                                    green:color.green
                                     blue:color.blue
                                    alpha:color.alpha];
        break;
    }
    default:
        MRHI_ASSERT(command->type == mrhiCommandStencilReference);
        [encoder->render setStencilReferenceValue:command->a];
        break;
    }
}

static void Label(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    id<MTLCommandEncoder> current = Current(encoder);
    if (command->type == mrhiCommandPopDebugGroup)
    {
        MRHI_ASSERT(encoder->labelCount > 0);
        --encoder->labelCount;
        [current popDebugGroup];
        return;
    }
    NSString* label = mrhiMetalLabel((const char*)&command[1], (size_t)command->b);
    label = label != nil ? label : @"";
    if (command->type == mrhiCommandDebugMarker)
    {
        [current insertDebugSignpost:label];
        return;
    }
    MRHI_ASSERT(encoder->labelCount < MRHI_METAL_LABELS);
    encoder->labels[encoder->labelCount++] = label;
    [current pushDebugGroup:label];
}

static void DrawIndexed(const mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    uint32_t first = (uint32_t)command->c;
    NSUInteger indexBytes = encoder->indexType == MTLIndexTypeUInt32 ? 4 : 2;
    [encoder->render drawIndexedPrimitives:encoder->pipeline->raster.primitive
                                indexCount:command->a
                                 indexType:encoder->indexType
                               indexBuffer:encoder->indexBuffer
                         indexBufferOffset:encoder->indexOffset + first * indexBytes
                             instanceCount:(NSUInteger)command->b
                                baseVertex:(int32_t)(uint32_t)(command->c >> 32)
                              baseInstance:(NSUInteger)command->d];
}

// Orders a dispatch after those before it in its encoder, unless the core
// found that it may overlap them. One encoder follows another by itself.
static void OrderDispatch(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    if (encoder->dispatched && command->d == 0)
    {
        [encoder->compute memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures];
    }
    encoder->dispatched = true;
}

static void Indirect(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    id<MTLBuffer> arguments = encoder->objects[command->a - 1];
    NSUInteger offset = (NSUInteger)command->c;
    mrhiMetalFlush(encoder);
    switch (command->type)
    {
    case mrhiCommandDrawIndirect:
        [encoder->render drawPrimitives:encoder->pipeline->raster.primitive
                         indirectBuffer:arguments
                   indirectBufferOffset:offset];
        break;
    case mrhiCommandDrawIndexedIndirect:
        [encoder->render drawIndexedPrimitives:encoder->pipeline->raster.primitive
                                     indexType:encoder->indexType
                                   indexBuffer:encoder->indexBuffer
                             indexBufferOffset:encoder->indexOffset
                                indirectBuffer:arguments
                          indirectBufferOffset:offset];
        break;
    default:
        // The counts mrhiMetalGuardPass copied, or zeros past the limit.
        MRHI_ASSERT(command->type == mrhiCommandDispatchIndirect);
        OrderDispatch(encoder, command);
        [encoder->compute dispatchThreadgroupsWithIndirectBuffer:encoder->clamped
                                            indirectBufferOffset:(NSUInteger)encoder->clampedAt
                                           threadsPerThreadgroup:encoder->pipeline->workgroup];
        encoder->clampedAt += MRHI_METAL_GUARDED_BYTES;
        break;
    }
}

// A counted multi-draw: as many indirect draws as its most, from its
// clamped records; or, without a count, from its records in place.
static void Counted(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    uint32_t most = (uint32_t)(command->b >> 32);
    uint64_t bytes = mrhiMetalRecordBytes(command);
    bool counts = (uint32_t)command->b != 0;
    id<MTLBuffer> records = counts ? encoder->clamped : encoder->objects[command->a - 1];
    uint64_t first = counts ? encoder->clampedAt : command->c;
    mrhiMetalFlush(encoder);
    for (uint32_t draw = 0; draw < most; ++draw)
    {
        NSUInteger offset = (NSUInteger)(first + draw * bytes);
        if (command->type == mrhiCommandDrawIndirectCount)
        {
            [encoder->render drawPrimitives:encoder->pipeline->raster.primitive
                             indirectBuffer:records
                       indirectBufferOffset:offset];
        }
        else
        {
            [encoder->render drawIndexedPrimitives:encoder->pipeline->raster.primitive
                                         indexType:encoder->indexType
                                       indexBuffer:encoder->indexBuffer
                                 indexBufferOffset:encoder->indexOffset
                                    indirectBuffer:records
                              indirectBufferOffset:offset];
        }
    }
    encoder->clampedAt += counts ? most * bytes : 0;
}

static void Draw(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    switch (command->type)
    {
    case mrhiCommandVertexBuffer:
        encoder->vertices[command->a] =
            (mrhiMetalVertices){.buffer = encoder->objects[command->b - 1], .offset = command->c};
        encoder->verticesPlaced &= ~(1u << command->a);
        break;
    case mrhiCommandIndexBuffer:
        encoder->indexBuffer = encoder->objects[command->b - 1];
        encoder->indexOffset = command->c;
        encoder->indexType =
            command->a == mrhi_indexUint32 ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16;
        break;
    case mrhiCommandDraw:
        mrhiMetalFlush(encoder);
        [encoder->render drawPrimitives:encoder->pipeline->raster.primitive
                            vertexStart:(NSUInteger)command->c
                            vertexCount:command->a
                          instanceCount:(NSUInteger)command->b
                           baseInstance:(NSUInteger)command->d];
        break;
    case mrhiCommandDrawIndexed:
        mrhiMetalFlush(encoder);
        DrawIndexed(encoder, command);
        break;
    case mrhiCommandDrawIndirectCount:
    case mrhiCommandDrawIndexedIndirectCount:
        Counted(encoder, command);
        break;
    case mrhiCommandDispatch:
        mrhiMetalFlush(encoder);
        OrderDispatch(encoder, command);
        [encoder->compute dispatchThreadgroups:MTLSizeMake(command->a, (NSUInteger)command->b,
                                                           (NSUInteger)command->c)
                         threadsPerThreadgroup:encoder->pipeline->workgroup];
        break;
    default:
        Indirect(encoder, command);
        break;
    }
}

static void Occlusion(const mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    bool begin = command->type == mrhiCommandBeginOcclusionQuery;
    [encoder->render setVisibilityResultMode:begin ? MTLVisibilityResultModeBoolean
                                                   : MTLVisibilityResultModeDisabled
                                      offset:(NSUInteger)command->a * 8];
}

// Whether a texture is cleared by render passes rather than copies: with
// a color always, with set bits never, and with zeros a depth texture,
// which every one is made to take a render pass, and a render target of
// one layer, faster than copies.
static bool ClearedByPasses(const mrhiCommand* command, const mrhiTextureDef* def)
{
    if (command->b != mrhiClearZeros)
    {
        return command->b == mrhiClearColor;
    }
    bool depth = mrhiFormatHasDepth(def->format);
    bool target = (def->usage & mrhi_textureRenderTarget) != 0 && def->kind != mrhi_texture3d &&
                  def->depthOrLayers == 1;
    return depth || target;
}

// Clears a texture whole: by render passes that clear each mip and layer
// or depth slice, or by copies, which take no usage. The pass's blit
// encoder is open after.
static void ClearTexture(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    const mrhiTextureDef* def = encoder->frame->resources[command->a - 1].texture;
    bool depth = mrhiFormatHasDepth(def->format);
    if (!ClearedByPasses(command, def))
    {
        encoder->worked = true;
        mrhiMetalCopyZeros(encoder, command);
        return;
    }
    id<MTLTexture> texture = encoder->objects[command->a - 1];
    mrhiColor color = {0};
    memcpy(&color, &command->c, command->b == mrhiClearColor ? sizeof(color) : 0);
    EndEncoder(encoder);
    for (uint32_t mip = 0; mip < def->mipLevels; ++mip)
    {
        uint32_t slices =
            def->kind == mrhi_texture3d ? def->depthOrLayers >> mip : def->depthOrLayers;
        for (uint32_t layer = 0; layer < (slices > 0 ? slices : 1); ++layer)
        {
            MTLRenderPassDescriptor* descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
            // Metal checks the depth of a pass that has none, too.
            if (depth)
            {
                descriptor.depthAttachment.clearDepth = (double)color.red;
                descriptor.stencilAttachment.clearStencil = (uint32_t)color.green;
            }
            else
            {
                descriptor.colorAttachments[0].clearColor =
                    MTLClearColorMake((double)color.red, (double)color.green, (double)color.blue,
                                      (double)color.alpha);
            }
            MTLRenderPassAttachmentDescriptor* attachments[2] = {
                depth ? (MTLRenderPassAttachmentDescriptor*)descriptor.depthAttachment
                      : descriptor.colorAttachments[0],
                mrhiFormatHasStencil(def->format) ? descriptor.stencilAttachment : nil,
            };
            for (int i = 0; i < 2 && attachments[i] != nil; ++i)
            {
                Place(attachments[i], texture, mip, layer);
                attachments[i].loadAction = MTLLoadActionClear;
                attachments[i].storeAction = MTLStoreActionStore;
            }
            [[encoder->commands renderCommandEncoderWithDescriptor:descriptor] endEncoding];
        }
    }
    StartBlit(encoder);
}

static bool IsLabel(const mrhiCommand* command)
{
    return command->type >= mrhiCommandPushDebugGroup && command->type <= mrhiCommandDebugMarker;
}

// Opens the encoder a compute pass's command needs: a blit encoder for a
// copy or a resolve, a compute encoder for the rest but labels.
static void Switch(mrhiMetalEncoder* encoder, const mrhiCommand* command)
{
    bool outside = command->type >= mrhiCommandResolveQueries;
    if (outside && encoder->blit == nil)
    {
        EndEncoder(encoder);
        StartBlit(encoder);
    }
    else if (!outside && !IsLabel(command) && encoder->compute == nil)
    {
        EndEncoder(encoder);
        StartCompute(encoder);
    }
}

// The encoders of its own a pass opens, as Switch and ClearTexture open
// them: its first, and one each where its commands move between compute
// and blit work or a texture is cleared by render passes.
static uint32_t Starts(const mrhiMetalEncoder* encoder, const mrhiDriverPass* pass, Work work)
{
    uint32_t starts = 1;
    bool blit = work == WORK_TRANSFER;
    for (uint32_t chunk = pass->firstChunk; chunk != 0;
         chunk = encoder->frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &encoder->frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            const mrhiCommand* command = &at->commands[i];
            bool outside = command->type >= mrhiCommandResolveQueries;
            if (work == WORK_COMPUTE && outside != blit && (outside || !IsLabel(command)))
            {
                starts += 1;
                blit = outside;
            }
            if (command->type == mrhiCommandClearTexture &&
                ClearedByPasses(command, encoder->frame->resources[command->a - 1].texture))
            {
                starts += 1;
                blit = true;
            }
        }
    }
    return starts;
}

// Whether a command is work an encoder does, which writes its samples.
static bool IsWork(const mrhiCommand* command)
{
    return (command->type >= mrhiCommandDraw &&
            command->type <= mrhiCommandDrawIndexedIndirectCount) ||
           command->type >= mrhiCommandResolveQueries;
}

static void Encode(mrhiMetalEncoder* encoder, Work work, const mrhiCommand* command)
{
    if (work == WORK_COMPUTE)
    {
        Switch(encoder, command);
    }
    // A texture cleared by render passes is no work of the open encoder,
    // which they end.
    if (command->type != mrhiCommandClearTexture)
    {
        encoder->worked = encoder->worked || IsWork(command);
    }
    switch (command->type)
    {
    case mrhiCommandGraphicsPipeline:
    case mrhiCommandComputePipeline:
        SetPipeline(encoder, command);
        break;
    case mrhiCommandRootBlock:
    case mrhiCommandViewport:
    case mrhiCommandScissor:
    case mrhiCommandBlendConstant:
    case mrhiCommandStencilReference:
        SetState(encoder, command);
        break;
    case mrhiCommandPushDebugGroup:
    case mrhiCommandPopDebugGroup:
    case mrhiCommandDebugMarker:
        Label(encoder, command);
        break;
    case mrhiCommandBindings:
        mrhiMetalBind(encoder, command);
        break;
    case mrhiCommandBeginOcclusionQuery:
    case mrhiCommandEndOcclusionQuery:
        Occlusion(encoder, command);
        break;
    case mrhiCommandResolveQueries:
        mrhiMetalResolve(encoder, command);
        break;
    case mrhiCommandClearTexture:
        ClearTexture(encoder, command);
        break;
    default:
        if (command->type >= mrhiCommandCopyBuffer)
        {
            mrhiMetalCopy(encoder, command);
        }
        else
        {
            Draw(encoder, command);
        }
        break;
    }
}

void mrhiMetalEncodePass(mrhiMetalEncoder* encoder, const mrhiDriverPass* pass)
{
    encoder->pass = pass;
    encoder->stamps = pass->timestampSet != 0 ? mrhiMetalObject(pass->timestampSet) : nil;
    encoder->stampBegin =
        pass->timestampBegin != MRHI_NO_QUERY ? pass->timestampBegin : MTLCounterDontSample;
    encoder->stampEnd =
        pass->timestampEnd != MRHI_NO_QUERY ? pass->timestampEnd : MTLCounterDontSample;
    encoder->started = 0;
    encoder->begun = false;
    encoder->carriesBegin = false;
    encoder->carriesEnd = false;
    encoder->pipeline = nullptr;
    // Each pass starts with its root block zeroed, not the last pass's.
    memset(encoder->root, 0, sizeof(encoder->root));
    encoder->dirty = false;
    for (uint32_t i = 0; i < MRHI_METAL_BUFFERS; ++i)
    {
        encoder->vertices[i].buffer = nil;
    }
    encoder->verticesPlaced = 0;
    encoder->indexBuffer = nil;
    encoder->labelCount = 0;
    memset(encoder->tableCounts, 0, sizeof(encoder->tableCounts));
    Work work = WorkOf(pass);
    encoder->starts = encoder->stamps != nil ? Starts(encoder, pass, work) : 0;
    if (work == WORK_RENDER)
    {
        if (encoder->clamp != nil)
        {
            mrhiMetalClampPass(encoder);
        }
        StartRender(encoder);
    }
    else if (work == WORK_COMPUTE)
    {
        mrhiMetalGuardPass(encoder);
        StartCompute(encoder);
    }
    else
    {
        StartBlit(encoder);
    }
    for (uint32_t chunk = pass->firstChunk; chunk != 0;
         chunk = encoder->frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &encoder->frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            Encode(encoder, work, &at->commands[i]);
        }
    }
    EndEncoder(encoder);
}
