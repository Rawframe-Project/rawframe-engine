// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Draws and dispatches: vertex and index buffers set per slot, recorded
// only where they change what the pass has set, and
// each draw or dispatch checked against the pass's state as WebGPU
// checks it: its pipeline, the tables that pipeline reads, and buffers
// large enough for the elements it names. Indirect forms check the
// same state and where their arguments lie, but not the arguments,
// which are on the GPU.

#include "encoder_core.h"

#include <stdckdint.h>
#include <string.h>

// A buffer of the open frame a pass declares with an access kind,
// resolving a range of it: its slot, or 0 with the refusal, misuse
// counted under its check. The one the pass has set there already (NULL for
// none) is known to be declared.
static uint32_t DeclaredRange(mrhiDevice* device, const mrhiFramePass* pass, mrhiResourceId id,
                              uint8_t kind, const mrhiCommand* had, uint64_t offset,
                              uint64_t* sizeInOut, mrhiResult* statusOut)
{
    uint32_t object = mrhiFindFrameResource(device, id);
    if (object == 0)
    {
        *statusOut = mrhi_errorStale;
        return 0;
    }
    // Only a buffer is declared with the vertex or index access.
    bool declared = (had != nullptr && had->b == object) ||
                    mrhiPassDeclares(device, pass, object, MRHI_KIND(kind), nullptr);
    uint64_t total = declared ? mrhiBufferBytesOf(&device->frameResources[object - 1]) : 0;
    uint64_t size = *sizeInOut == MRHI_WHOLE_SIZE && offset <= total ? total - offset : *sizeInOut;
    mrhiDiagnosticCode fault = !declared ? mrhi_diagnosticUndeclaredAccess
                               : offset > total || size > total - offset
                                   ? mrhi_diagnosticTransferRange
                                   : 0;
    if (fault != 0)
    {
        *statusOut = mrhiDeviceMisuse(device, fault);
        return 0;
    }
    *sizeInOut = size;
    return object;
}

// The commands that set a pass's vertex buffers, by slot.
static const mrhiCommand** VerticesOf(const mrhiDevice* device, mrhiPassId id)
{
    return &device->frameVertices[(size_t)(id.index1 - 1) * device->limits.vertexBuffers];
}

// Records a vertex or index buffer, unless the command that set the one
// before it in its place (NULL for none) set the same: false where the
// frame's commands are full, or a call of the pass found them so.
MRHI_NODISCARD static bool SetBuffer(mrhiDevice* device, mrhiFramePass* pass,
                                     const mrhiCommand** set, const mrhiCommand* wanted)
{
    const mrhiCommand* had = *set;
    if (pass->overflow == 0 && had != nullptr && had->a == wanted->a && had->b == wanted->b &&
        had->c == wanted->c && had->d == wanted->d)
    {
        return true;
    }
    mrhiCommand* record = mrhiTakeCommands(device, pass, (mrhiCommandType)wanted->type, 1);
    if (record == nullptr)
    {
        return false;
    }
    *record = *wanted;
    *set = record;
    return true;
}

mrhiResult mrhiPass_SetVertexBuffer(mrhiDevice* device, mrhiPassId id, uint32_t slot,
                                    mrhiResourceId resource, uint64_t offset, uint64_t size)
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
    status = MRHI_DEVICE_LIMIT(device, vertexBuffers, (uint64_t)slot + 1);
    if (status != mrhi_success)
    {
        return status;
    }
    if (offset % 4 != 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticTransferAlignment);
    }
    const mrhiCommand** set = &VerticesOf(device, id)[slot];
    uint32_t object =
        DeclaredRange(device, pass, resource, mrhi_accessVertex, *set, offset, &size, &status);
    if (object == 0)
    {
        return status;
    }
    const mrhiCommand wanted = {
        .type = mrhiCommandVertexBuffer,
        .a = slot,
        .b = object,
        .c = offset,
        .d = size,
    };
    if (!SetBuffer(device, pass, set, &wanted))
    {
        return mrhi_errorCapacity;
    }
    pass->vertexSlots = slot + 1 > pass->vertexSlots ? slot + 1 : pass->vertexSlots;
    return mrhi_success;
}

