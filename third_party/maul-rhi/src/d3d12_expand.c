// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The arguments the D3D12 driver writes for indirect draws and
// dispatches (d3d12_expand.h). A pipeline reading the vertex information
// has a command signature that sets it from two words ahead of each
// record, so the library's kernel writes its records again with those
// words. All of
// a pass's are written before its first draw, between one move of the
// scratch buffer and the next, since a barrier between two draws would
// make the GPU finish the first before the second starts. A dispatch
// takes a multi-draw's records or those of many single draws, as a copy
// for each would cost the GPU about as much as the draw. The counts of a
// pass's indirect dispatches are checked the same way, in a dispatch of
// another kernel for each.

#include "d3d12_expand.h"

#include "d3d12_barrier.h"
#include "d3d12_resource.h"
#include "invariant.h"

// The words ahead of each record: the base vertex and the first instance.
#define INFO_WORDS 2

// The bytes of an indirect dispatch's counts.
#define COUNT_BYTES (3 * sizeof(uint32_t))

// The single draws one dispatch takes at most: 64 a workgroup.
#define MOST_BATCHED (64 * D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION)

// A kernel, and the device asked for it.
typedef struct KernelCall
{
    ID3D12Device* device;
    mrhiD3d12Kernel* kernel;
} KernelCall;

// A pass's commands from the first, and the pipeline set at each.
typedef struct Walk
{
    const mrhiD3d12Recorder* recorder;
    uint32_t chunk;
    uint32_t at;
    const mrhiD3d12Pipeline* pipeline;
} Walk;

MRHI_NODISCARD static bool IsMulti(const mrhiCommand* command)
{
    return command->type == mrhiCommandDrawIndirectCount ||
           command->type == mrhiCommandDrawIndexedIndirectCount;
}

MRHI_NODISCARD static bool IsIndexed(const mrhiCommand* command)
{
    return command->type == mrhiCommandDrawIndexedIndirect ||
           command->type == mrhiCommandDrawIndexedIndirectCount;
}

// The words of a draw's record, the last two its base vertex and first
// instance.
MRHI_NODISCARD static uint32_t WordsOf(const mrhiCommand* command)
{
    return (uint32_t)((IsIndexed(command) ? sizeof(D3D12_DRAW_INDEXED_ARGUMENTS)
                                          : sizeof(D3D12_DRAW_ARGUMENTS)) /
                      sizeof(uint32_t));
}

// The bytes a draw's records take in the scratch buffer.
MRHI_NODISCARD static uint64_t BytesOf(const mrhiCommand* command)
{
    uint64_t most = IsMulti(command) ? (uint32_t)(command->b >> 32) : 1;
    return most * (WordsOf(command) + INFO_WORDS) * sizeof(uint32_t);
}

// The next indirect draw whose pipeline reads the vertex information:
// NULL after the last.
static const mrhiCommand* Next(Walk* walk)
{
    const mrhiD3d12Recorder* recorder = walk->recorder;
    while (walk->chunk != 0)
    {
        const mrhiCommandChunk* chunk = &recorder->frame->chunks[walk->chunk - 1];
        while (walk->at < chunk->count)
        {
            const mrhiCommand* command = &chunk->commands[walk->at];
            walk->at += 1u + command->payload;
            switch (command->type)
            {
            case mrhiCommandGraphicsPipeline:
                walk->pipeline = &recorder->pipelines->pipelines[command->b - 1];
                break;
            case mrhiCommandDrawIndirect:
            case mrhiCommandDrawIndexedIndirect:
            case mrhiCommandDrawIndirectCount:
            case mrhiCommandDrawIndexedIndirectCount:
                if (walk->pipeline != nullptr && walk->pipeline->vertexInfo)
                {
                    return command;
                }
                break;
            default:
                break;
            }
        }
        walk->chunk = chunk->next;
        walk->at = 0;
    }
    return nullptr;
}

