// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Encoders: a kept pass of a compiled frame, begun by the thread that
// claims it, records commands into chunks of the frame's arena, which
// it takes with one atomic counter, and is ended before the frame is
// submitted. Every command is checked against its pass.

#include "encoder_core.h"
#include "invariant.h"
#include "label.h"

#include <math.h>
#include <stdatomic.h>
#include <stdckdint.h>
#include <stddef.h>
#include <string.h>

mrhiPassWork mrhiWorkOf(const mrhiFramePass* pass)
{
    if (pass->passClass == mrhi_passTransfer)
    {
        return mrhiWorkTransfer;
    }
    bool targets = pass->colorTargetCount > 0 || pass->depthTarget.resource.index1 != 0;
    return targets ? mrhiWorkRender : mrhiWorkCompute;
}

// The pass an id names in the open, compiled frame: or NULL with the
// refusal.
static mrhiFramePass* Find(mrhiDevice* device, mrhiPassId id, mrhiResult* statusOut)
{
    if (!device->frameOpen || !device->frameCompiled)
    {
        *statusOut = mrhi_errorState;
        return nullptr;
    }
    mrhiFramePass* pass = mrhiFindPass(device, id);
    *statusOut = pass == nullptr ? mrhi_errorStale : *statusOut;
    return pass;
}

uint32_t mrhiFirstUsePlace(const mrhiDevice* device, const mrhiFramePass* pass, uint32_t object)
{
    // The compile ordered the pass's uses by resource.
    const mrhiUsePlace* places = &device->frameUsePlaces[pass->firstUse];
    uint32_t first = 0;
    for (uint32_t end = pass->useCount; first < end;)
    {
        uint32_t middle = first + (end - first) / 2;
        bool before = places[middle].resource < object;
        first = before ? middle + 1 : first;
        end = before ? end : middle;
    }
    return first;
}

uint32_t mrhiDeclaredUse(const mrhiDevice* device, const mrhiFramePass* pass, uint32_t object,
                         uint32_t kinds, const mrhiFrameUse* part)
{
    const mrhiFrameUse* uses = &device->frameUses[pass->firstUse];
    const mrhiUsePlace* places = &device->frameUsePlaces[pass->firstUse];
    for (uint32_t i = mrhiFirstUsePlace(device, pass, object); i < pass->useCount; ++i)
    {
        if (places[i].resource != object)
        {
            return 0;
        }
        const mrhiFrameUse* use = &uses[places[i].use];
        if ((kinds & MRHI_KIND(use->use)) == 0)
        {
            continue;
        }
        if (part == nullptr ||
            ((use->planes & part->planes) == part->planes && use->baseMip <= part->baseMip &&
             (uint64_t)part->baseMip + part->mipCount <= (uint64_t)use->baseMip + use->mipCount &&
             use->baseLayer <= part->baseLayer &&
             (uint64_t)part->baseLayer + part->layerCount <=
                 (uint64_t)use->baseLayer + use->layerCount))
        {
            return places[i].use + 1;
        }
    }
    return 0;
}

bool mrhiPassDeclares(const mrhiDevice* device, const mrhiFramePass* pass, uint32_t object,
                      uint32_t kinds, const mrhiFrameUse* part)
{
    return mrhiDeclaredUse(device, pass, object, kinds, part) != 0;
}

uint64_t mrhiBufferBytesOf(const mrhiFrameResource* resource)
{
    return resource->size;
}

mrhiFramePass* mrhiOpenPass(mrhiDevice* device, mrhiPassId id, mrhiResult* statusOut)
{
    mrhiFramePass* pass = Find(device, id, statusOut);
    if (pass != nullptr &&
        atomic_load_explicit(&pass->recording, memory_order_relaxed) != mrhiRecordingOpen)
    {
        *statusOut = mrhi_errorState;
        return nullptr;
    }
    return pass;
}

mrhiResult mrhiSetNativeCommands(mrhiDevice* device, mrhiPassId id, void* commands)
{
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiOpenPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (commands == nullptr || !pass->native)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNativeCommands);
    }
    if (pass->nativeCommands != nullptr)
    {
        return mrhi_errorState;
    }
    pass->nativeCommands = commands;
    return mrhi_success;
}

