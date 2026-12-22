// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's draws (d3d12_draw.h). D3D12's vertex and instance
// ids leave out the first vertex and instance, so a pipeline whose
// vertex entry reads them gets them as root constants: set before a
// direct draw, and for an indirect one copied from its arguments into
// the slot's scratch buffer ahead of them, where the pipeline's command
// signature sets them. Other indirect draws read their arguments in
// place; an indirect dispatch reads a copy of its counts in the scratch
// buffer, which the library's guard kernel zeroed when one passes the
// workgroup limit. A resolve copies the queries the frame wrote,
// occlusion as D3D12's binary occlusion (0 or 1) and timestamps in the
// queue's ticks, and zeros for the others, which D3D12 would leave
// undefined.

#include "d3d12_draw.h"

#include "d3d12_barrier.h"
#include "d3d12_bind.h"
#include "d3d12_copy.h"
#include "d3d12_resource.h"
#include "invariant.h"

#include "maul-rhi/encoder.h"

#include <stddef.h>
#include <string.h>

void mrhiD3d12SetState(const mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    ID3D12GraphicsCommandList* list = recorder->list;
    switch (command->type)
    {
    case mrhiCommandViewport:
    {
        mrhiViewport viewport;
        memcpy(&viewport, &command[1], sizeof(viewport));
        const D3D12_VIEWPORT set = {viewport.x,      viewport.y,        viewport.width,
                                    viewport.height, viewport.minDepth, viewport.maxDepth};
        ID3D12GraphicsCommandList_RSSetViewports(list, 1, &set);
        break;
    }
    case mrhiCommandScissor:
    {
        const D3D12_RECT scissor = {(LONG)command->a, (LONG)command->b,
                                    (LONG)(command->a + command->c),
                                    (LONG)(command->b + command->d)};
        ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &scissor);
        break;
    }
    case mrhiCommandBlendConstant:
    {
        mrhiColor color;
        memcpy(&color, &command[1], sizeof(color));
        const FLOAT factor[4] = {color.red, color.green, color.blue, color.alpha};
        ID3D12GraphicsCommandList_OMSetBlendFactor(list, factor);
        break;
    }
    default:
        MRHI_ASSERT(command->type == mrhiCommandStencilReference);
        ID3D12GraphicsCommandList_OMSetStencilRef(list, command->a);
        break;
    }
}

// Sets the vertex information a direct draw's pipeline reads.
static void SetVertexInfo(const mrhiD3d12Recorder* recorder, int32_t baseVertex,
                          uint32_t firstInstance)
{
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    if (pipeline->vertexInfo)
    {
        const uint32_t words[2] = {(uint32_t)baseVertex, firstInstance};
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(
            recorder->list, pipeline->layout.vertexInfoParameter, 2, words, 0);
    }
}

// Takes bytes of the slot's scratch buffer, making it at its first use:
// false, failing the frame, when it cannot.
MRHI_NODISCARD static bool TakeScratch(mrhiD3d12Recorder* recorder, uint64_t bytes,
                                       uint64_t* offsetOut)
{
    if (*recorder->scratch == nullptr)
    {
        // The kernels guarding dispatches and expanding counted draws
        // write it as a UAV.
        const mrhiBufferDef def = {
            .size = recorder->scratchBytes,
            .usage = mrhi_bufferStorage,
        };
        *recorder->scratch = mrhiD3d12CommitBuffer(recorder->objects, &def);
    }
    if (*recorder->scratch == nullptr || recorder->scratchBytes - recorder->scratchUsed < bytes)
    {
        mrhiD3d12RunOut(recorder, mrhi_diagnosticSubmitScratch);
        return false;
    }
    *offsetOut = recorder->scratchUsed;
    recorder->scratchUsed += bytes;
    return true;
}

static void MoveScratch(mrhiD3d12Recorder* recorder, D3D12_RESOURCE_STATES state)
{
    if (recorder->scratchState != state)
    {
        mrhiD3d12Transition(recorder, *recorder->scratch, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                            recorder->scratchState, state);
        recorder->scratchState = state;
    }
}

