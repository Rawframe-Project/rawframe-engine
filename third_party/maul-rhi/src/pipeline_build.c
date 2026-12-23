// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Pipelines built by the program (pipeline_build.h).
//
// A slot's word holds its pipeline's generation, its kind and where its
// build stands, so a thread that has only the id finds out whether it may
// build without reading anything the device's thread writes. From waiting
// to building it goes to one thread by a compare and exchange, which
// acquires what the creation wrote; back it goes by a release, after which
// the building thread touches nothing of the device. What the build is
// given stays as it is until then.

#include "pipeline_build.h"

#include "invariant.h"
#include "pipeline_core.h"
#include "reflection.h"

#include <stdalign.h>
#include <string.h>

// Where a build stands, in a word's low byte: none for a slot without a
// pipeline, over for one that takes no build any more, and left for one
// whose pipeline was destroyed while it was built.
typedef enum Phase
{
    PHASE_NONE,
    PHASE_WAITING,
    PHASE_BUILDING,
    PHASE_BUILT,
    PHASE_LEFT,
    PHASE_ENDED,
    PHASE_OVER,
} Phase;

// A word: the generation above, then the outcome, the kind and the phase.
static uint64_t WordOf(uint32_t generation, mrhiPipelineKind kind, Phase phase, mrhiResult outcome)
{
    return (uint64_t)generation << 32 | (uint64_t)(uint16_t)outcome << 16 | (uint64_t)kind << 8 |
           (uint64_t)phase;
}

static Phase PhaseOf(uint64_t word)
{
    return (Phase)(word & 0xffu);
}

static mrhiResult OutcomeOf(uint64_t word)
{
    return (mrhiResult)(int16_t)(uint16_t)(word >> 16);
}

static uint64_t WithPhase(uint64_t word, Phase phase)
{
    return (word & ~UINT64_C(0xff)) | (uint64_t)phase;
}

bool mrhiCheckPipelineBuild(mrhiDevice* device, mrhiPipelineBuild build)
{
    if (build != mrhi_buildAtCreation && build != mrhi_buildByProgram)
    {
        (void)mrhiDeviceMisuse(device, mrhi_diagnosticPipelineBuild);
        return false;
    }
    return true;
}

// Copies an array to where a layout put it in a block: the copy, or NULL
// for an empty one.
static const void* CopyTo(unsigned char* block, size_t at, const void* items, size_t bytes)
{
    if (bytes == 0)
    {
        return nullptr;
    }
    memcpy(block + at, items, bytes);
    return block + at;
}

// Copies a pipeline and all it points at but its reflection, which the
// slot holds: NULL when the allocator fails.
static mrhiKeptPipeline* Keep(mrhiDevice* device, const mrhiDriverComputePipeline* compute,
                              const mrhiDriverGraphicsPipeline* graphics)
{
    const mrhiGraphicsPipelineDef none = {0};
    const mrhiGraphicsPipelineDef* def = graphics != nullptr ? graphics->def : &none;
    const char* label = compute != nullptr ? compute->label : def->label;
    size_t labelLength = compute != nullptr ? compute->labelLength : def->labelLength;
    const mrhiConstantValue* constants = compute != nullptr ? compute->constants : def->constants;
    uint32_t constantCount = compute != nullptr ? compute->constantCount : def->constantCount;
    mrhiLayout layout = {0};
    (void)mrhiLayoutAdd(&layout, 1, sizeof(mrhiKeptPipeline), alignof(mrhiKeptPipeline));
    size_t constantsAt =
        mrhiLayoutAdd(&layout, constantCount, sizeof(*constants), alignof(mrhiConstantValue));
    size_t buffersAt = mrhiLayoutAdd(&layout, def->vertexBufferCount, sizeof(*def->vertexBuffers),
                                     alignof(mrhiVertexBufferLayout));
    size_t attributesAt =
        mrhiLayoutAdd(&layout, def->vertexAttributeCount, sizeof(*def->vertexAttributes),
                      alignof(mrhiVertexAttribute));
    size_t labelAt = mrhiLayoutAdd(&layout, labelLength, 1, 1);
    unsigned char* block =
        layout.overflow ? nullptr
                        : mrhiAllocate(&device->allocator, layout.size, alignof(mrhiKeptPipeline));
    if (block == nullptr)
    {
        return nullptr;
    }
    mrhiKeptPipeline* kept = (mrhiKeptPipeline*)block;
    *kept = (mrhiKeptPipeline){.bytes = layout.size, .compute = compute != nullptr, .def = *def};
    label = CopyTo(block, labelAt, label, labelLength);
    constants = CopyTo(block, constantsAt, constants, constantCount * sizeof(*constants));
    if (compute != nullptr)
    {
        kept->computed = *compute;
        kept->computed.label = label;
        kept->computed.constants = constants;
        return kept;
    }
    // The driver finds the shader and its entries beside the def.
    kept->def.next = nullptr;
    kept->def.vertexEntry = nullptr;
    kept->def.fragmentEntry = nullptr;
    kept->def.label = label;
    kept->def.constants = constants;
    kept->def.vertexBuffers = CopyTo(block, buffersAt, def->vertexBuffers,
                                     def->vertexBufferCount * sizeof(*def->vertexBuffers));
    kept->def.vertexAttributes = CopyTo(block, attributesAt, def->vertexAttributes,
                                        def->vertexAttributeCount * sizeof(*def->vertexAttributes));
    kept->drawn = *graphics;
    kept->drawn.def = &kept->def;
    return kept;
}