mrhiFramePass* mrhiRecordingPass(mrhiDevice* device, mrhiPassId id, mrhiResult* statusOut)
{
    // Every recorded call comes through here, so one that is right is known in
    // one look; what is wrong with another is found below. The library's own
    // pass is never begun.
    uint32_t at = id.index1 - 1;
    if (device->frameOpen && device->frameCompiled && id.generation == device->frameSerial &&
        at < device->framePassCount)
    {
        mrhiFramePass* named = &device->framePasses[at];
        if (!named->native &&
            atomic_load_explicit(&named->recording, memory_order_relaxed) == mrhiRecordingOpen)
        {
            return named;
        }
    }
    mrhiFramePass* pass = mrhiOpenPass(device, id, statusOut);
    // A native pass's commands are the program's own.
    if (pass != nullptr && pass->native)
    {
        *statusOut = mrhiDeviceMisuse(device, mrhi_diagnosticRecordedInNativePass);
        return nullptr;
    }
    return pass;
}

mrhiCommand* mrhiTakeCommands(mrhiDevice* device, mrhiFramePass* pass, mrhiCommandType type,
                              uint32_t count)
{
    MRHI_ASSERT(count <= MRHI_CHUNK_COMMANDS);
    if (pass->overflow != 0)
    {
        mrhiRecordDiagnostic(&device->diagnostics, pass->overflow);
        return nullptr;
    }
    mrhiCommandChunk* chunk =
        pass->lastChunk == 0 ? nullptr : &device->frameChunks[pass->lastChunk - 1];
    if (chunk == nullptr || chunk->count + count > MRHI_CHUNK_COMMANDS)
    {
        uint32_t index =
            atomic_fetch_add_explicit(&device->frameChunksTaken, 1, memory_order_relaxed);
        if (index >= device->frameChunkLimit)
        {
            pass->overflow = mrhi_diagnosticFrameCommandBytes;
            mrhiRecordDiagnostic(&device->diagnostics, pass->overflow);
            return nullptr;
        }
        mrhiCommandChunk* fresh = &device->frameChunks[index];
        fresh->next = 0;
        fresh->count = 0;
        if (chunk == nullptr)
        {
            pass->firstChunk = index + 1;
        }
        else
        {
            chunk->next = index + 1;
        }
        pass->lastChunk = index + 1;
        chunk = fresh;
    }
    pass->commandTypes |= MRHI_COMMAND_BIT(type);
    mrhiCommand* records = &chunk->commands[chunk->count];
    chunk->count += count;
    MRHI_ASSERT(chunk->count <= MRHI_CHUNK_COMMANDS);
    // Drivers read every record, so what a payload leaves of its records
    // holds zeros, never what the memory held before.
    memset(records, 0, count * sizeof(mrhiCommand));
    return records;
}

// Copies one field of a payload struct to its offset in a record.
#define PUT(record, type, from, field)                                                             \
    memcpy((uint8_t*)(record) + offsetof(type, field), &(from)->field, sizeof((from)->field))

void mrhiPutBufferSide(mrhiCommand* record, const mrhiCommandBufferSide* side)
{
    PUT(record, mrhiCommandBufferSide, side, object);
    PUT(record, mrhiCommandBufferSide, side, bytesPerRow);
    PUT(record, mrhiCommandBufferSide, side, offset);
    PUT(record, mrhiCommandBufferSide, side, rowsPerImage);
}

void mrhiPutTextureSide(mrhiCommand* record, const mrhiCommandTextureSide* side)
{
    PUT(record, mrhiCommandTextureSide, side, object);
    PUT(record, mrhiCommandTextureSide, side, mip);
    PUT(record, mrhiCommandTextureSide, side, x);
    PUT(record, mrhiCommandTextureSide, side, y);
    PUT(record, mrhiCommandTextureSide, side, z);
    PUT(record, mrhiCommandTextureSide, side, aspect);
}

void mrhiPutBinding(mrhiCommand* record, const mrhiCommandBinding* binding)
{
    PUT(record, mrhiCommandBinding, binding, slot);
    PUT(record, mrhiCommandBinding, binding, object);
    PUT(record, mrhiCommandBinding, binding, offset);
    PUT(record, mrhiCommandBinding, binding, size);
    PUT(record, mrhiCommandBinding, binding, viewFormat);
    PUT(record, mrhiCommandBinding, binding, viewKind);
    PUT(record, mrhiCommandBinding, binding, aspect);
    PUT(record, mrhiCommandBinding, binding, baseMip);
    PUT(record, mrhiCommandBinding, binding, mipCount);
    PUT(record, mrhiCommandBinding, binding, kind);
}