mrhiResult mrhiPass_SetIndexBuffer(mrhiDevice* device, mrhiPassId id, mrhiResourceId resource,
                                   mrhiIndexFormat format, uint64_t offset, uint64_t size)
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
    uint64_t width = format == mrhi_indexUint16 ? 2 : 4;
    if (mrhiWorkOf(pass) != mrhiWorkRender)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticRenderStateOutsideRenderPass);
    }
    if (format == mrhi_indexNone || (uint32_t)format > mrhi_indexUint32)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticIndexBufferFormat);
    }
    if (offset % width != 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticTransferAlignment);
    }
    uint32_t object = DeclaredRange(device, pass, resource, mrhi_accessIndex, pass->indices, offset,
                                    &size, &status);
    if (object == 0)
    {
        return status;
    }
    if (size % width != 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticTransferAlignment);
    }
    const mrhiCommand wanted = {
        .type = mrhiCommandIndexBuffer,
        .a = format,
        .b = object,
        .c = offset,
        .d = size,
    };
    return SetBuffer(device, pass, &pass->indices, &wanted) ? mrhi_success : mrhi_errorCapacity;
}

// Whether the pass's index buffer suits the pipeline, as WebGPU's
// indexed draws: one of any width for a list, and one of its strip index
// format for a strip, which a strip without one has not.
MRHI_NODISCARD static bool IndicesFit(const mrhiFramePass* pass, const mrhiPipelineSlot* slot)
{
    return pass->indices != nullptr &&
           (!slot->strip || slot->stripIndexFormat == (mrhiIndexFormat)pass->indices->a);
}

// The pass's pipeline, of a kind, with every table its reflection reads
// set under a container of the same digest, and bindings that may stand
// together: or NULL with the refusal.
static const mrhiPipelineSlot* ReadyToRun(mrhiDevice* device, mrhiFramePass* pass,
                                          mrhiResult* statusOut)
{
    if (pass->pipeline == 0)
    {
        *statusOut = mrhi_errorState;
        return nullptr;
    }
    if (!mrhiPoolIsLive(&device->pipelines, pass->pipeline, pass->pipelineGeneration))
    {
        *statusOut = mrhi_errorStale;
        return nullptr;
    }
    const mrhiPipelineSlot* slot = &device->pipelineSlots[pass->pipeline - 1];
    if (pass->tablesReady)
    {
        return slot;
    }
    const mrhiReflection* reflection = slot->reflection;
    uint32_t tables = 0;
    for (uint32_t i = 0; i < reflection->bindingCount; ++i)
    {
        tables |= 1u << reflection->bindings[i].table;
    }
    for (uint32_t table = 0; table < MRHI_TABLES; ++table)
    {
        if ((tables >> table & 1u) != 0 &&
            ((pass->tablesSet >> table & 1u) == 0 ||
             memcmp(pass->tableDigests[table], reflection->digest, MRHI_DIGEST_BYTES) != 0))
        {
            *statusOut = mrhi_errorState;
            return nullptr;
        }
    }
    if (!mrhiBindingsAgree(pass, reflection))
    {
        *statusOut = mrhiDeviceMisuse(device, mrhi_diagnosticBindingScope);
        return nullptr;
    }
    pass->tablesReady = true;
    return slot;
}

// Whether a vertex buffer of bytes holds count elements from first:
// every element's stride but the last's, which needs only the bytes its
// attributes reach. Up to 2^33 elements at a stride of up to 2^32 bytes
// can reach past 64 bits, and so past any buffer.
MRHI_NODISCARD static bool Holds(const mrhiVertexFacts* facts, uint64_t bytes, uint32_t first,
                                 uint32_t count)
{
    uint64_t elements = (uint64_t)first + count;
    uint64_t reach = 0;
    return elements == 0 ||
           (!ckd_mul(&reach, elements - 1, (uint64_t)facts->stride) &&
            !ckd_add(&reach, reach, (uint64_t)facts->lastStride) && reach <= bytes);
}

// Checks the pipeline's vertex buffers for a draw of vertices and
// instances: success, mrhi_errorState for a buffer not set, or
// mrhi_errorInvalid for one too small. An indexed draw names no
// vertices: which it reads depends on its indices.
static mrhiResult CheckVertexBuffers(const mrhiDevice* device, mrhiPassId id,
                                     const mrhiPipelineSlot* slot, uint32_t firstVertex,
                                     uint32_t vertexCount, uint32_t firstInstance,
                                     uint32_t instanceCount)
{
    uint32_t slots = device->limits.vertexBuffers;
    const mrhiVertexFacts* facts =
        &device->pipelineVertex[(size_t)(slot - device->pipelineSlots) * slots];
    const mrhiCommand* const* set = VerticesOf(device, id);
    mrhiResult status = mrhi_success;
    for (uint32_t i = 0; i < slot->vertexBufferCount && status != mrhi_errorState; ++i)
    {
        if (set[i] == nullptr)
        {
            status = mrhi_errorState;
        }
        else if (facts[i].stepMode == mrhi_stepInstance)
        {
            status = Holds(&facts[i], set[i]->d, firstInstance, instanceCount) ? status
                                                                               : mrhi_errorInvalid;
        }
        else
        {
            status =
                Holds(&facts[i], set[i]->d, firstVertex, vertexCount) ? status : mrhi_errorInvalid;
        }
    }
    return status;
}

