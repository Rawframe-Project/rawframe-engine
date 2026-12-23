// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Pipelines: checked against their shader's reflection, started in the
// driver with a tag that carries their slot, and answered in the
// device's queue, whose room each creation reserves.

#include "invariant.h"
#include "label.h"
#include "pipeline_build.h"
#include "pipeline_core.h"

#include <float.h>

#define COMPUTE_PIPELINE_DEF_COOKIE 0x6D726370u

mrhiComputePipelineDef mrhiDefaultComputePipelineDef(void)
{
    mrhiComputePipelineDef def = {0};
    def.cookie = COMPUTE_PIPELINE_DEF_COOKIE;
    return def;
}

// Whether a value converts to a constant's type as WebGPU converts a
// double: a boolean from any finite value, true when not 0; an integer
// truncated toward zero into its type's range; a float that rounds to a
// finite 32-bit one, short of the midpoint between FLT_MAX and 2^128.
// NaN fails every comparison.
MRHI_NODISCARD static bool IsValueValid(mrhiConstantType type, double value)
{
    switch (type)
    {
    case mrhi_constantBool:
        return value >= -DBL_MAX && value <= DBL_MAX;
    case mrhi_constantInt32:
        return value > -2147483649.0 && value < 2147483648.0;
    case mrhi_constantUint32:
        return value > -1.0 && value < 4294967296.0;
    case mrhi_constantFloat32:
        return value > -0x1.ffffffp127 && value < 0x1.ffffffp127;
    default:
        return false;
    }
}

// The index of a constant id in the reflection, or constantCount.
static uint32_t FindConstant(const mrhiReflection* reflection, uint32_t id)
{
    uint32_t i = 0;
    while (i < reflection->constantCount && reflection->constants[i].id != id)
    {
        ++i;
    }
    return i;
}

// The refusal of a pipeline's constant values, uncounted: mrhi_errorInvalid
// or mrhi_errorFormat as mrhiCheckConstants describes, or success.
static mrhiResult ConstantsFault(const mrhiReflection* reflection, const mrhiConstantValue* values,
                                 uint32_t count)
{
    if (values == nullptr && count > 0)
    {
        return mrhi_errorInvalid;
    }
    // More values than constants is refused first, so the scans below stay
    // within the reflection's count, at most a section's MAX_RECORDS, however
    // long a list from content is.
    if (count > reflection->constantCount)
    {
        return mrhi_errorFormat;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        for (uint32_t j = 0; j < i; ++j)
        {
            if (values[j].id == values[i].id)
            {
                return mrhi_errorInvalid;
            }
        }
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        uint32_t at = FindConstant(reflection, values[i].id);
        if (at == reflection->constantCount ||
            !IsValueValid(reflection->constants[at].type, values[i].value))
        {
            return mrhi_errorFormat;
        }
    }
    for (uint32_t i = 0; i < reflection->constantCount; ++i)
    {
        bool given = false;
        for (uint32_t j = 0; j < count && !given; ++j)
        {
            given = values[j].id == reflection->constants[i].id;
        }
        if (reflection->constants[i].required && !given)
        {
            return mrhi_errorFormat;
        }
    }
    return mrhi_success;
}

mrhiResult mrhiCheckConstants(mrhiDevice* device, const mrhiReflection* reflection,
                              const mrhiConstantValue* values, uint32_t count)
{
    mrhiResult fault = ConstantsFault(reflection, values, count);
    if (fault == mrhi_errorInvalid)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticPipelineConstants);
    }
    return fault == mrhi_errorFormat ? mrhiDeviceBadData(device, mrhi_diagnosticPipelineConstants)
                                     : mrhi_success;
}

mrhiResult mrhiTakePipelineSlot(mrhiDevice* device, mrhiPipelineKind kind,
                                mrhiReflection* reflection, uint32_t* index1Out,
                                uint32_t* generationOut)
{
    if (!mrhiHasAnswerRoom(device) ||
        !mrhiPoolAcquire(&device->pipelines, index1Out, generationOut))
    {
        return mrhi_errorCapacity;
    }
    ++reflection->references;
    device->pipelineSlots[*index1Out - 1] = (mrhiPipelineSlot){
        .kind = kind,
        .state = mrhiPipelinePending,
        .request = mrhiPeekDeviceRequest(device),
        .reflection = reflection,
    };
    return mrhi_success;
}

void mrhiUntakePipelineSlot(mrhiDevice* device, uint32_t index1)
{
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    mrhiReleaseReflection(&device->allocator, slot->reflection);
    *slot = (mrhiPipelineSlot){0};
    mrhiPoolUnacquire(&device->pipelines, index1);
}

