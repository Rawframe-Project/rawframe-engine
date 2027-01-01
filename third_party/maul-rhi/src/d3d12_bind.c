// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's bindings (d3d12_bind.h). A table takes its
// resource descriptors, and its sampler descriptors, together from the
// device's shader-visible heaps, each binding at the offset its pipeline's
// layout gives, and sets them as its descriptor tables. A uniform buffer
// is a constant buffer view, 256 bytes a unit as buffers are made; a
// storage buffer a raw unordered access view, read-only a raw shader
// resource view; a texture a view of the binding's shape; a sampler a copy
// of its descriptor. The views of textures and storage buffers are copied
// from those the device keeps (d3d12_kept.h); a uniform buffer's is
// written in place, as its offset often differs at each draw. A table the
// same as the last of its place takes that one's descriptors again, and
// one of the samplers of any before it, in an earlier frame too, takes
// those again (d3d12_samplers.h). Pipelines of one container share a root
// signature, so their tables and root blocks stay set between them; one of
// another
// container, or of another shader made from the same, has the tables the
// pass set for its container set again. A pipeline reading heaps points
// its heap tables at the pass's heap's regions, its shader resource and
// unordered access tables at the same descriptors. Each bind point keeps
// the buffers its tables use, moved to the states they need at the first
// draw or dispatch after the pipeline, a table or a buffer was set.

#include "d3d12_bind.h"

#include "d3d12_barrier.h"
#include "invariant.h"

#include <string.h>

// The bind point a pipeline uses: 0 for graphics, 1 for compute.
static uint32_t PointOf(const mrhiD3d12Pipeline* pipeline)
{
    return pipeline->compute ? 1 : 0;
}

static void SetConstants(const mrhiD3d12Recorder* recorder, UINT parameter, UINT words,
                         const void* data, UINT offset)
{
    if (recorder->pipeline->compute)
    {
        ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(recorder->list, parameter, words,
                                                               data, offset);
    }
    else
    {
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(recorder->list, parameter, words,
                                                                data, offset);
    }
}

static void SetTable(mrhiD3d12Recorder* recorder, UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE table)
{
    if (recorder->pipeline->compute)
    {
        MRHI_ASSERT(parameter < MRHI_D3D12_ROOT_PARAMETERS);
        ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(recorder->list, parameter, table);
    }
    else
    {
        ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(recorder->list, parameter, table);
    }
}

// Sets the pipeline's constants, the pass's root block and the heap
// tables, which a new root signature drops.
static void SetArguments(mrhiD3d12Recorder* recorder)
{
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    ID3D12GraphicsCommandList* list = recorder->list;
    const mrhiD3d12Layout* layout = &pipeline->layout;
    if (layout->constantsParameter != MRHI_D3D12_NO_PARAMETER)
    {
        SetConstants(recorder, layout->constantsParameter, layout->constantWords,
                     pipeline->constants, 0);
    }
    if (layout->rootParameter != MRHI_D3D12_NO_PARAMETER)
    {
        SetConstants(recorder, layout->rootParameter, layout->rootWords, recorder->root, 0);
    }
    // The core sets a pipeline reading heaps only in a pass with one.
    const D3D12_GPU_DESCRIPTOR_HANDLE heaps[MRHI_D3D12_HEAP_CLASSES] = {
        recorder->heapViews, recorder->heapViews, recorder->heapSamplerViews};
    for (uint32_t c = 0; c < MRHI_D3D12_HEAP_CLASSES; ++c)
    {
        if (layout->heapParameters[c] != MRHI_D3D12_NO_PARAMETER)
        {
            SetTable(recorder, layout->heapParameters[c], heaps[c]);
        }
    }
    if (!pipeline->compute)
    {
        ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, pipeline->topology);
        recorder->verticesChanged = true;
    }
}