// Records a command with bytes of payload after it: success, or
// mrhi_errorCapacity.
static mrhiResult Record(mrhiDevice* device, mrhiFramePass* pass, mrhiCommand command,
                         const void* payload, size_t bytes)
{
    uint32_t records = (uint32_t)((bytes + sizeof(mrhiCommand) - 1) / sizeof(mrhiCommand));
    mrhiCommand* at = mrhiTakeCommands(device, pass, (mrhiCommandType)command.type, 1 + records);
    if (at == nullptr)
    {
        return mrhi_errorCapacity;
    }
    command.payload = (uint16_t)records;
    at[0] = command;
    if (bytes > 0)
    {
        memcpy(&at[1], payload, bytes);
    }
    return mrhi_success;
}

mrhiResult mrhiPass_Begin(mrhiDevice* device, mrhiPassId id)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = Find(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    uint32_t idle = mrhiRecordingIdle;
    if (!pass->kept ||
        !atomic_compare_exchange_strong_explicit(&pass->recording, &idle, mrhiRecordingOpen,
                                                 memory_order_acquire, memory_order_relaxed))
    {
        return mrhi_errorState;
    }
    uint32_t slots = device->limits.vertexBuffers;
    const mrhiCommand** vertices = &device->frameVertices[(size_t)(id.index1 - 1) * slots];
    for (uint32_t i = 0; i < slots; ++i)
    {
        vertices[i] = nullptr;
    }
    pass->vertexSlots = 0;
    return mrhi_success;
}

// Makes the bytes a pass uploaded leave this processor. An x86 one gathers
// writes to write-combined memory in buffers of its own, which the release
// store that ends the pass does not empty: a pass recorded on another thread
// than the one that submits could have the GPU copy what was there before.
// Anything that locks empties them as well, so a program that hands its
// passes over with a mutex never shows this missing, and no test does.
static void PushUploads(void)
{
#if defined(__SSE__)
    __builtin_ia32_sfence();
#else
    atomic_thread_fence(memory_order_seq_cst);
#endif
}

mrhiResult mrhiPass_End(mrhiDevice* device, mrhiPassId id)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiOpenPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (pass->debugDepth > 0 || pass->occlusionOpen || pass->statisticsOpen)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticPassEndOpen);
    }
    if ((pass->commandTypes & (MRHI_COMMAND_BIT(mrhiCommandWriteBuffer) |
                               MRHI_COMMAND_BIT(mrhiCommandWriteTexture))) != 0)
    {
        PushUploads();
    }
    atomic_store_explicit(&pass->recording, mrhiRecordingEnded, memory_order_release);
    return mrhi_success;
}

// Whether two render layouts are the same targets: formats by location,
// depth format and sample count.
MRHI_NODISCARD static bool AreTargetsEqual(const mrhiRenderLayout* a, const mrhiRenderLayout* b)
{
    for (uint32_t i = 0; i < MRHI_MAX_COLOR_TARGETS; ++i)
    {
        if (a->colors[i] != b->colors[i])
        {
            return false;
        }
    }
    return a->depth == b->depth && a->samples == b->samples && a->views == b->views;
}

// The pipeline slot a live, ready id of a kind names: or NULL with the
// refusal.
static const mrhiPipelineSlot* ReadyPipeline(const mrhiDevice* device, mrhiPipelineKind kind,
                                             uint32_t index1, uint32_t generation,
                                             mrhiResult* statusOut)
{
    if (!mrhiPoolIsLive(&device->pipelines, index1, generation) ||
        device->pipelineSlots[index1 - 1].kind != kind)
    {
        *statusOut = mrhi_errorStale;
        return nullptr;
    }
    const mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    if (slot->state != mrhiPipelineReady)
    {
        *statusOut = mrhi_errorState;
        return nullptr;
    }
    return slot;
}

mrhiResult mrhiPass_SetGraphicsPipeline(mrhiDevice* device, mrhiPassId id,
                                        mrhiGraphicsPipelineId pipeline)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiRecordingPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (mrhiWorkOf(pass) != mrhiWorkRender)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticRenderStateOutsideRenderPass);
    }
    const mrhiPipelineSlot* slot =
        ReadyPipeline(device, mrhiPipelineGraphics, pipeline.index1, pipeline.generation, &status);
    if (slot == nullptr)
    {
        return status;
    }
    bool readOnly = pass->depthTarget.readOnly;
    if (!AreTargetsEqual(&slot->layout, &pass->layout) ||
        (readOnly && (slot->layout.writesDepth || slot->layout.writesStencil)) ||
        (slot->heapUses != 0 && pass->heap == 0))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticGraphicsPipelineMismatch);
    }
    pass->pipeline = pipeline.index1;
    pass->pipelineGeneration = pipeline.generation;
    pass->tablesReady = false;
    mrhiCommand command = {.type = mrhiCommandGraphicsPipeline, .b = slot->handle};
    return Record(device, pass, command, nullptr, 0);
}