mrhiRequestId mrhiStartPipeline(mrhiDevice* device, uint32_t index1, uint32_t generation)
{
    ++device->pendingCount;
    uint32_t request = mrhiTakeDeviceRequest(device);
    MRHI_ASSERT(request == device->pipelineSlots[index1 - 1].request);
    mrhiOpenBuild(device, index1, generation);
    return (mrhiRequestId){request, 1};
}

uint64_t mrhiPipelineTag(const mrhiDevice* device, uint32_t index1)
{
    return (uint64_t)index1 << 32 | device->pipelineSlots[index1 - 1].request;
}

mrhiShaderSlot* mrhiCheckPipelineHead(mrhiDevice* device, mrhiDefHead head, uint32_t cookie,
                                      mrhiShaderId shader, mrhiResult* statusOut)
{
    *statusOut = mrhiCheckObjectDef(device, head, cookie);
    if (*statusOut == mrhi_success)
    {
        *statusOut = mrhiDeviceUsable(device);
    }
    if (*statusOut != mrhi_success)
    {
        return nullptr;
    }
    if (!mrhiPoolIsLive(&device->shaders, shader.index1, shader.generation))
    {
        *statusOut = mrhi_errorStale;
        return nullptr;
    }
    return &device->shaderSlots[shader.index1 - 1];
}

// Checks a compute pipeline def: the shader, with the entry's index, or
// NULL with the refusal, invalid input counted as misuse and an entry or
// constants the reflection lacks not.
static mrhiShaderSlot* CheckComputeDef(mrhiDevice* device, const mrhiComputePipelineDef* def,
                                       uint32_t* entryOut, mrhiResult* statusOut)
{
    mrhiShaderSlot* shader = mrhiCheckPipelineHead(
        device, MRHI_DEF_HEAD(def), COMPUTE_PIPELINE_DEF_COOKIE, def->shader, statusOut);
    if (shader == nullptr)
    {
        return nullptr;
    }
    if (!mrhiCheckPipelineBuild(device, def->build))
    {
        *statusOut = mrhi_errorInvalid;
        return nullptr;
    }
    const mrhiReflection* reflection = shader->reflection;
    if (def->entry == nullptr)
    {
        *statusOut = mrhiDeviceMisuse(device, mrhi_diagnosticPipelineEntry);
        return nullptr;
    }
    *entryOut = mrhiFindEntry(reflection, def->entry, def->entryLength, mrhi_stageCompute);
    if (*entryOut == reflection->entryCount)
    {
        *statusOut = mrhiDeviceBadData(device, mrhi_diagnosticPipelineEntry);
        return nullptr;
    }
    *statusOut = mrhiCheckConstants(device, reflection, def->constants, def->constantCount);
    return *statusOut == mrhi_success ? shader : nullptr;
}