// Sets a table's descriptors, those of its resources and its samplers.
static void SetBoth(mrhiD3d12Recorder* recorder, uint32_t table, const mrhiD3d12Table* last)
{
    const mrhiD3d12Layout* layout = &recorder->pipeline->layout;
    if (layout->resourceParameters[table] != MRHI_D3D12_NO_PARAMETER)
    {
        SetTable(recorder, layout->resourceParameters[table], last->views);
    }
    if (layout->samplerParameters[table] != MRHI_D3D12_NO_PARAMETER)
    {
        SetTable(recorder, layout->samplerParameters[table], last->samplers);
    }
}

// Sets again the tables the pass has set for the pipeline's container, which
// a new root signature drops and which stay set all the same.
static void SetKept(mrhiD3d12Recorder* recorder)
{
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    uint32_t point = PointOf(pipeline);
    for (uint32_t t = 0; t < MRHI_D3D12_TABLES; ++t)
    {
        const mrhiD3d12Table* last = &recorder->lastTables[point][t];
        if ((recorder->tablesSet[point] & (1u << t)) != 0 &&
            memcmp(last->pipeline->digest, pipeline->digest, MRHI_DIGEST_BYTES) == 0)
        {
            recorder->boundCounts[point][t] = last->boundCount;
            SetBoth(recorder, t, last);
        }
    }
}

void mrhiD3d12SetPipeline(mrhiD3d12Recorder* recorder, uint64_t handle)
{
    const mrhiD3d12Pipeline* pipeline = &recorder->pipelines->pipelines[handle - 1];
    recorder->pipeline = pipeline;
    recorder->buffersReady = false;
    ID3D12GraphicsCommandList* list = recorder->list;
    ID3D12GraphicsCommandList_SetPipelineState(list, pipeline->state);
    ID3D12RootSignature** root =
        pipeline->compute ? &recorder->computeRoot : &recorder->graphicsRoot;
    bool kept = *root == pipeline->root;
    if (!kept)
    {
        *root = pipeline->root;
        if (pipeline->compute)
        {
            ID3D12GraphicsCommandList_SetComputeRootSignature(list, pipeline->root);
        }
        else
        {
            ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, pipeline->root);
        }
        // D3D12 drops the root arguments set before.
        memset(recorder->boundCounts[PointOf(pipeline)], 0,
               sizeof(recorder->boundCounts[PointOf(pipeline)]));
    }
    SetArguments(recorder);
    if (!kept)
    {
        SetKept(recorder);
    }
}