mrhiResult mrhiMakePipeline(mrhiDevice* device, uint32_t index1,
                            const mrhiDriverComputePipeline* compute,
                            const mrhiDriverGraphicsPipeline* graphics)
{
    const mrhiDeviceDriverVtable* vtable = device->driver.vtable;
    void* self = device->driver.self;
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    slot->byProgram = compute != nullptr ? compute->byProgram : graphics->byProgram;
    if (slot->byProgram)
    {
        slot->kept = Keep(device, compute, graphics);
        if (slot->kept == nullptr)
        {
            return mrhi_errorCapacity;
        }
        // The shader outlives its id while a build may read it.
        ++slot->reflection->unbuilt;
    }
    uint64_t tag = mrhiPipelineTag(device, index1);
    mrhiResult status = compute != nullptr
                            ? vtable->createComputePipeline(self, compute, tag, &slot->handle)
                            : vtable->createGraphicsPipeline(self, graphics, tag, &slot->handle);
    if (status != mrhi_success)
    {
        // Refused before its request was taken or counted: a loss answers
        // the pending pipelines, and this one is none.
        slot->state = mrhiPipelineFailed;
        mrhiDropKept(device, index1);
    }
    return mrhiDriverStatus(device, status);
}

void mrhiOpenBuild(mrhiDevice* device, uint32_t index1, uint32_t generation)
{
    const mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    device->buildsOwed += slot->byProgram ? 1 : 0;
    atomic_store_explicit(
        &device->pipelineBuilds[index1 - 1],
        WordOf(generation, slot->kind, slot->byProgram ? PHASE_WAITING : PHASE_OVER, mrhi_success),
        memory_order_release);
}

void mrhiDropKept(mrhiDevice* device, uint32_t index1)
{
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    mrhiKeptPipeline* kept = slot->kept;
    if (kept == nullptr)
    {
        return;
    }
    slot->kept = nullptr;
    mrhiReflection* reflection = slot->reflection;
    uint64_t shader = kept->compute ? kept->computed.shader : kept->drawn.shader;
    MRHI_ASSERT(reflection->unbuilt > 0);
    if (--reflection->unbuilt == 0 && reflection->shaderEnded)
    {
        reflection->shaderEnded = false;
        device->driver.vtable->destroyShader(device->driver.self, shader);
    }
    mrhiRelease(&device->allocator, kept, kept->bytes, alignof(mrhiKeptPipeline));
}

// Ends what a slot owed of a build: no thread builds it any more.
static void Over(mrhiDevice* device, uint32_t index1, Phase phase)
{
    _Atomic uint64_t* word = &device->pipelineBuilds[index1 - 1];
    atomic_store_explicit(word, WithPhase(atomic_load_explicit(word, memory_order_relaxed), phase),
                          memory_order_relaxed);
    MRHI_ASSERT(device->buildsOwed > 0);
    --device->buildsOwed;
    mrhiDropKept(device, index1);
}

bool mrhiCloseBuild(mrhiDevice* device, uint32_t index1)
{
    _Atomic uint64_t* at = &device->pipelineBuilds[index1 - 1];
    uint64_t word = atomic_load_explicit(at, memory_order_acquire);
    // A build may begin, or end, between the load and the exchange.
    for (;;)
    {
        Phase phase = PhaseOf(word);
        Phase next = phase == PHASE_BUILDING ? PHASE_LEFT : PHASE_OVER;
        if (atomic_compare_exchange_weak_explicit(at, &word, WithPhase(word, next),
                                                  memory_order_acq_rel, memory_order_acquire))
        {
            if (phase == PHASE_WAITING || phase == PHASE_BUILT)
            {
                Over(device, index1, PHASE_NONE);
            }
            else if (phase == PHASE_OVER)
            {
                atomic_store_explicit(at, 0, memory_order_relaxed);
            }
            return phase != PHASE_BUILDING;
        }
    }
}