// An indirect draw whose pipeline reads the vertex information: its
// base vertex and first instance copied ahead of its arguments.
static void DrawWithInfo(mrhiD3d12Recorder* recorder, uint32_t object, uint64_t offset,
                         bool indexed)
{
    // The draw's arguments, and where the base vertex and first
    // instance lie in them.
    uint64_t bytes = indexed ? sizeof(D3D12_DRAW_INDEXED_ARGUMENTS) : sizeof(D3D12_DRAW_ARGUMENTS);
    uint64_t info = indexed ? 3 * sizeof(uint32_t) : 2 * sizeof(uint32_t);
    uint64_t at = 0;
    if (!TakeScratch(recorder, 2 * sizeof(uint32_t) + bytes, &at))
    {
        return;
    }
    mrhiD3d12Use(recorder, object, D3D12_RESOURCE_STATE_COPY_SOURCE);
    MoveScratch(recorder, D3D12_RESOURCE_STATE_COPY_DEST);
    mrhiD3d12FlushBarriers(recorder);
    ID3D12Resource* arguments = recorder->table[object - 1].resource;
    ID3D12Resource* scratch = *recorder->scratch;
    ID3D12GraphicsCommandList_CopyBufferRegion(recorder->list, scratch, at, arguments,
                                               offset + info, 2 * sizeof(uint32_t));
    ID3D12GraphicsCommandList_CopyBufferRegion(recorder->list, scratch, at + 2 * sizeof(uint32_t),
                                               arguments, offset, bytes);
    MoveScratch(recorder, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    mrhiD3d12Ready(recorder);
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    ID3D12GraphicsCommandList_ExecuteIndirect(recorder->list,
                                              indexed ? pipeline->drawIndexed : pipeline->draw, 1,
                                              scratch, at, nullptr, 0);
}

// An indirect draw or dispatch reading its arguments in place.
static void Indirect(mrhiD3d12Recorder* recorder, uint32_t object, uint64_t offset,
                     mrhiD3d12Indirect kind)
{
    mrhiD3d12Use(recorder, object, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    mrhiD3d12Ready(recorder);
    ID3D12GraphicsCommandList_ExecuteIndirect(recorder->list, recorder->signatures[kind], 1,
                                              recorder->table[object - 1].resource, offset, nullptr,
                                              0);
}

// An indirect dispatch, as WebGPU's: its counts first copied into the
// scratch buffer by the library's kernel, or zeros there when one passes
// workgroupsPerDimension, since D3D12 leaves such a dispatch undefined,
// or when they pass 2^32 - 1 workgroups, or invocations, for a pipeline
// reading a flattened index. The kernel replaces the compute root
// signature and pipeline, which are set again before the dispatch.
static void GuardedDispatch(mrhiD3d12Recorder* recorder, uint32_t object, uint64_t offset)
{
    ID3D12GraphicsCommandList* list = recorder->list;
    uint64_t at = 0;
    if (!TakeScratch(recorder, 3 * sizeof(uint32_t), &at))
    {
        return;
    }
    mrhiD3d12OrderDispatch(recorder);
    mrhiD3d12Use(recorder, object, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    MoveScratch(recorder, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    mrhiD3d12FlushBarriers(recorder);
    ID3D12GraphicsCommandList_SetComputeRootSignature(list, recorder->guardRoot);
    recorder->computeRoot = recorder->guardRoot;
    ID3D12GraphicsCommandList_SetPipelineState(list, recorder->guard);
    const uint32_t shape[3] = {recorder->workgroupsPerDimension, recorder->pipeline->flatIndices,
                               recorder->pipeline->invocations};
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(list, 0, 3, shape, 0);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(
        list, 1,
        ID3D12Resource_GetGPUVirtualAddress(recorder->table[object - 1].resource) + offset);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(
        list, 2, ID3D12Resource_GetGPUVirtualAddress(*recorder->scratch) + at);
    ID3D12GraphicsCommandList_Dispatch(list, 1, 1, 1);
    mrhiD3d12RestoreCompute(recorder);
    MoveScratch(recorder, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    mrhiD3d12Ready(recorder);
    ID3D12GraphicsCommandList_ExecuteIndirect(list, recorder->signatures[mrhiD3d12IndirectDispatch],
                                              1, *recorder->scratch, at, nullptr, 0);
}

// A counted multi-draw, reading its records in place; or, for a
// pipeline reading the vertex information, its records first expanded
// into the scratch buffer by the library's kernel, each after a copy
// of its base vertex and first instance for the pipeline's command
// signature. Without a count, ExecuteIndirect has no count buffer and
// draws the most.
static void Counted(mrhiD3d12Recorder* recorder, const mrhiCommand* command, bool indexed,
                    bool expanded)
{
    ID3D12GraphicsCommandList* list = recorder->list;
    uint32_t object = command->a;
    uint32_t count = (uint32_t)command->b;
    uint32_t most = (uint32_t)(command->b >> 32);
    ID3D12Resource* records = recorder->table[object - 1].resource;
    ID3D12Resource* counts = count == 0 ? nullptr : recorder->table[count - 1].resource;
    if (!expanded)
    {
        mrhiD3d12Use(recorder, object, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        if (count != 0)
        {
            mrhiD3d12Use(recorder, count, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        }
        mrhiD3d12Ready(recorder);
        ID3D12GraphicsCommandList_ExecuteIndirect(
            list,
            recorder->signatures[indexed ? mrhiD3d12IndirectDrawIndexed : mrhiD3d12IndirectDraw],
            most, records, command->c, counts, command->d);
        return;
    }
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    // A record's words, and where its base vertex and first instance lie.
    uint32_t words = indexed ? 5 : 4;
    uint32_t first = indexed ? 3 : 2;
    uint64_t at = 0;
    if (!TakeScratch(recorder, (uint64_t)most * (words + 2) * sizeof(uint32_t), &at))
    {
        return;
    }
    mrhiD3d12Use(recorder, object, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    MoveScratch(recorder, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    mrhiD3d12FlushBarriers(recorder);
    // The kernel replaces the compute root signature, so the next compute
    // pipeline sets its own again, and the graphics pipeline state, which
    // is set back after it.
    ID3D12GraphicsCommandList_SetComputeRootSignature(list, recorder->expandRoot);
    recorder->computeRoot = recorder->expandRoot;
    memset(recorder->boundCounts[1], 0, sizeof(recorder->boundCounts[1]));
    recorder->computeTablesSet = 0;
    ID3D12GraphicsCommandList_SetPipelineState(list, recorder->expand);
    const uint32_t shape[3] = {most, words, first};
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(list, 0, 3, shape, 0);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(
        list, 1, ID3D12Resource_GetGPUVirtualAddress(records) + command->c);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(
        list, 2, ID3D12Resource_GetGPUVirtualAddress(*recorder->scratch) + at);
    ID3D12GraphicsCommandList_Dispatch(list, (most + 63) / 64, 1, 1);
    ID3D12GraphicsCommandList_SetPipelineState(list, pipeline->state);
    MoveScratch(recorder, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    if (count != 0)
    {
        mrhiD3d12Use(recorder, count, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    }
    mrhiD3d12Ready(recorder);
    ID3D12GraphicsCommandList_ExecuteIndirect(list,
                                              indexed ? pipeline->drawIndexed : pipeline->draw,
                                              most, *recorder->scratch, at, counts, command->d);
}

void mrhiD3d12Draw(mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    ID3D12GraphicsCommandList* list = recorder->list;
    bool info = recorder->pipeline != nullptr && recorder->pipeline->vertexInfo;
    switch (command->type)
    {
    case mrhiCommandDraw:
        mrhiD3d12Ready(recorder);
        SetVertexInfo(recorder, (int32_t)command->c, (uint32_t)command->d);
        ID3D12GraphicsCommandList_DrawInstanced(list, command->a, (UINT)command->b,
                                                (UINT)command->c, (UINT)command->d);
        break;
    case mrhiCommandDrawIndexed:
    {
        int32_t baseVertex = (int32_t)(uint32_t)(command->c >> 32);
        mrhiD3d12Ready(recorder);
        SetVertexInfo(recorder, baseVertex, (uint32_t)command->d);
        ID3D12GraphicsCommandList_DrawIndexedInstanced(list, command->a, (UINT)command->b,
                                                       (UINT)(uint32_t)command->c, baseVertex,
                                                       (UINT)command->d);
        break;
    }
    case mrhiCommandDispatch:
        mrhiD3d12OrderDispatch(recorder);
        mrhiD3d12Ready(recorder);
        ID3D12GraphicsCommandList_Dispatch(list, command->a, (UINT)command->b, (UINT)command->c);
        break;
    case mrhiCommandDrawIndirect:
    case mrhiCommandDrawIndexedIndirect:
    {
        bool indexed = command->type == mrhiCommandDrawIndexedIndirect;
        if (info)
        {
            DrawWithInfo(recorder, command->a, command->c, indexed);
        }
        else
        {
            Indirect(recorder, command->a, command->c,
                     indexed ? mrhiD3d12IndirectDrawIndexed : mrhiD3d12IndirectDraw);
        }
        break;
    }
    case mrhiCommandDrawIndirectCount:
    case mrhiCommandDrawIndexedIndirectCount:
        Counted(recorder, command, command->type == mrhiCommandDrawIndexedIndirectCount, info);
        break;
    default:
        MRHI_ASSERT(command->type == mrhiCommandDispatchIndirect);
        GuardedDispatch(recorder, command->a, command->c);
        break;
    }
}

static mrhiD3d12QuerySet* SetOf(const mrhiD3d12Recorder* recorder, uint64_t handle)
{
    MRHI_ASSERT(handle != 0 && handle <= recorder->objects->querySetSlots.capacity);
    return &recorder->objects->querySets[handle - 1];
}

// Marks a query written by the frame, forgetting what earlier frames
// wrote.
static void Mark(const mrhiD3d12Recorder* recorder, mrhiD3d12QuerySet* set, uint32_t query)
{
    if (set->serial != recorder->serial)
    {
        set->serial = recorder->serial;
        memset(set->written, 0, sizeof(set->written));
    }
    set->written[query / 64] |= UINT64_C(1) << (query % 64);
}

MRHI_NODISCARD static bool IsWritten(const mrhiD3d12Recorder* recorder,
                                     const mrhiD3d12QuerySet* set, uint32_t query)
{
    return set->serial == recorder->serial && (set->written[query / 64] >> (query % 64) & 1u) != 0;
}

// Zeros the geometry and tessellation counters of a run of resolved
// pipeline statistics, after the resolve: the library's pipelines run no
// such stage and the contract gives 0, but a driver may count one (an
// AMD Radeon integrated GPU counts a geometry invocation per draw).
static void ZeroUnranStages(const mrhiD3d12Recorder* recorder, ID3D12Resource* buffer,
                            uint64_t offset, uint32_t run, uint64_t stride)
{
    ID3D12GraphicsCommandList2* list = nullptr;
    if (FAILED(ID3D12GraphicsCommandList_QueryInterface(
            recorder->list, &IID_ID3D12GraphicsCommandList2, (void**)&list)))
    {
        return;
    }
    static const size_t kCounters[] = {
        offsetof(D3D12_QUERY_DATA_PIPELINE_STATISTICS, GSInvocations),
        offsetof(D3D12_QUERY_DATA_PIPELINE_STATISTICS, GSPrimitives),
        offsetof(D3D12_QUERY_DATA_PIPELINE_STATISTICS, HSInvocations),
        offsetof(D3D12_QUERY_DATA_PIPELINE_STATISTICS, DSInvocations),
    };
    enum
    {
        WORDS = 2 * (sizeof(kCounters) / sizeof(kCounters[0])),
    };
    D3D12_WRITEBUFFERIMMEDIATE_PARAMETER words[WORDS];
    D3D12_WRITEBUFFERIMMEDIATE_MODE modes[WORDS];
    D3D12_GPU_VIRTUAL_ADDRESS base = ID3D12Resource_GetGPUVirtualAddress(buffer) + offset;
    for (uint32_t query = 0; query < run; ++query)
    {
        for (uint32_t w = 0; w < WORDS; ++w)
        {
            // After the resolve has written the counters.
            words[w] = (D3D12_WRITEBUFFERIMMEDIATE_PARAMETER){
                .Dest = base + query * stride + kCounters[w / 2] + (w % 2) * sizeof(uint32_t),
                .Value = 0};
            modes[w] = D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT;
        }
        ID3D12GraphicsCommandList2_WriteBufferImmediate(list, WORDS, words, modes);
    }
    ID3D12GraphicsCommandList2_Release(list);
}

// Resolves the queries the frame wrote and copies zeros for the others,
// in runs of either.
static void Resolve(mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    const mrhiD3d12QuerySet* set = SetOf(recorder, command->b);
    uint32_t object = command->a;
    mrhiD3d12Use(recorder, object, D3D12_RESOURCE_STATE_COPY_DEST);
    mrhiD3d12FlushBarriers(recorder);
    ID3D12Resource* buffer = recorder->table[object - 1].resource;
    uint32_t first = (uint32_t)command->c;
    uint32_t count = (uint32_t)(command->c >> 32);
    uint64_t stride = set->stride;
    uint32_t i = 0;
    while (i < count)
    {
        bool written = IsWritten(recorder, set, first + i);
        uint32_t run = 1;
        while (i + run < count && IsWritten(recorder, set, first + i + run) == written)
        {
            ++run;
        }
        uint64_t offset = command->d + i * stride;
        if (written)
        {
            ID3D12GraphicsCommandList_ResolveQueryData(recorder->list, set->heap, set->type,
                                                       first + i, run, buffer, offset);
            if (set->type == D3D12_QUERY_TYPE_PIPELINE_STATISTICS)
            {
                ZeroUnranStages(recorder, buffer, offset, run, stride);
            }
        }
        else
        {
            mrhiD3d12CopyZeros(recorder, buffer, offset, run * stride);
        }
        i += run;
    }
}

void mrhiD3d12PassTimestamp(const mrhiD3d12Recorder* recorder, bool end)
{
    const mrhiDriverPass* pass = recorder->pass;
    uint32_t query = end ? pass->timestampEnd : pass->timestampBegin;
    if (pass->timestampSet == 0 || query == MRHI_NO_QUERY)
    {
        return;
    }
    mrhiD3d12QuerySet* set = SetOf(recorder, pass->timestampSet);
    Mark(recorder, set, query);
    ID3D12GraphicsCommandList_EndQuery(recorder->list, set->heap, D3D12_QUERY_TYPE_TIMESTAMP,
                                       query);
}

void mrhiD3d12Query(mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    switch (command->type)
    {
    case mrhiCommandBeginOcclusionQuery:
    {
        mrhiD3d12QuerySet* set = SetOf(recorder, command->b);
        Mark(recorder, set, command->a);
        recorder->openQuery = command->a;
        ID3D12GraphicsCommandList_BeginQuery(recorder->list, set->heap,
                                             D3D12_QUERY_TYPE_BINARY_OCCLUSION, command->a);
        break;
    }
    case mrhiCommandEndOcclusionQuery:
        ID3D12GraphicsCommandList_EndQuery(recorder->list,
                                           SetOf(recorder, recorder->pass->occlusionSet)->heap,
                                           D3D12_QUERY_TYPE_BINARY_OCCLUSION, recorder->openQuery);
        break;
    case mrhiCommandBeginStatisticsQuery:
    {
        mrhiD3d12QuerySet* set = SetOf(recorder, command->b);
        Mark(recorder, set, command->a);
        ID3D12GraphicsCommandList_BeginQuery(recorder->list, set->heap,
                                             D3D12_QUERY_TYPE_PIPELINE_STATISTICS, command->a);
        break;
    }
    case mrhiCommandEndStatisticsQuery:
        ID3D12GraphicsCommandList_EndQuery(recorder->list, SetOf(recorder, command->b)->heap,
                                           D3D12_QUERY_TYPE_PIPELINE_STATISTICS, command->a);
        break;
    default:
        Resolve(recorder, command);
        break;
    }
}