void mrhiD3d12EnterHeap(mrhiD3d12Recorder* recorder, uint64_t heap)
{
    if (heap == 0)
    {
        return;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE views;
    D3D12_GPU_DESCRIPTOR_HANDLE samplers;
    (void)ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(recorder->views->places.heap,
                                                                  &views);
    (void)ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(recorder->samplers->heap,
                                                                  &samplers);
    recorder->heapViews.ptr =
        views.ptr + (UINT64)recorder->views->places.step * (heap - 1) * recorder->heapEntries;
    recorder->heapSamplerViews.ptr =
        samplers.ptr + (UINT64)recorder->samplers->step * (heap - 1) * recorder->heapSamplers;
}

// The pipeline's binding of a table's slot, looked for from a place on,
// which is left after it: tables mostly name their slots in order.
static const mrhiD3d12Binding* SlotOf(const mrhiD3d12Pipeline* pipeline, uint32_t table,
                                      uint32_t slot, uint32_t* at)
{
    for (uint32_t i = 0; i < pipeline->bindingCount; ++i)
    {
        *at = *at < pipeline->bindingCount ? *at : 0;
        const mrhiD3d12Binding* binding = &pipeline->bindings[(*at)++];
        if (binding->table == table && binding->slot == slot)
        {
            return binding;
        }
    }
    MRHI_ASSERT(false);
    return nullptr;
}

// The state a buffer binding of a kind needs.
static D3D12_RESOURCE_STATES StateOf(uint8_t kind)
{
    switch (kind)
    {
    case mrhi_bindingUniformBuffer:
        return D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    case mrhi_bindingReadOnlyStorageBuffer:
        return D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    default:
        return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    }
}

// Writes a buffer binding's view.
static void WriteBuffer(const mrhiD3d12Recorder* recorder, const mrhiCommandBinding* binding,
                        D3D12_CPU_DESCRIPTOR_HANDLE at)
{
    ID3D12Resource* resource = recorder->table[binding->object - 1].resource;
    if (binding->kind == mrhi_bindingUniformBuffer)
    {
        const D3D12_CONSTANT_BUFFER_VIEW_DESC desc = {
            .BufferLocation = ID3D12Resource_GetGPUVirtualAddress(resource) + binding->offset,
            .SizeInBytes =
                (UINT)((binding->size + D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT - 1) &
                       ~(uint64_t)(D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT - 1)),
        };
        ID3D12Device_CreateConstantBufferView(recorder->device, &desc, at);
        return;
    }
    const D3D12_BUFFER_SRV raw = {
        .FirstElement = binding->offset / sizeof(uint32_t),
        .NumElements = (UINT)(binding->size / sizeof(uint32_t)),
        .Flags = D3D12_BUFFER_SRV_FLAG_RAW,
    };
    if (binding->kind == mrhi_bindingReadOnlyStorageBuffer)
    {
        const D3D12_SHADER_RESOURCE_VIEW_DESC desc = {
            .Format = DXGI_FORMAT_R32_TYPELESS,
            .ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
            .Buffer = raw,
        };
        ID3D12Device_CreateShaderResourceView(recorder->device, resource, &desc, at);
        return;
    }
    const D3D12_UNORDERED_ACCESS_VIEW_DESC desc = {
        .Format = DXGI_FORMAT_R32_TYPELESS,
        .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
        .Buffer = {.FirstElement = raw.FirstElement,
                   .NumElements = raw.NumElements,
                   .Flags = D3D12_BUFFER_UAV_FLAG_RAW},
    };
    ID3D12Device_CreateUnorderedAccessView(recorder->device, resource, nullptr, &desc, at);
}

// Writes a texture binding's view of the shape the binding gives.
static void WriteTexture(const mrhiD3d12Recorder* recorder, const mrhiCommandBinding* binding,
                         D3D12_CPU_DESCRIPTOR_HANDLE at)
{
    const mrhiD3d12Object* object = &recorder->table[binding->object - 1];
    MRHI_ASSERT(object->texture != nullptr);
    const mrhiViewDef view = {
        .kind = binding->viewKind,
        .format = binding->viewFormat,
        .aspect = binding->aspect,
        .baseMip = binding->baseMip,
        .mipCount = binding->mipCount,
        .baseLayer = (uint32_t)binding->offset,
        .layerCount = (uint32_t)binding->size,
    };
    if (binding->kind == mrhi_bindingStorageTexture)
    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC desc = mrhiD3d12DescribeWrite(&view);
        ID3D12Device_CreateUnorderedAccessView(recorder->device, object->resource, nullptr, &desc,
                                               at);
    }
    else
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC desc =
            mrhiD3d12DescribeRead(&view, object->texture->sampleCount);
        ID3D12Device_CreateShaderResourceView(recorder->device, object->resource, &desc, at);
    }
}