mrhiResult mrhiPass_SetComputePipeline(mrhiDevice* device, mrhiPassId id,
                                       mrhiComputePipelineId pipeline)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiRecordingPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (mrhiWorkOf(pass) != mrhiWorkCompute)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticComputeOutsideComputePass);
    }
    const mrhiPipelineSlot* slot =
        ReadyPipeline(device, mrhiPipelineCompute, pipeline.index1, pipeline.generation, &status);
    if (slot == nullptr)
    {
        return status;
    }
    // A pipeline reading a heap needs the pass's.
    if (slot->heapUses != 0 && pass->heap == 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticComputePipelineHeap);
    }
    pass->pipeline = pipeline.index1;
    pass->pipelineGeneration = pipeline.generation;
    pass->tablesReady = false;
    mrhiCommand command = {.type = mrhiCommandComputePipeline, .b = slot->handle};
    return Record(device, pass, command, nullptr, 0);
}

mrhiResult mrhiPass_SetRootBlock(mrhiDevice* device, mrhiPassId id, uint32_t offset,
                                 const void* bytes, size_t size)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (bytes == nullptr && size > 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiRecordingPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (mrhiWorkOf(pass) == mrhiWorkTransfer || offset % 4 != 0 || size % 4 != 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticRootBlock);
    }
    // An end past 64 bits is past any root block.
    uint64_t end = 0;
    if (ckd_add(&end, (uint64_t)offset, size))
    {
        end = UINT64_MAX;
    }
    status = MRHI_DEVICE_LIMIT(device, rootBlockBytes, end);
    if (status != mrhi_success)
    {
        return status;
    }
    // An empty write is valid, as WebGPU's setImmediates of no bytes, and
    // records nothing; drivers never see it. A pass that found the
    // frame's commands full refuses it too, as every write after.
    if (size == 0)
    {
        return pass->overflow != 0 ? mrhiDeviceFull(device, pass->overflow) : mrhi_success;
    }
    // Within the root block, the size fits 32 bits.
    mrhiCommand command = {.type = mrhiCommandRootBlock, .a = offset, .b = (uint32_t)size};
    return Record(device, pass, command, bytes, size);
}

// The render pass a draw-state command records in: or NULL with the
// refusal, a pass without targets counted as misuse.
static mrhiFramePass* RenderPass(mrhiDevice* device, mrhiPassId id, mrhiResult* statusOut)
{
    mrhiFramePass* pass = mrhiRecordingPass(device, id, statusOut);
    if (pass != nullptr && mrhiWorkOf(pass) != mrhiWorkRender)
    {
        *statusOut = mrhiDeviceMisuse(device, mrhi_diagnosticRenderStateOutsideRenderPass);
        return nullptr;
    }
    return pass;
}

// Whether a viewport is well formed: finite edges, a size not negative,
// and its depth range ordered within 0 to 1. The comparisons refuse NaN.
MRHI_NODISCARD static bool IsViewportValid(const mrhiViewport* viewport)
{
    return isfinite(viewport->x) && isfinite(viewport->y) && isfinite(viewport->width) &&
           isfinite(viewport->height) && viewport->width >= 0.0f && viewport->height >= 0.0f &&
           viewport->minDepth >= 0.0f && viewport->maxDepth <= 1.0f &&
           viewport->minDepth <= viewport->maxDepth;
}

// Whether a + b is at most an edge, exactly. A double sum rounds when
// the two lie far apart, so the error two-sum recovers decides a sum
// that lands on the edge: past it, or below it, the rounding cannot
// cross the edge.
MRHI_NODISCARD static bool IsSumWithin(double a, double b, double edge)
{
    double sum = a + b;
    double bPart = sum - a;
    double error = (a - (sum - bPart)) + (b - bPart);
    return sum < edge || (sum == edge && error <= 0.0);
}

