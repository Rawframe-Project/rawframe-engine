// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's shaders and pipelines. An entry's MSL is compiled when
// the first pipeline needs it, on that pipeline's thread, without fast
// math, which the family's floating-point rules forbid; a metallib
// carries the choices its cook made. Each entry point is a function of
// its own name, specialized with the pipeline's constants as function
// constants of their ids; the ones a pipeline leaves out keep the
// defaults written in the code.

#include "metal_pipeline.h"

#include "allocator.h"
#include "container.h"
#include "invariant.h"
#include "metal_names.h"
#include "reflection.h"

#include <os/lock.h>
#include <stdalign.h>
#include <string.h>

// An entry's code: where its MSL lies in the shader's, and its library, once
// the first pipeline has had it compiled, or nil for one Metal refused. The
// lock is held for the compile, so that threads that need the entry at once
// compile it once.
typedef struct MetalEntry
{
    os_unfair_lock lock;
    bool compiled;
    uint32_t mslOffset;
    uint32_t mslLength;
    id<MTLLibrary> library;
} MetalEntry;

// A shader: its label, its container's MSL, which is one copy however many
// entries name a part of it (NULL with a metallib), its entries' code, the
// root block's buffer index, each entry's buffer sizes index and each
// binding's index in its class.
typedef struct MetalShader
{
    size_t bytes;
    uint32_t entryCount;
    uint32_t bindingCount;
    uint8_t root;
    bool freeMath;
    mrhiMetalHeaps heaps;
    NSString* label;
    const uint8_t* msl;
    MetalEntry* entries;
    uint8_t* sizes;
    uint8_t* indices;
} MetalShader;

static uint64_t HandleOf(const void* pointer)
{
    return (uint64_t)(uintptr_t)pointer;
}

static void* PointerOf(uint64_t handle)
{
    MRHI_ASSERT(handle != 0);
    return (void*)(uintptr_t)handle;
}

MTLCompileOptions* mrhiMetalCompileOptions(id<MTLDevice> device, bool freeMath)
{
    MTLCompileOptions* options = [[[MTLCompileOptions alloc] init] autorelease];
    // Without it the compiler ignores the mark on a position, in any mode.
    options.preserveInvariance = YES;
    if (@available(macOS 15.0, iOS 18.0, *))
    {
        // Metal has the relaxed mode for Apple's own GPUs, and the fast
        // functions keep NaN and infinity from this family on.
        const bool relaxed = freeMath && [device supportsFamily:MTLGPUFamilyApple4];
        options.mathMode = relaxed ? MTLMathModeRelaxed : MTLMathModeSafe;
        // The safe mode leaves the functions fast: sqrt, for one, is then
        // a unit in the last place off on many normal inputs.
        options.mathFloatingPointFunctions =
            relaxed ? MTLMathFloatingPointFunctionsFast : MTLMathFloatingPointFunctionsPrecise;
    }
    else
    {
        // Without fast math, the functions are the precise ones too. Fast
        // math would let the compiler assume that there is no NaN, so free
        // math goes without it as well.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        options.fastMathEnabled = NO;
#pragma clang diagnostic pop
    }
    return options;
}