// The render pass a draw records in, with its pipeline ready to run
// and its tables and vertex buffers within tablesPlusVertexBuffers: or
// NULL with the refusal.
static mrhiFramePass* DrawPass(mrhiDevice* device, mrhiPassId id, const mrhiPipelineSlot** slotOut,
                               mrhiResult* statusOut)
{
    mrhiFramePass* pass = mrhiRecordingPass(device, id, statusOut);
    if (pass == nullptr)
    {
        return nullptr;
    }
    if (mrhiWorkOf(pass) != mrhiWorkRender)
    {
        *statusOut = mrhiDeviceMisuse(device, mrhi_diagnosticRenderStateOutsideRenderPass);
        return nullptr;
    }
    *slotOut = ReadyToRun(device, pass, statusOut);
    if (*slotOut == nullptr)
    {
        return nullptr;
    }
    // As WebGPU's draw: the highest table and vertex buffer set, each
    // counted from 0, stay within tablesPlusVertexBuffers together,
    // whatever the pipeline reads.
    uint32_t tables = 0;
    for (uint32_t table = 0; table < MRHI_TABLES; ++table)
    {
        tables = (pass->tablesSet & (1u << table)) != 0 ? table + 1 : tables;
    }
    *statusOut =
        MRHI_DEVICE_LIMIT(device, tablesPlusVertexBuffers, (uint64_t)tables + pass->vertexSlots);
    return *statusOut == mrhi_success ? pass : nullptr;
}

mrhiResult mrhiPass_Draw(mrhiDevice* device, mrhiPassId id, uint32_t vertexCount,
                         uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    const mrhiPipelineSlot* slot = nullptr;
    mrhiFramePass* pass = DrawPass(device, id, &slot, &status);
    if (pass == nullptr)
    {
        return status;
    }
    status = CheckVertexBuffers(device, id, slot, firstVertex, vertexCount, firstInstance,
                                instanceCount);
    if (status != mrhi_success)
    {
        return status == mrhi_errorInvalid
                   ? mrhiDeviceMisuse(device, mrhi_diagnosticVertexBufferTooSmall)
                   : status;
    }
    mrhiCommand* record = mrhiTakeCommands(device, pass, mrhiCommandDraw, 1);
    if (record == nullptr)
    {
        return mrhi_errorCapacity;
    }
    *record = (mrhiCommand){
        .type = mrhiCommandDraw,
        .a = vertexCount,
        .b = instanceCount,
        .c = firstVertex,
        .d = firstInstance,
    };
    return mrhi_success;
}

mrhiResult mrhiPass_DrawIndexed(mrhiDevice* device, mrhiPassId id, uint32_t indexCount,
                                uint32_t instanceCount, uint32_t firstIndex, int32_t baseVertex,
                                uint32_t firstInstance)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    const mrhiPipelineSlot* slot = nullptr;
    mrhiFramePass* pass = DrawPass(device, id, &slot, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (!IndicesFit(pass, slot))
    {
        return mrhi_errorState;
    }
    status = CheckVertexBuffers(device, id, slot, 0, 0, firstInstance, instanceCount);
    uint64_t width = pass->indices->a == mrhi_indexUint16 ? 2 : 4;
    if (status == mrhi_success && (uint64_t)firstIndex + indexCount > pass->indices->d / width)
    {
        status = mrhi_errorInvalid;
    }
    if (status != mrhi_success)
    {
        return status == mrhi_errorInvalid
                   ? mrhiDeviceMisuse(device, mrhi_diagnosticVertexBufferTooSmall)
                   : status;
    }
    mrhiCommand* record = mrhiTakeCommands(device, pass, mrhiCommandDrawIndexed, 1);
    if (record == nullptr)
    {
        return mrhi_errorCapacity;
    }
    *record = (mrhiCommand){
        .type = mrhiCommandDrawIndexed,
        .a = indexCount,
        .b = instanceCount,
        .c = firstIndex | (uint64_t)(uint32_t)baseVertex << 32,
        .d = firstInstance,
    };
    return mrhi_success;
}