void mrhiEndBuild(mrhiDevice* device, uint32_t index1)
{
    _Atomic uint64_t* at = &device->pipelineBuilds[index1 - 1];
    uint64_t word = atomic_load_explicit(at, memory_order_acquire);
    while (PhaseOf(word) == PHASE_WAITING || PhaseOf(word) == PHASE_BUILT)
    {
        if (atomic_compare_exchange_weak_explicit(at, &word, WithPhase(word, PHASE_OVER),
                                                  memory_order_acq_rel, memory_order_acquire))
        {
            Over(device, index1, PHASE_OVER);
            return;
        }
    }
}

bool mrhiHoldsAnswer(mrhiDevice* device, uint32_t index1, mrhiResult outcome)
{
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    uint64_t word = atomic_load_explicit(&device->pipelineBuilds[index1 - 1], memory_order_acquire);
    if (!slot->byProgram || PhaseOf(word) == PHASE_OVER)
    {
        return false;
    }
    // The driver has compiled it by itself; mrhiTakeBuilt gives its answer.
    slot->arrived = true;
    slot->arrivedOutcome = outcome;
    return true;
}

void mrhiTakeBuilt(mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->budgets.pipelines && device->buildsOwed > 0; ++i)
    {
        uint64_t word = atomic_load_explicit(&device->pipelineBuilds[i], memory_order_acquire);
        mrhiPipelineSlot* slot = &device->pipelineSlots[i];
        if (PhaseOf(word) == PHASE_ENDED)
        {
            Over(device, i + 1, PHASE_NONE);
            mrhiFreePipelineSlot(device, i + 1);
            // Its request was answered as it was destroyed, but a loss is
            // the device's.
            (void)mrhiDriverStatus(device, OutcomeOf(word));
        }
        else if (PhaseOf(word) == PHASE_BUILT && (OutcomeOf(word) != mrhi_empty || slot->arrived))
        {
            mrhiResult outcome =
                OutcomeOf(word) != mrhi_empty ? OutcomeOf(word) : slot->arrivedOutcome;
            Over(device, i + 1, PHASE_OVER);
            mrhiAnswerPipeline(device, i + 1, outcome);
        }
    }
}

bool mrhiIsBuilding(const mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->budgets.pipelines && device->buildsOwed > 0; ++i)
    {
        Phase phase =
            PhaseOf(atomic_load_explicit(&device->pipelineBuilds[i], memory_order_acquire));
        if (phase == PHASE_BUILDING || phase == PHASE_LEFT)
        {
            return true;
        }
    }
    return false;
}

mrhiResult mrhiBuildPipeline(mrhiDevice* device, mrhiPipelineKind kind, uint32_t index1,
                             uint32_t generation)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (index1 == 0 || index1 > device->budgets.pipelines)
    {
        return mrhi_errorStale;
    }
    _Atomic uint64_t* at = &device->pipelineBuilds[index1 - 1];
    uint64_t waiting = WordOf(generation, kind, PHASE_WAITING, mrhi_success);
    uint64_t word = waiting;
    if (!atomic_compare_exchange_strong_explicit(at, &word, WithPhase(waiting, PHASE_BUILDING),
                                                 memory_order_acquire, memory_order_acquire))
    {
        Phase phase = PhaseOf(word);
        bool live = generation != 0 && phase != PHASE_NONE && phase != PHASE_LEFT &&
                    phase != PHASE_ENDED && word >> 32 == generation &&
                    ((word >> 8) & 0xffu) == (uint64_t)kind;
        return live ? mrhi_errorState : mrhi_errorStale;
    }
    const mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    const mrhiKeptPipeline* kept = slot->kept;
    mrhiResult outcome = device->driver.vtable->buildPipeline(
        device->driver.self, slot->handle, kept->compute ? &kept->computed : nullptr,
        kept->compute ? nullptr : &kept->drawn);
    word = WithPhase(waiting, PHASE_BUILDING);
    if (!atomic_compare_exchange_strong_explicit(at, &word,
                                                 WordOf(generation, kind, PHASE_BUILT, outcome),
                                                 memory_order_release, memory_order_relaxed))
    {
        MRHI_ASSERT(PhaseOf(word) == PHASE_LEFT);
        atomic_store_explicit(at, WordOf(generation, kind, PHASE_ENDED, outcome),
                              memory_order_release);
    }
    return mrhi_success;
}

mrhiResult mrhiComputePipeline_Build(mrhiDevice* device, mrhiComputePipelineId pipeline)
{
    return mrhiBuildPipeline(device, mrhiPipelineCompute, pipeline.index1, pipeline.generation);
}

mrhiResult mrhiGraphicsPipeline_Build(mrhiDevice* device, mrhiGraphicsPipelineId pipeline)
{
    return mrhiBuildPipeline(device, mrhiPipelineGraphics, pipeline.index1, pipeline.generation);
}