// Fills every entry's library from the metallib, which holds them all.
static bool TakeMetallib(id<MTLDevice> device, const mrhiContainer* container,
                         const MetalShader* shader)
{
    dispatch_data_t data = dispatch_data_create(container->metallib, container->metallibBytes,
                                                nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    NSError* error = nil;
    id<MTLLibrary> library = [device newLibraryWithData:data error:&error];
    dispatch_release(data);
    if (library == nil)
    {
        return false;
    }
    if (shader->label != nil)
    {
        library.label = shader->label;
    }
    for (uint32_t i = 0; i < container->entryCount; ++i)
    {
        shader->entries[i].library = [library retain];
        shader->entries[i].compiled = true;
    }
    [library release];
    return true;
}

// An entry's library, compiled by the first to ask, while others that need
// it wait: nil when Metal refuses it, now or before.
static id<MTLLibrary> LibraryOf(id<MTLDevice> device, const MetalShader* shader, uint32_t index)
{
    MetalEntry* entry = &shader->entries[index];
    os_unfair_lock_lock(&entry->lock);
    if (!entry->compiled)
    {
        NSString* source = [[NSString alloc] initWithBytes:shader->msl + entry->mslOffset
                                                    length:entry->mslLength
                                                  encoding:NSUTF8StringEncoding];
        NSError* error = nil;
        entry->library =
            source == nil
                ? nil
                : [device newLibraryWithSource:source
                                       options:mrhiMetalCompileOptions(device, shader->freeMath)
                                         error:&error];
        [source release];
        if (shader->label != nil)
        {
            entry->library.label = shader->label;
        }
        entry->compiled = true;
    }
    id<MTLLibrary> library = entry->library;
    os_unfair_lock_unlock(&entry->lock);
    return library;
}

static void FreeShader(const mrhiMetalPipelines* pipelines, MetalShader* shader)
{
    for (uint32_t i = 0; i < shader->entryCount; ++i)
    {
        [shader->entries[i].library release];
    }
    [shader->label release];
    mrhiRelease(pipelines->allocator, shader, shader->bytes, alignof(MetalShader));
}

mrhiResult mrhiMetalCreateShader(const mrhiMetalPipelines* pipelines, const mrhiShaderDef* def,
                                 const mrhiContainer* container, uint64_t* handleOut)
{
    if (container->metalMap == nullptr)
    {
        return mrhi_errorUnsupported;
    }
    mrhiLayout layout = {.size = sizeof(MetalShader)};
    size_t entriesAt =
        mrhiLayoutAdd(&layout, container->entryCount, sizeof(MetalEntry), alignof(MetalEntry));
    size_t mslBytes = container->metallib == nullptr ? container->mslBytes : 0;
    size_t mslAt = mrhiLayoutAdd(&layout, mslBytes, 1, 1);
    size_t sizesAt = mrhiLayoutAdd(&layout, container->entryCount, 1, 1);
    size_t indicesAt = mrhiLayoutAdd(&layout, container->bindingCount, 1, 1);
    MetalShader* shader =
        layout.overflow ? nullptr
                        : mrhiAllocate(pipelines->allocator, layout.size, alignof(MetalShader));
    if (shader == nullptr)
    {
        return mrhi_errorCapacity;
    }
    unsigned char* block = (unsigned char*)shader;
    *shader = (MetalShader){
        .bytes = layout.size,
        .entryCount = container->entryCount,
        .bindingCount = container->bindingCount,
        .root = mrhiContainerMetalRoot(container),
        .freeMath = container->freeMath,
        .heaps = mrhiContainerMetalHeaps(container),
        .msl = mslBytes != 0 ? block + mslAt : nullptr,
        .entries = (MetalEntry*)(void*)(block + entriesAt),
        .sizes = block + sizesAt,
        .indices = block + indicesAt,
    };
    for (uint32_t i = 0; i < container->entryCount; ++i)
    {
        mrhiMetalEntry entry = mrhiContainerMetalEntry(container, i);
        shader->sizes[i] = entry.sizesIndex;
        shader->entries[i] = (MetalEntry){
            .lock = OS_UNFAIR_LOCK_INIT,
            .mslOffset = entry.mslOffset,
            .mslLength = entry.mslLength,
        };
    }
    for (uint32_t i = 0; i < container->bindingCount; ++i)
    {
        shader->indices[i] = mrhiContainerMetalIndex(container, i);
    }
    if (mslBytes != 0)
    {
        memcpy(block + mslAt, container->msl, mslBytes);
    }
    bool made = false;
    @autoreleasepool
    {
        shader->label = [mrhiMetalLabel(def->label, def->labelLength) retain];
        made = container->metallib == nullptr || TakeMetallib(pipelines->device, container, shader);
    }
    if (!made)
    {
        FreeShader(pipelines, shader);
        return mrhi_errorPlatform;
    }
    *handleOut = HandleOf(shader);
    return mrhi_success;
}

void mrhiMetalDestroyShader(const mrhiMetalPipelines* pipelines, uint64_t handle)
{
    FreeShader(pipelines, PointerOf(handle));
}

// Sets one constant, in its type, on the values a function is made with.
static void SetConstant(MTLFunctionConstantValues* values, mrhiConstantType type, uint32_t id,
                        double value)
{
    switch (type)
    {
    case mrhi_constantBool:
    {
        bool flag = value != 0.0;
        [values setConstantValue:&flag type:MTLDataTypeBool atIndex:id];
        break;
    }
    case mrhi_constantInt32:
    {
        int32_t number = (int32_t)value;
        [values setConstantValue:&number type:MTLDataTypeInt atIndex:id];
        break;
    }
    case mrhi_constantUint32:
    {
        uint32_t number = (uint32_t)value;
        [values setConstantValue:&number type:MTLDataTypeUInt atIndex:id];
        break;
    }
    default:
    {
        float number = (float)value;
        [values setConstantValue:&number type:MTLDataTypeFloat atIndex:id];
        break;
    }
    }
}

// An entry's function with a pipeline's constants, retained; nil when
// Metal refuses.
static id<MTLFunction> NewFunction(id<MTLDevice> device, const MetalShader* shader,
                                   const mrhiReflection* reflection, uint32_t entry,
                                   const mrhiConstantValue* constants, uint32_t count)
{
    const mrhiShaderEntry* found = &reflection->entries[entry];
    NSString* name = [[[NSString alloc] initWithBytes:reflection->names + found->nameOffset
                                               length:found->nameLength
                                             encoding:NSUTF8StringEncoding] autorelease];
    MTLFunctionConstantValues* values = [[[MTLFunctionConstantValues alloc] init] autorelease];
    for (uint32_t i = 0; i < count; ++i)
    {
        mrhiConstantType type = mrhi_constantNone;
        for (uint32_t c = 0; c < reflection->constantCount && type == mrhi_constantNone; ++c)
        {
            type = reflection->constants[c].id == constants[i].id ? reflection->constants[c].type
                                                                  : type;
        }
        MRHI_ASSERT(type != mrhi_constantNone);
        SetConstant(values, type, constants[i].id, constants[i].value);
    }
    NSError* error = nil;
    return [LibraryOf(device, shader, entry) newFunctionWithName:name
                                                  constantValues:values
                                                           error:&error];
}

// A pipeline of a shader, with its bindings taken from the reflection
// and the shader's indices; NULL when the allocator fails.
static mrhiMetalPipeline* NewPipeline(const mrhiMetalPipelines* pipelines,
                                      const MetalShader* shader, const mrhiReflection* reflection,
                                      bool compute)
{
    static_assert(alignof(mrhiMetalBinding) <= alignof(mrhiMetalPipeline), "bindings follow");
    size_t bytes = sizeof(mrhiMetalPipeline) + shader->bindingCount * sizeof(mrhiMetalBinding);
    mrhiMetalPipeline* pipeline =
        mrhiAllocate(pipelines->allocator, bytes, alignof(mrhiMetalPipeline));
    if (pipeline == nullptr)
    {
        return nullptr;
    }
    mrhiMetalBinding* bindings = (mrhiMetalBinding*)(void*)(pipeline + 1);
    for (uint32_t i = 0; i < shader->bindingCount; ++i)
    {
        const mrhiShaderBinding* binding = &reflection->bindings[i];
        bindings[i] = (mrhiMetalBinding){
            .slot = binding->slot,
            .table = binding->table,
            .kind = binding->kind,
            .stages = (uint8_t)binding->stages,
            .index = shader->indices[i],
        };
    }
    *pipeline = (mrhiMetalPipeline){
        .bytes = bytes,
        .compute = compute,
        .rootBytes = reflection->rootBlockBytes,
        .root = shader->root,
        .heaps = shader->heaps,
        .sizes = {MRHI_METAL_NONE, MRHI_METAL_NONE},
        .bindingCount = shader->bindingCount,
        .bindings = bindings,
    };
    return pipeline;
}

static void FreePipeline(const mrhiMetalPipelines* pipelines, mrhiMetalPipeline* pipeline)
{
    [pipeline->state release];
    [pipeline->depthStencil release];
    mrhiRelease(pipelines->allocator, pipeline, pipeline->bytes, alignof(mrhiMetalPipeline));
}

// Queues a made pipeline's answer for the next poll: one per pipeline the
// device holds at most, so the queue never fills.
static void Answer(mrhiMetalPipelines* pipelines, const mrhiMetalPipeline* pipeline, uint64_t tag,
                   uint64_t* handleOut)
{
    MRHI_ASSERT(pipelines->pendingCount < pipelines->pendingLimit);
    *handleOut = HandleOf(pipeline);
    pipelines->pending[pipelines->pendingCount] =
        (mrhiDriverEvent){.tag = tag, .outcome = mrhi_success};
    pipelines->pendingHandles[pipelines->pendingCount] = *handleOut;
    ++pipelines->pendingCount;
}

// Finishes a pipeline's creation: its answer queued, or none for one the
// program has built, or all of it freed with the status.
static mrhiResult Finish(mrhiMetalPipelines* pipelines, mrhiMetalPipeline* made, mrhiResult status,
                         bool byProgram, uint64_t tag, uint64_t* handleOut)
{
    if (status != mrhi_success)
    {
        FreePipeline(pipelines, made);
        return status;
    }
    if (byProgram)
    {
        *handleOut = HandleOf(made);
        return mrhi_success;
    }
    Answer(pipelines, made, tag, handleOut);
    return mrhi_success;
}

// Makes a compute pipeline state, on any thread: it writes nothing but the
// pipeline and, behind its lock, the entry's library.
static mrhiResult MakeCompute(const mrhiMetalPipelines* pipelines, const MetalShader* shader,
                              const mrhiDriverComputePipeline* pipeline, mrhiMetalPipeline* made)
{
    @autoreleasepool
    {
        id<MTLFunction> function =
            NewFunction(pipelines->device, shader, pipeline->reflection, pipeline->entry,
                        pipeline->constants, pipeline->constantCount);
        if (function == nil)
        {
            return mrhi_errorPlatform;
        }
        MTLComputePipelineDescriptor* descriptor =
            [[[MTLComputePipelineDescriptor alloc] init] autorelease];
        descriptor.computeFunction = function;
        if (pipeline->labelLength > 0)
        {
            descriptor.label = mrhiMetalLabel(pipeline->label, pipeline->labelLength);
        }
        NSError* error = nil;
        id<MTLComputePipelineState> state =
            [pipelines->device newComputePipelineStateWithDescriptor:descriptor
                                                             options:MTLPipelineOptionNone
                                                          reflection:nil
                                                               error:&error];
        [function release];
        made->state = state;
        uint64_t threads =
            (uint64_t)made->workgroup.width * made->workgroup.height * made->workgroup.depth;
        return state == nil                                    ? mrhi_errorPlatform
               : threads > state.maxTotalThreadsPerThreadgroup ? mrhi_errorUnsupported
                                                               : mrhi_success;
    }
}

mrhiResult mrhiMetalCreateCompute(mrhiMetalPipelines* pipelines,
                                  const mrhiDriverComputePipeline* pipeline, uint64_t tag,
                                  uint64_t* handleOut)
{
    const MetalShader* shader = PointerOf(pipeline->shader);
    mrhiMetalPipeline* made = NewPipeline(pipelines, shader, pipeline->reflection, true);
    if (made == nullptr)
    {
        return mrhi_errorCapacity;
    }
    const uint32_t* size = pipeline->reflection->entries[pipeline->entry].workgroup;
    made->workgroup = MTLSizeMake(size[0], size[1], size[2]);
    const mrhiShaderEntry* entry = &pipeline->reflection->entries[pipeline->entry];
    made->flatIndices = ((entry->builtins & mrhi_builtinWorkgroupIndex) != 0 ? 1u : 0u) |
                        ((entry->builtins & mrhi_builtinGlobalInvocationIndex) != 0 ? 2u : 0u);
    // The core held each size within the device's, so the product is small.
    made->invocations = entry->workgroup[0] * entry->workgroup[1] * entry->workgroup[2];

    made->sizes[0] = shader->sizes[pipeline->entry];
    mrhiResult status =
        pipeline->byProgram ? mrhi_success : MakeCompute(pipelines, shader, pipeline, made);
    return Finish(pipelines, made, status, pipeline->byProgram, tag, handleOut);
}

// Whether vertex buffers reach an index the container's vertex entry
// uses: its root block, a buffer binding, or its buffer sizes.
static bool VertexBuffersCollide(const MetalShader* shader, const mrhiReflection* reflection,
                                 uint32_t vertexEntry, uint32_t vertexBuffers)
{
    for (uint32_t n = 0; n < vertexBuffers; ++n)
    {
        uint32_t index = MRHI_METAL_VERTEX_BUFFER_TOP - n;
        bool taken = index == shader->root || index == shader->sizes[vertexEntry] ||
                     index == shader->heaps.resources || index == shader->heaps.samplers;
        for (uint32_t i = 0; i < shader->bindingCount && !taken; ++i)
        {
            mrhiBindingKind kind = reflection->bindings[i].kind;
            bool buffer = kind == mrhi_bindingUniformBuffer || kind == mrhi_bindingStorageBuffer ||
                          kind == mrhi_bindingReadOnlyStorageBuffer;
            taken = buffer && shader->indices[i] == index;
        }
        if (taken)
        {
            return true;
        }
    }
    return false;
}

// Whether Metal draws a def as asked: every sample in the mask, since
// Metal has no pipeline sample mask, and vertex buffers clear of the
// container's buffers.
static bool IsDrawable(const MetalShader* shader, const mrhiDriverGraphicsPipeline* pipeline)
{
    const mrhiGraphicsPipelineDef* def = pipeline->def;
    uint32_t samples = (1u << def->sampleCount) - 1u;
    return (def->sampleMask & samples) == samples &&
           !VertexBuffersCollide(shader, pipeline->reflection, pipeline->vertexEntry,
                                 def->vertexBufferCount);
}

// Makes a render pipeline state and its depth and stencil state, on any
// thread, as MakeCompute does.
static mrhiResult MakeRender(const mrhiMetalPipelines* pipelines, const MetalShader* shader,
                             const mrhiDriverGraphicsPipeline* pipeline, mrhiMetalPipeline* made)
{
    const mrhiGraphicsPipelineDef* def = pipeline->def;
    bool fragment = pipeline->fragmentEntry < pipeline->reflection->entryCount;
    mrhiResult status = mrhi_errorPlatform;
    @autoreleasepool
    {
        id<MTLFunction> vertex =
            NewFunction(pipelines->device, shader, pipeline->reflection, pipeline->vertexEntry,
                        def->constants, def->constantCount);
        id<MTLFunction> shading =
            fragment ? NewFunction(pipelines->device, shader, pipeline->reflection,
                                   pipeline->fragmentEntry, def->constants, def->constantCount)
                     : nil;
        if (vertex == nil || (shading == nil && fragment))
        {
            [vertex release];
            [shading release];
            return mrhi_errorPlatform;
        }
        MTLRenderPipelineDescriptor* descriptor = mrhiMetalDescribeRender(def);
        descriptor.vertexFunction = vertex;
        descriptor.fragmentFunction = shading;
        NSError* error = nil;
        made->state = [pipelines->device newRenderPipelineStateWithDescriptor:descriptor
                                                                        error:&error];
        [vertex release];
        [shading release];
        made->depthStencil = mrhiMetalNewDepthStencil(pipelines->device, def);
        bool depth = def->depthStencilFormat == mrhi_formatNone || made->depthStencil != nil;
        status = made->state != nil && depth ? mrhi_success : mrhi_errorPlatform;
    }
    return status;
}

mrhiResult mrhiMetalCreateGraphics(mrhiMetalPipelines* pipelines,
                                   const mrhiDriverGraphicsPipeline* pipeline, uint64_t tag,
                                   uint64_t* handleOut)
{
    const MetalShader* shader = PointerOf(pipeline->shader);
    if (!IsDrawable(shader, pipeline))
    {
        return mrhi_errorUnsupported;
    }
    mrhiMetalPipeline* made = NewPipeline(pipelines, shader, pipeline->reflection, false);
    if (made == nullptr)
    {
        return mrhi_errorCapacity;
    }
    bool fragment = pipeline->fragmentEntry < pipeline->reflection->entryCount;
    made->raster = mrhiMetalRasterOf(pipeline->def);
    made->sizes[0] = shader->sizes[pipeline->vertexEntry];
    made->sizes[1] = fragment ? shader->sizes[pipeline->fragmentEntry] : MRHI_METAL_NONE;
    made->vertexBuffers = pipeline->def->vertexBufferCount;
    mrhiResult status =
        pipeline->byProgram ? mrhi_success : MakeRender(pipelines, shader, pipeline, made);
    return Finish(pipelines, made, status, pipeline->byProgram, tag, handleOut);
}

mrhiResult mrhiMetalBuild(const mrhiMetalPipelines* pipelines, uint64_t handle,
                          const mrhiDriverComputePipeline* compute,
                          const mrhiDriverGraphicsPipeline* graphics)
{
    mrhiMetalPipeline* made = PointerOf(handle);
    return compute != nullptr ? MakeCompute(pipelines, PointerOf(compute->shader), compute, made)
                              : MakeRender(pipelines, PointerOf(graphics->shader), graphics, made);
}

void mrhiMetalForgetPipeline(mrhiMetalPipelines* pipelines, uint64_t handle)
{
    for (uint32_t i = 0; i < pipelines->pendingCount; ++i)
    {
        if (pipelines->pendingHandles[i] == handle)
        {
            --pipelines->pendingCount;
            memmove(&pipelines->pending[i], &pipelines->pending[i + 1],
                    (pipelines->pendingCount - i) * sizeof(mrhiDriverEvent));
            memmove(&pipelines->pendingHandles[i], &pipelines->pendingHandles[i + 1],
                    (pipelines->pendingCount - i) * sizeof(uint64_t));
            break;
        }
    }
}

void mrhiMetalReleasePipeline(const mrhiMetalPipelines* pipelines, uint64_t handle)
{
    FreePipeline(pipelines, PointerOf(handle));
}

size_t mrhiMetalPollPipelines(mrhiMetalPipelines* pipelines, mrhiDriverEvent* events,
                              size_t capacity)
{
    size_t moved = pipelines->pendingCount < capacity ? pipelines->pendingCount : capacity;
    memcpy(events, pipelines->pending, moved * sizeof(mrhiDriverEvent));
    pipelines->pendingCount -= (uint32_t)moved;
    memmove(pipelines->pending, pipelines->pending + moved,
            pipelines->pendingCount * sizeof(mrhiDriverEvent));
    memmove(pipelines->pendingHandles, pipelines->pendingHandles + moved,
            pipelines->pendingCount * sizeof(uint64_t));
    return moved;
}