// Whether a dispatch of x by y by z workgroups keeps the flattened
// indices its entry point reads within 32 bits, as WebGPU's
// dispatchWorkgroups: its workgroups for workgroup_index, its
// invocations for global_invocation_index.
MRHI_NODISCARD static bool FlatIndicesFit(const mrhiShaderEntry* entry, uint32_t x, uint32_t y,
                                          uint32_t z)
{
    uint64_t workgroups = 0;
    bool past = ckd_mul(&workgroups, (uint64_t)x * y, (uint64_t)z) || workgroups > UINT32_MAX;
    if ((entry->builtins & mrhi_builtinWorkgroupIndex) != 0 && past)
    {
        return false;
    }
    uint64_t invocations = workgroups;
    for (size_t i = 0; i < 3; ++i)
    {
        past = past || ckd_mul(&invocations, invocations, (uint64_t)entry->workgroup[i]) ||
               invocations > UINT32_MAX;
    }
    return (entry->builtins & mrhi_builtinGlobalInvocationIndex) == 0 || !past;
}

mrhiResult mrhiPass_Dispatch(mrhiDevice* device, mrhiPassId id, uint32_t x, uint32_t y, uint32_t z)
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
    uint32_t largest = x > y ? (x > z ? x : z) : (y > z ? y : z);
    status = MRHI_DEVICE_LIMIT(device, workgroupsPerDimension, largest);
    if (status != mrhi_success)
    {
        return status;
    }
    const mrhiPipelineSlot* slot = ReadyToRun(device, pass, &status);
    if (slot == nullptr)
    {
        return status;
    }
    if (!FlatIndicesFit(&slot->reflection->entries[slot->entries[0]], x, y, z))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticDispatchIndexRange);
    }
    mrhiCommand* record = mrhiTakeCommands(device, pass, mrhiCommandDispatch, 1);
    if (record == nullptr)
    {
        return mrhi_errorCapacity;
    }
    *record = (mrhiCommand){.type = mrhiCommandDispatch,
                            .a = x,
                            .b = y,
                            .c = z,
                            .d = mrhiMayOverlap(device, pass, slot) ? 1 : 0};
    return mrhi_success;
}

// Checks the indirect arguments of bytes a command reads, then records
// the command, a dispatch with the pipeline it runs and a draw with NULL:
// success or the refusal. No pass writes a buffer it reads arguments from,
// so a dispatch waits for none because of its own.
static mrhiResult RecordIndirect(mrhiDevice* device, mrhiFramePass* pass, mrhiCommandType type,
                                 mrhiResourceId resource, uint64_t offset, uint64_t bytes,
                                 const mrhiPipelineSlot* dispatched)
{
    mrhiResult status = mrhi_success;
    if (offset % 4 != 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticTransferAlignment);
    }
    uint32_t object = DeclaredRange(device, pass, resource, mrhi_accessIndirect, nullptr, offset,
                                    &bytes, &status);
    if (object == 0)
    {
        return status;
    }
    mrhiCommand* record = mrhiTakeCommands(device, pass, type, 1);
    if (record == nullptr)
    {
        return mrhi_errorCapacity;
    }
    bool overlaps = dispatched != nullptr && mrhiMayOverlap(device, pass, dispatched);
    *record = (mrhiCommand){.type = type, .a = object, .c = offset, .d = overlaps ? 1 : 0};
    return mrhi_success;
}

// The pass of an indirect draw, recording, with what the draw reads set:
// a pipeline, each vertex buffer (no counts, so only whether each is
// set) and, for an indexed draw, an index buffer of the pipeline's strip
// index format.
static mrhiFramePass* IndirectPass(mrhiDevice* device, mrhiPassId id, bool indexed,
                                   mrhiResult* statusOut)
{
    const mrhiPipelineSlot* slot = nullptr;
    mrhiFramePass* pass = DrawPass(device, id, &slot, statusOut);
    if (pass == nullptr)
    {
        return nullptr;
    }
    if (indexed && !IndicesFit(pass, slot))
    {
        *statusOut = mrhi_errorState;
        return nullptr;
    }
    *statusOut = CheckVertexBuffers(device, id, slot, 0, 0, 0, 0);
    return *statusOut == mrhi_success ? pass : nullptr;
}

mrhiResult mrhiPass_DrawIndirect(mrhiDevice* device, mrhiPassId id, mrhiResourceId resource,
                                 uint64_t offset)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = IndirectPass(device, id, false, &status);
    return pass == nullptr ? status
                           : RecordIndirect(device, pass, mrhiCommandDrawIndirect, resource, offset,
                                            16, nullptr);
}