// Gives a table its samplers, by their handles in the order of its sampler
// descriptors: those of a table of the frame with samplers of the same
// settings, or new ones. False when the ring has too few.
MRHI_NODISCARD static bool TakeSamplers(mrhiD3d12Recorder* recorder, const uint64_t* handles,
                                        uint32_t count, D3D12_GPU_DESCRIPTOR_HANDLE* atOut)
{
    uint64_t numbers[MRHI_MAX_TABLE_BINDINGS];
    for (uint32_t i = 0; i < count; ++i)
    {
        MRHI_ASSERT(handles[i] != 0);
        numbers[i] = recorder->objects->samplers[handles[i] - 1].number;
    }
    uint32_t first = 0;
    mrhiD3d12Samplers taken = mrhiD3d12TakeSamplers(recorder->samplerRuns, numbers, count, &first);
    if (taken == mrhiD3d12SamplersFull)
    {
        recorder->placesFull = true;
        mrhiD3d12RunOut(recorder, mrhi_diagnosticSubmitDescriptors);
        return false;
    }
    for (uint32_t i = 0; i < count && taken == mrhiD3d12SamplersNew; ++i)
    {
        ID3D12Device_CopyDescriptorsSimple(
            recorder->device, 1, mrhiD3d12CpuPlace(recorder->samplers, first + i),
            mrhiD3d12SamplerDescriptor(recorder->objects, handles[i]),
            D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    }
    *atOut = mrhiD3d12GpuPlace(recorder->samplers, first);
    return true;
}

// The descriptors a table is copied from and to, gathered for one call.
typedef struct Copies
{
    D3D12_CPU_DESCRIPTOR_HANDLE to[MRHI_MAX_TABLE_BINDINGS];
    D3D12_CPU_DESCRIPTOR_HANDLE from[MRHI_MAX_TABLE_BINDINGS];
    UINT count;
} Copies;

// Puts a buffer's or a texture's view at a table's place: gathers the copy
// of a kept one, or writes it there.
static void PutView(mrhiD3d12Recorder* recorder, const mrhiCommandBinding* binding,
                    D3D12_CPU_DESCRIPTOR_HANDLE to, Copies* copies)
{
    const mrhiD3d12Object* object = &recorder->table[binding->object - 1];
    D3D12_CPU_DESCRIPTOR_HANDLE at = to;
    if (binding->kind != mrhi_bindingUniformBuffer && object->number != 0)
    {
        bool found = mrhiD3d12FindKept(&recorder->objects->kept, object->number, binding, &at);
        if (at.ptr != 0)
        {
            copies->to[copies->count] = to;
            copies->from[copies->count++] = at;
        }
        if (found)
        {
            return;
        }
        at = at.ptr != 0 ? at : to;
    }
    if (object->texture != nullptr)
    {
        WriteTexture(recorder, binding, at);
    }
    else
    {
        WriteBuffer(recorder, binding, at);
    }
}

void mrhiD3d12BindTable(mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    MRHI_ASSERT(pipeline != nullptr && command->a < MRHI_D3D12_TABLES);
    uint32_t table = command->a;
    uint32_t point = PointOf(pipeline);
    uint32_t count = (uint32_t)command->b;
    MRHI_ASSERT(count <= MRHI_MAX_TABLE_BINDINGS);
    recorder->buffersReady = false;
    mrhiD3d12Table* last = &recorder->lastTables[point][table];
    if (last->command != nullptr && last->pipeline->root == pipeline->root &&
        last->command->b == count &&
        memcmp(&last->command[1], &command[1], count * sizeof(mrhiCommand)) == 0)
    {
        recorder->boundCounts[point][table] = last->boundCount;
        recorder->tablesSet[point] |= 1u << table;
        SetBoth(recorder, table, last);
        return;
    }
    last->command = nullptr;
    const mrhiD3d12Layout* layout = &pipeline->layout;
    uint32_t first = 0;
    if (!mrhiD3d12TakeViews(recorder->views, layout->resourceCounts[table], &first))
    {
        recorder->placesFull = true;
        mrhiD3d12RunOut(recorder, mrhi_diagnosticSubmitDescriptors);
        return;
    }
    mrhiD3d12Bound* bound = recorder->bound[point][table];
    uint32_t boundCount = 0;
    uint64_t samplers[MRHI_MAX_TABLE_BINDINGS] = {0};
    Copies copies;
    copies.count = 0;
    mrhiD3d12BeginKept(&recorder->objects->kept);
    uint32_t next = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        mrhiCommandBinding binding;
        memcpy(&binding, &command[1 + i], sizeof(binding));
        const mrhiD3d12Binding* slot = SlotOf(pipeline, table, binding.slot, &next);
        if (binding.kind == mrhi_bindingSampler)
        {
            MRHI_ASSERT(slot->offset < layout->samplerCounts[table]);
            samplers[slot->offset] = binding.offset;
            continue;
        }
        MRHI_ASSERT(slot->offset < layout->resourceCounts[table]);
        PutView(recorder, &binding,
                mrhiD3d12CpuPlace(&recorder->views->places, first + slot->offset), &copies);
        if (recorder->table[binding.object - 1].texture == nullptr)
        {
            bound[boundCount++] =
                (mrhiD3d12Bound){.object = binding.object, .state = StateOf(binding.kind)};
        }
    }
    if (copies.count > 0)
    {
        // Without sizes, each range is one descriptor.
        ID3D12Device_CopyDescriptors(recorder->device, copies.count, copies.to, nullptr,
                                     copies.count, copies.from, nullptr,
                                     D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    D3D12_GPU_DESCRIPTOR_HANDLE samplerTable = {0};
    if (layout->samplerParameters[table] != MRHI_D3D12_NO_PARAMETER &&
        !TakeSamplers(recorder, samplers, layout->samplerCounts[table], &samplerTable))
    {
        return;
    }
    recorder->boundCounts[point][table] = boundCount;
    *last = (mrhiD3d12Table){
        .command = command,
        .pipeline = pipeline,
        .views = mrhiD3d12GpuPlace(&recorder->views->places, first),
        .samplers = samplerTable,
        .boundCount = boundCount,
    };
    recorder->tablesSet[point] |= 1u << table;
    SetBoth(recorder, table, last);
}

void mrhiD3d12SetRootBlock(mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    // Kept whole; set as far as the pipeline reads, the rest with the
    // next pipeline that reads it.
    MRHI_ASSERT(command->a + command->b <= MRHI_MAX_CONTAINER_ROOT_BLOCK_BYTES);
    uint32_t first = (uint32_t)(command->a / sizeof(uint32_t));
    uint32_t end = first + (uint32_t)(command->b / sizeof(uint32_t));
    memcpy(recorder->root + command->a, &command[1], (size_t)command->b);
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    if (pipeline != nullptr && pipeline->layout.rootParameter != MRHI_D3D12_NO_PARAMETER &&
        first < pipeline->layout.rootWords)
    {
        end = end < pipeline->layout.rootWords ? end : pipeline->layout.rootWords;
        SetConstants(recorder, pipeline->layout.rootParameter, end - first,
                     recorder->root + command->a, first);
    }
}

void mrhiD3d12BindBuffer(mrhiD3d12Recorder* recorder, const mrhiCommand* command)
{
    uint32_t object = (uint32_t)command->b;
    MRHI_ASSERT(object != 0 && object <= recorder->frame->resourceCount);
    recorder->buffersReady = false;
    if (command->type == mrhiCommandIndexBuffer)
    {
        ID3D12Resource* resource = recorder->table[object - 1].resource;
        const D3D12_INDEX_BUFFER_VIEW view = {
            .BufferLocation = ID3D12Resource_GetGPUVirtualAddress(resource) + command->c,
            .SizeInBytes = (UINT)command->d,
            .Format = command->a == mrhi_indexUint16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT,
        };
        ID3D12GraphicsCommandList_IASetIndexBuffer(recorder->list, &view);
        recorder->indexObject = object;
        return;
    }
    MRHI_ASSERT(command->a < MRHI_D3D12_VERTEX_BUFFERS);
    recorder->vertices[command->a] =
        (mrhiD3d12Vertices){.object = object, .offset = command->c, .size = command->d};
    recorder->vertexSlots =
        command->a + 1 > recorder->vertexSlots ? command->a + 1 : recorder->vertexSlots;
    recorder->verticesChanged = true;
}

// Gives the list the vertex buffers the pass has set, with the pipeline's
// strides: from the first the list does not have so to the last.
static void SetVertices(mrhiD3d12Recorder* recorder)
{
    D3D12_VERTEX_BUFFER_VIEW views[MRHI_D3D12_VERTEX_BUFFERS] = {{0}};
    UINT first = recorder->vertexSlots;
    UINT end = 0;
    for (UINT i = 0; i < recorder->vertexSlots; ++i)
    {
        mrhiD3d12Vertices wanted = recorder->vertices[i];
        if (wanted.object == 0)
        {
            continue;
        }
        wanted.stride = recorder->pipeline->strides[i];
        const uint64_t made = mrhiVertexBytes(recorder->frame->resources[wanted.object - 1].size,
                                              &recorder->objects->vertexRoom);
        wanted.size =
            mrhiVertexRange(wanted.offset, wanted.size, made, &recorder->pipeline->elements[i]);
        mrhiD3d12Vertices* has = &recorder->listVertices[i];
        if (has->object != wanted.object || has->stride != wanted.stride ||
            has->offset != wanted.offset || has->size != wanted.size)
        {
            *has = wanted;
            first = first < i ? first : i;
            end = i + 1;
        }
    }
    for (UINT i = first; i < end; ++i)
    {
        const mrhiD3d12Vertices* vertices = &recorder->listVertices[i];
        if (vertices->object == 0)
        {
            continue;
        }
        ID3D12Resource* resource = recorder->table[vertices->object - 1].resource;
        views[i - first] = (D3D12_VERTEX_BUFFER_VIEW){
            .BufferLocation = ID3D12Resource_GetGPUVirtualAddress(resource) + vertices->offset,
            .SizeInBytes = (UINT)vertices->size,
            .StrideInBytes = vertices->stride,
        };
    }
    if (first < end)
    {
        ID3D12GraphicsCommandList_IASetVertexBuffers(recorder->list, first, end - first, views);
    }
    recorder->verticesChanged = false;
}

// Calls use for every buffer the pass has set, with the state its pipeline
// uses it in: whether each call said true.
MRHI_NODISCARD static bool ForEachBuffer(mrhiD3d12Recorder* recorder,
                                         bool (*use)(mrhiD3d12Recorder*, uint32_t,
                                                     D3D12_RESOURCE_STATES))
{
    const mrhiD3d12Pipeline* pipeline = recorder->pipeline;
    uint32_t point = PointOf(pipeline);
    bool all = true;
    for (uint32_t t = 0; t < MRHI_D3D12_TABLES; ++t)
    {
        for (uint32_t i = 0; i < recorder->boundCounts[point][t]; ++i)
        {
            const mrhiD3d12Bound* bound = &recorder->bound[point][t][i];
            all = use(recorder, bound->object, bound->state) && all;
        }
    }
    if (pipeline->compute)
    {
        return all;
    }
    if (recorder->indexObject != 0)
    {
        all = use(recorder, recorder->indexObject, D3D12_RESOURCE_STATE_INDEX_BUFFER) && all;
    }
    for (uint32_t i = 0; i < recorder->vertexSlots; ++i)
    {
        if (recorder->vertices[i].object != 0)
        {
            all = use(recorder, recorder->vertices[i].object,
                      D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER) &&
                  all;
        }
    }
    return all;
}

// Brings a buffer into a state.
MRHI_NODISCARD static bool Bring(mrhiD3d12Recorder* recorder, uint32_t object,
                                 D3D12_RESOURCE_STATES state)
{
    mrhiD3d12Use(recorder, object, state);
    return true;
}

// Whether a buffer is in a state already.
MRHI_NODISCARD static bool IsThere(mrhiD3d12Recorder* recorder, uint32_t object,
                                   D3D12_RESOURCE_STATES state)
{
    return mrhiD3d12IsReady(recorder, object, state);
}

void mrhiD3d12Ready(mrhiD3d12Recorder* recorder)
{
    MRHI_ASSERT(recorder->pipeline != nullptr);
    if (!recorder->buffersReady)
    {
        recorder->buffersReady = ForEachBuffer(recorder, Bring);
        if (!recorder->pipeline->compute && recorder->verticesChanged)
        {
            SetVertices(recorder);
        }
    }
    // What was set since would have to be brought there first.
    MRHI_ASSERT(recorder->pipeline->compute || !recorder->verticesChanged);
    MRHI_ASSERT(ForEachBuffer(recorder, IsThere));
    mrhiD3d12FlushBarriers(recorder);
}