// The limit a viewport passes, by WebGPU's ranges for a 2D texture limit
// (its size within the limit, its edges within twice it): the 2D
// texture dimension, or MRHI_WITHIN_LIMITS.
static size_t ViewportPast(const mrhiViewport* viewport, uint32_t textureDimension2d)
{
    double limit = (double)textureDimension2d;
    double range = 2.0 * limit;
    double x = (double)viewport->x;
    double y = (double)viewport->y;
    double width = (double)viewport->width;
    double height = (double)viewport->height;
    bool fits = x >= -range && y >= -range && width <= limit && height <= limit &&
                IsSumWithin(x, width, range - 1.0) && IsSumWithin(y, height, range - 1.0);
    return fits ? MRHI_WITHIN_LIMITS : offsetof(mrhiLimits, textureDimension2d);
}

mrhiResult mrhiPass_SetViewport(mrhiDevice* device, mrhiPassId id, const mrhiViewport* viewport)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (viewport == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = RenderPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (!IsViewportValid(viewport))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticViewport);
    }
    status = mrhiDevicePastLimit(device, ViewportPast(viewport, device->limits.textureDimension2d),
                                 ViewportPast(viewport, device->adapterLimits.textureDimension2d));
    if (status != mrhi_success)
    {
        return status;
    }
    mrhiCommand command = {.type = mrhiCommandViewport};
    return Record(device, pass, command, viewport, sizeof(*viewport));
}

mrhiResult mrhiPass_SetScissor(mrhiDevice* device, mrhiPassId id, const mrhiScissorRect* rect)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (rect == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = RenderPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if ((uint64_t)rect->x + rect->width > pass->width ||
        (uint64_t)rect->y + rect->height > pass->height)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticScissor);
    }
    mrhiCommand command = {
        .type = mrhiCommandScissor,
        .a = rect->x,
        .b = rect->y,
        .c = rect->width,
        .d = rect->height,
    };
    return Record(device, pass, command, nullptr, 0);
}

mrhiResult mrhiPass_SetBlendConstant(mrhiDevice* device, mrhiPassId id, const mrhiColor* color)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (color == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = RenderPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (!isfinite(color->red) || !isfinite(color->green) || !isfinite(color->blue) ||
        !isfinite(color->alpha))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticBlendConstant);
    }
    mrhiCommand command = {.type = mrhiCommandBlendConstant};
    return Record(device, pass, command, color, sizeof(*color));
}

mrhiResult mrhiPass_SetStencilReference(mrhiDevice* device, mrhiPassId id, uint32_t reference)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = RenderPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    mrhiCommand command = {.type = mrhiCommandStencilReference, .a = reference};
    return Record(device, pass, command, nullptr, 0);
}

// Records a labelled debug command: success, or the refusal. Groups
// balance over the calls made, a push or pop the arena had no room for
// counted too, so that a pass that found it full still ends.
static mrhiResult Label(mrhiDevice* device, mrhiPassId id, mrhiCommandType type, const char* label,
                        size_t length)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult valid = length == 0 ? mrhi_errorInvalid : mrhiCheckLabel(label, length);
    if (valid != mrhi_success)
    {
        return valid == mrhi_errorLimit ? mrhiDeviceOverLimit(device, mrhi_diagnosticDebugLabel)
                                        : mrhiDeviceMisuse(device, mrhi_diagnosticDebugLabel);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiRecordingPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (type == mrhiCommandPushDebugGroup)
    {
        ++pass->debugDepth;
    }
    // A build without labels checks them and records nothing.
    return MAUL_RHI_LABELS
               ? Record(device, pass, (mrhiCommand){.type = (uint16_t)type, .b = length}, label,
                        length)
               : mrhi_success;
}

mrhiResult mrhiPass_PushDebugGroup(mrhiDevice* device, mrhiPassId pass, const char* label,
                                   size_t labelLength)
{
    return Label(device, pass, mrhiCommandPushDebugGroup, label, labelLength);
}

mrhiResult mrhiPass_InsertDebugMarker(mrhiDevice* device, mrhiPassId pass, const char* label,
                                      size_t labelLength)
{
    return Label(device, pass, mrhiCommandDebugMarker, label, labelLength);
}

mrhiResult mrhiPass_PopDebugGroup(mrhiDevice* device, mrhiPassId id)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiRecordingPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (pass->debugDepth == 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticDebugGroupUnderflow);
    }
    --pass->debugDepth;
    mrhiCommand command = {.type = mrhiCommandPopDebugGroup};
    return MAUL_RHI_LABELS ? Record(device, pass, command, nullptr, 0) : mrhi_success;
}