mrhiResult mrhiCreateComputePipeline(mrhiDevice* device, const mrhiComputePipelineDef* def,
                                     mrhiComputePipelineId* pipelineOut, mrhiRequestId* requestOut)
{
    if (pipelineOut != nullptr)
    {
        *pipelineOut = (mrhiComputePipelineId){0};
    }
    if (requestOut != nullptr)
    {
        *requestOut = (mrhiRequestId){0};
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (def == nullptr || pipelineOut == nullptr || requestOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    uint32_t entry = 0;
    mrhiResult status = mrhi_success;
    mrhiShaderSlot* shader = CheckComputeDef(device, def, &entry, &status);
    if (shader == nullptr)
    {
        return status;
    }
    uint32_t index1 = 0;
    uint32_t generation = 0;
    status =
        mrhiTakePipelineSlot(device, mrhiPipelineCompute, shader->reflection, &index1, &generation);
    if (status != mrhi_success)
    {
        return status;
    }
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    slot->entries[0] = entry;
    slot->heapUses = shader->reflection->entries[entry].heapUses;
    mrhiDriverComputePipeline pipeline = {
        .label = MAUL_RHI_LABELS ? def->label : nullptr,
        .labelLength = MAUL_RHI_LABELS ? def->labelLength : 0,
        .shader = shader->handle,
        .reflection = shader->reflection,
        .entry = entry,
        .constants = def->constants,
        .constantCount = def->constantCount,
        .byProgram = def->build == mrhi_buildByProgram,
    };
    status = mrhiMakePipeline(device, index1, &pipeline, nullptr);
    if (status != mrhi_success)
    {
        mrhiUntakePipelineSlot(device, index1);
        return status;
    }
    *pipelineOut = (mrhiComputePipelineId){index1, generation};
    *requestOut = mrhiStartPipeline(device, index1, generation);
    return mrhi_success;
}

void mrhiFreePipelineSlot(mrhiDevice* device, uint32_t index1)
{
    // The driver and the reflection may give memory back to the allocator,
    // and a hook naming the pipeline then finds it gone.
    mrhiPipelineSlot ended = device->pipelineSlots[index1 - 1];
    device->pipelineSlots[index1 - 1] = (mrhiPipelineSlot){0};
    mrhiPoolFree(&device->pipelines, index1);
    device->driver.vtable->destroyPipeline(device->driver.self, ended.handle);
    mrhiReleaseReflection(&device->allocator, ended.reflection);
}

mrhiResult mrhiDestroyPipeline(mrhiDevice* device, mrhiPipelineKind kind, uint32_t index1,
                               uint32_t generation)
{
    if (!mrhiPoolIsLive(&device->pipelines, index1, generation) ||
        device->pipelineSlots[index1 - 1].kind != kind)
    {
        return mrhi_errorStale;
    }
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    if (slot->state == mrhiPipelinePending)
    {
        --device->pendingCount;
        mrhiQueueAnswer(device, mrhi_devicePipelineReady, slot->request, mrhi_errorStale);
    }
    // The id goes stale at once. A thread that builds the pipeline keeps
    // the slot, which is freed once it is done.
    mrhiPoolRetire(&device->pipelines, index1);
    if (mrhiCloseBuild(device, index1))
    {
        mrhiFreePipelineSlot(device, index1);
    }
    return mrhi_success;
}

mrhiResult mrhiDestroyComputePipeline(mrhiDevice* device, mrhiComputePipelineId pipeline)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    return mrhiDestroyPipeline(device, mrhiPipelineCompute, pipeline.index1, pipeline.generation);
}

void mrhiLosePipelines(mrhiDevice* device)
{
    for (uint32_t i = 0; i < device->budgets.pipelines && device->pendingCount > 0; ++i)
    {
        // A free slot is zeroed, which reads as pending.
        mrhiPipelineSlot* slot = &device->pipelineSlots[i];
        bool live = mrhiPoolIsLive(&device->pipelines, i + 1, device->pipelines.generations[i]);
        if (live && slot->state == mrhiPipelinePending)
        {
            slot->state = mrhiPipelineFailed;
            --device->pendingCount;
            mrhiQueueAnswer(device, mrhi_devicePipelineReady, slot->request, mrhi_errorDeviceLost);
            mrhiEndBuild(device, i + 1);
        }
    }
}

void mrhiAnswerPipeline(mrhiDevice* device, uint32_t index1, mrhiResult outcome)
{
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    if (slot->state != mrhiPipelinePending)
    {
        return;
    }
    if (outcome == mrhi_errorDeviceLost)
    {
        // The loss answers this one with the rest, after its notice.
        mrhiLoseDevice(device);
        return;
    }
    slot->state = outcome == mrhi_success ? mrhiPipelineReady : mrhiPipelineFailed;
    --device->pendingCount;
    mrhiQueueAnswer(device, mrhi_devicePipelineReady, slot->request, outcome);
}

void mrhiFinishPipeline(mrhiDevice* device, uint64_t tag, mrhiResult outcome)
{
    uint32_t index1 = (uint32_t)(tag >> 32);
    uint32_t request = (uint32_t)tag;
    // A driver reports only the pipelines still compiling; an event for a
    // slot past the budget, one not compiling, or another request answers
    // nothing the core asked. A pipeline's tag is above UINT32_MAX, so its
    // index is at least 1.
    if (index1 > device->budgets.pipelines)
    {
        return;
    }
    mrhiPipelineSlot* slot = &device->pipelineSlots[index1 - 1];
    if (slot->state != mrhiPipelinePending || slot->request != request)
    {
        return;
    }
    if (!mrhiHoldsAnswer(device, index1, outcome))
    {
        mrhiAnswerPipeline(device, index1, outcome);
    }
}

void mrhiDestroyPipelines(mrhiDevice* device)
{
    // No thread builds any more; what the builds left goes first.
    mrhiTakeBuilt(device);
    for (uint32_t i = 0; i < device->budgets.pipelines; ++i)
    {
        mrhiPipelineSlot* slot = &device->pipelineSlots[i];
        if (slot->reflection != nullptr)
        {
            mrhiEndBuild(device, i + 1);
            device->driver.vtable->destroyPipeline(device->driver.self, slot->handle);
            mrhiReleaseReflection(&device->allocator, slot->reflection);
            *slot = (mrhiPipelineSlot){0};
        }
    }
}