mrhiResult mrhiPass_DrawIndexedIndirect(mrhiDevice* device, mrhiPassId id, mrhiResourceId resource,
                                        uint64_t offset)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = IndirectPass(device, id, true, &status);
    return pass == nullptr ? status
                           : RecordIndirect(device, pass, mrhiCommandDrawIndexedIndirect, resource,
                                            offset, 20, nullptr);
}

// Records a counted multi-draw: maxCount packed records and a 32-bit
// count, each in a buffer the pass declares with the indirect access;
// or, without a count resource, which needs no feature, maxCount
// records all drawn.
static mrhiResult RecordCounted(mrhiDevice* device, mrhiPassId id, bool indexed,
                                mrhiResourceId resource, uint64_t offset,
                                mrhiResourceId countResource, uint64_t countOffset,
                                uint32_t maxCount)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    bool counts = countResource.index1 != 0;
    if (counts && !device->features.multiDrawIndirectCount)
    {
        return mrhi_errorUnsupported;
    }
    if (maxCount == 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticIndirectCountLimit);
    }
    if (maxCount > MRHI_MAX_INDIRECT_DRAWS)
    {
        return mrhiDeviceOverLimit(device, mrhi_diagnosticIndirectCountLimit);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = IndirectPass(device, id, indexed, &status);
    if (pass == nullptr)
    {
        return status;
    }
    uint64_t bytes = (uint64_t)maxCount * (indexed ? 20 : 16);
    uint64_t four = 4;
    if (offset % 4 != 0 || (counts && countOffset % 4 != 0))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticTransferAlignment);
    }
    uint32_t object = DeclaredRange(device, pass, resource, mrhi_accessIndirect, nullptr, offset,
                                    &bytes, &status);
    uint32_t count = object == 0 || !counts
                         ? 0
                         : DeclaredRange(device, pass, countResource, mrhi_accessIndirect, nullptr,
                                         countOffset, &four, &status);
    if (object == 0 || (counts && count == 0))
    {
        return status;
    }
    // The frame's counted draws stay within the limit, whatever other
    // passes take meanwhile; draws taken by a call that then finds the
    // commands full stay taken, the frame being full anyway.
    uint64_t taken = atomic_load_explicit(&device->countedTaken, memory_order_relaxed);
    do
    {
        if (maxCount > device->budgets.frameIndirectDraws - taken)
        {
            return mrhiDeviceFull(device, mrhi_diagnosticFrameIndirectDraws);
        }
    } while (!atomic_compare_exchange_weak_explicit(&device->countedTaken, &taken, taken + maxCount,
                                                    memory_order_relaxed, memory_order_relaxed));
    mrhiCommandType type =
        indexed ? mrhiCommandDrawIndexedIndirectCount : mrhiCommandDrawIndirectCount;
    mrhiCommand* record = mrhiTakeCommands(device, pass, type, 1);
    if (record == nullptr)
    {
        return mrhi_errorCapacity;
    }
    *record = (mrhiCommand){
        .type = (uint16_t)type,
        .a = object,
        .b = (uint64_t)maxCount << 32 | count,
        .c = offset,
        .d = counts ? countOffset : 0,
    };
    return mrhi_success;
}

mrhiResult mrhiPass_DrawIndirectCount(mrhiDevice* device, mrhiPassId pass, mrhiResourceId resource,
                                      uint64_t offset, mrhiResourceId countResource,
                                      uint64_t countOffset, uint32_t maxCount)
{
    return RecordCounted(device, pass, false, resource, offset, countResource, countOffset,
                         maxCount);
}

mrhiResult mrhiPass_DrawIndexedIndirectCount(mrhiDevice* device, mrhiPassId pass,
                                             mrhiResourceId resource, uint64_t offset,
                                             mrhiResourceId countResource, uint64_t countOffset,
                                             uint32_t maxCount)
{
    return RecordCounted(device, pass, true, resource, offset, countResource, countOffset,
                         maxCount);
}

mrhiResult mrhiPass_DispatchIndirect(mrhiDevice* device, mrhiPassId id, mrhiResourceId resource,
                                     uint64_t offset)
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
    const mrhiPipelineSlot* slot = ReadyToRun(device, pass, &status);
    if (slot == nullptr)
    {
        return status;
    }
    return RecordIndirect(device, pass, mrhiCommandDispatchIndirect, resource, offset, 12, slot);
}