// Takes bytes of the slot's scratch buffer, making it at its first use:
// false, failing the frame, when it cannot.
MRHI_NODISCARD static bool TakeScratch(mrhiD3d12Recorder* recorder, uint64_t bytes,
                                       uint64_t* offsetOut)
{
    if (*recorder->scratch == nullptr)
    {
        // The kernels guarding dispatches and expanding draws write
        // it as a UAV.
        const mrhiBufferDef def = {
            .size = recorder->scratchBytes,
            .usage = mrhi_bufferStorage,
        };
        *recorder->scratch = mrhiD3d12CommitBuffer(recorder->objects, &def, nullptr);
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

// Queues the scratch buffer's transition to a state it is not in.
static void MoveScratch(mrhiD3d12Recorder* recorder, D3D12_RESOURCE_STATES state)
{
    if (recorder->scratchState != state)
    {
        mrhiD3d12Transition(recorder, *recorder->scratch, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                            recorder->scratchState, state);
        recorder->scratchState = state;
    }
}

// Asks D3D12 for a kernel: the one call that writes it.
static BOOL CALLBACK Ask(INIT_ONCE* once, void* given, void** unused)
{
    (void)once;
    (void)unused;
    const KernelCall* call = given;
    mrhiD3d12Kernel* kernel = call->kernel;
    if (SUCCEEDED(ID3D12Device_CreateRootSignature(call->device, 0, kernel->dxil, kernel->bytes,
                                                   &IID_ID3D12RootSignature,
                                                   (void**)&kernel->root)))
    {
        const D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {
            .pRootSignature = kernel->root,
            .CS = {kernel->dxil, kernel->bytes},
        };
        if (FAILED(ID3D12Device_CreateComputePipelineState(
                call->device, &desc, &IID_ID3D12PipelineState, (void**)&kernel->state)))
        {
            kernel->state = nullptr;
        }
    }
    return TRUE;
}

void mrhiD3d12MakeKernel(ID3D12Device* device, mrhiD3d12Kernel* kernel)
{
    KernelCall call = {.device = device, .kernel = kernel};
    (void)InitOnceExecuteOnce(&kernel->once, Ask, &call, nullptr);
}

// Sets a kernel on the list, which the pass's first pipeline replaces, and
// the next compute pipeline's own root signature: false, failing the frame,
// when D3D12 did not make it.
MRHI_NODISCARD static bool SetKernel(mrhiD3d12Recorder* recorder, const mrhiD3d12Kernel* kernel)
{
    if (kernel->state == nullptr)
    {
        mrhiD3d12RunOut(recorder, mrhi_diagnosticSubmitKernel);
        return false;
    }
    ID3D12GraphicsCommandList_SetComputeRootSignature(recorder->list, kernel->root);
    recorder->computeRoot = kernel->root;
    ID3D12GraphicsCommandList_SetPipelineState(recorder->list, kernel->state);
    return true;
}

// The kernel's root constants: the records a dispatch writes, the words
// of each, whether they follow one another, and then the first's byte.
typedef struct Batch
{
    uint32_t count;
    uint32_t words;
    uint32_t run;
    uint32_t first;
} Batch;

// Sets the kernel's view of a buffer the pass reads records from, made
// once a frame: false, failing the frame, past the slot's views. A view
// and not the buffer's address, by which the debug layer's GPU-based
// validation takes a transient for another that lay at the same place
// before it.
MRHI_NODISCARD static bool View(mrhiD3d12Recorder* recorder, mrhiD3d12Object* buffer)
{
    mrhiD3d12GpuRing* views = &recorder->views;
    if (buffer->records.ptr == 0)
    {
        if (views->taken == views->capacity)
        {
            mrhiD3d12RunOut(recorder, mrhi_diagnosticSubmitDescriptors);
            return false;
        }
        D3D12_RESOURCE_DESC desc;
        (void)ID3D12Resource_GetDesc(buffer->resource, &desc);
        const D3D12_SHADER_RESOURCE_VIEW_DESC view = {
            .Format = DXGI_FORMAT_R32_TYPELESS,
            .ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
            .Buffer = {.NumElements = (UINT)(desc.Width / sizeof(uint32_t)),
                       .Flags = D3D12_BUFFER_SRV_FLAG_RAW},
        };
        const D3D12_CPU_DESCRIPTOR_HANDLE cpu = {.ptr = views->cpu.ptr +
                                                        (SIZE_T)views->step * views->taken};
        buffer->records.ptr = views->gpu.ptr + (UINT64)views->step * views->taken;
        ++views->taken;
        ID3D12Device_CreateShaderResourceView(recorder->device, buffer->resource, &view, cpu);
    }
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(recorder->list, 1, buffer->records);
    return true;
}

// Writes the records of a batch from a buffer to a place in the scratch
// buffer with the library's kernel, which is set; those of single draws
// lie where the staging buffer names from a byte on.
static void Expand(mrhiD3d12Recorder* recorder, const Batch* batch, uint32_t object,
                   uint64_t places, uint64_t to)
{
    if (!View(recorder, &recorder->table[object - 1]))
    {
        return;
    }
    ID3D12GraphicsCommandList* list = recorder->list;
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(
        list, 0, sizeof(*batch) / sizeof(uint32_t), batch, 0);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(
        list, 2, ID3D12Resource_GetGPUVirtualAddress(recorder->staging) + places);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(
        list, 3, ID3D12Resource_GetGPUVirtualAddress(*recorder->scratch) + to);
    ID3D12GraphicsCommandList_Dispatch(list, (batch->count + 63) / 64, 1, 1);
}

// Notes in the staging buffer where a single draw's record lies. Each
// such draw is a command of the frame, which the room is for.
static void Place(mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    MRHI_ASSERT(command->c <= UINT32_MAX && recorder->placeCount < recorder->placeLimit);
    recorder->places[recorder->placeCount++] = (uint32_t)command->c;
}

// Writes the records of every draw of the walk from a place in the
// scratch buffer on: single draws one after another in one batch as long
// as they read one buffer and records of one size and a dispatch takes
// them.
static void Write(mrhiD3d12Recorder* recorder, Walk walk, uint64_t to)
{
    const mrhiCommand* command = Next(&walk);
    while (command != nullptr)
    {
        uint32_t object = command->a;
        uint64_t bytes = BytesOf(command);
        uint64_t places = recorder->placesAt + recorder->placeCount * sizeof(uint32_t);
        Batch batch = {.count = 1, .words = WordsOf(command)};
        if (IsMulti(command))
        {
            MRHI_ASSERT(command->c <= UINT32_MAX);
            batch.count = (uint32_t)(command->b >> 32);
            batch.run = 1;
            batch.first = (uint32_t)command->c;
            // Any bytes a root view may name: the kernel reads none.
            places = 0;
            command = Next(&walk);
        }
        else
        {
            Place(recorder, command);
            command = Next(&walk);
            while (command != nullptr && !IsMulti(command) && command->a == object &&
                   WordsOf(command) == batch.words && batch.count < MOST_BATCHED)
            {
                Place(recorder, command);
                ++batch.count;
                bytes += BytesOf(command);
                command = Next(&walk);
            }
        }
        Expand(recorder, &batch, object, places, to);
        to += bytes;
    }
}

// The draws that take their arguments from a buffer.
#define INDIRECT_DRAWS                                                                             \
    (MRHI_COMMAND_BIT(mrhiCommandDrawIndirect) |                                                   \
     MRHI_COMMAND_BIT(mrhiCommandDrawIndexedIndirect) |                                            \
     MRHI_COMMAND_BIT(mrhiCommandDrawIndirectCount) |                                              \
     MRHI_COMMAND_BIT(mrhiCommandDrawIndexedIndirectCount))

void mrhiD3d12ExpandPass(mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass)
{
    if ((pass->commandTypes & INDIRECT_DRAWS) == 0)
    {
        return;
    }
    const Walk first = {.recorder = recorder, .chunk = pass->firstChunk};
    uint64_t bytes = 0;
    Walk walk = first;
    for (const mrhiCommand* command = Next(&walk); command != nullptr; command = Next(&walk))
    {
        bytes += BytesOf(command);
        mrhiD3d12Use(recorder, command->a, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    uint64_t at = 0;
    if (bytes == 0 || !TakeScratch(recorder, bytes, &at))
    {
        return;
    }
    recorder->argumentsAt = at;
    MoveScratch(recorder, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    mrhiD3d12FlushBarriers(recorder);
    if (!SetKernel(recorder, recorder->expand))
    {
        return;
    }
    Write(recorder, first, at);
    MoveScratch(recorder, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
}

uint64_t mrhiD3d12TakeExpanded(mrhiD3d12Recorder* recorder, const mrhiCommand* command,
                               uint32_t draws)
{
    MRHI_ASSERT(recorder->scratchState == D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    uint64_t at = recorder->argumentsAt;
    recorder->argumentsAt += draws * BytesOf(command);
    return at;
}

// A pass's next indirect dispatch: NULL after the last.
static const mrhiCommand* NextDispatch(Walk* walk)
{
    const mrhiD3d12Recorder* recorder = walk->recorder;
    while (walk->chunk != 0)
    {
        const mrhiCommandChunk* chunk = &recorder->frame->chunks[walk->chunk - 1];
        while (walk->at < chunk->count)
        {
            const mrhiCommand* command = &chunk->commands[walk->at];
            walk->at += 1u + command->payload;
            if (command->type == mrhiCommandComputePipeline)
            {
                walk->pipeline = &recorder->pipelines->pipelines[command->b - 1];
            }
            // The core refuses a dispatch before its pass sets a pipeline.
            MRHI_ASSERT(command->type != mrhiCommandDispatchIndirect || walk->pipeline != nullptr);
            if (command->type == mrhiCommandDispatchIndirect && walk->pipeline != nullptr)
            {
                return command;
            }
        }
        walk->chunk = chunk->next;
        walk->at = 0;
    }
    return nullptr;
}

void mrhiD3d12GuardPass(mrhiD3d12Recorder* recorder, const mrhiDriverPass* pass)
{
    if ((pass->commandTypes & MRHI_COMMAND_BIT(mrhiCommandDispatchIndirect)) == 0)
    {
        return;
    }
    const Walk first = {.recorder = recorder, .chunk = pass->firstChunk};
    uint64_t bytes = 0;
    Walk walk = first;
    for (const mrhiCommand* command = NextDispatch(&walk); command != nullptr;
         command = NextDispatch(&walk))
    {
        bytes += COUNT_BYTES;
        mrhiD3d12Use(recorder, command->a, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    uint64_t at = 0;
    if (bytes == 0 || !TakeScratch(recorder, bytes, &at))
    {
        return;
    }
    recorder->argumentsAt = at;
    MoveScratch(recorder, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    mrhiD3d12FlushBarriers(recorder);
    if (!SetKernel(recorder, recorder->guard))
    {
        return;
    }
    ID3D12GraphicsCommandList* list = recorder->list;
    walk = first;
    for (const mrhiCommand* command = NextDispatch(&walk);
         command != nullptr && View(recorder, &recorder->table[command->a - 1]);
         command = NextDispatch(&walk))
    {
        MRHI_ASSERT(command->c <= UINT32_MAX);
        const uint32_t shape[4] = {recorder->workgroupsPerDimension, walk.pipeline->flatIndices,
                                   walk.pipeline->invocations, (uint32_t)command->c};
        ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(list, 0, 4, shape, 0);
        ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(
            list, 2, ID3D12Resource_GetGPUVirtualAddress(*recorder->scratch) + at);
        ID3D12GraphicsCommandList_Dispatch(list, 1, 1, 1);
        at += COUNT_BYTES;
    }
    MoveScratch(recorder, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
}

uint64_t mrhiD3d12TakeGuarded(mrhiD3d12Recorder* recorder)
{
    MRHI_ASSERT(recorder->scratchState == D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    uint64_t at = recorder->argumentsAt;
    recorder->argumentsAt += COUNT_BYTES;
    return at;
}
