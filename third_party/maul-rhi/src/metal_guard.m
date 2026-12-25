// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's guards ahead of a pass (metal_guard.h).

#include "metal_guard.h"

#include "invariant.h"

// Whether a command is a counted multi-draw with a count, whose records
// are clamped; one without a count draws its records in place.
static bool mrhiMetalIsCounted(const mrhiCommand* command)
{
    return (command->type == mrhiCommandDrawIndirectCount ||
            command->type == mrhiCommandDrawIndexedIndirectCount) &&
           (uint32_t)command->b != 0;
}

// The types of the draws and dispatches this file takes the arguments of.
#define COUNTED_DRAWS                                                                              \
    (MRHI_COMMAND_BIT(mrhiCommandDrawIndirectCount) |                                              \
     MRHI_COMMAND_BIT(mrhiCommandDrawIndexedIndirectCount))
#define GUARDED_DISPATCHES MRHI_COMMAND_BIT(mrhiCommandDispatchIndirect)

uint64_t mrhiMetalRecordBytes(const mrhiCommand* command)
{
    return command->type == mrhiCommandDrawIndexedIndirectCount ? 20 : 16;
}

uint64_t mrhiMetalClampedBytes(const mrhiDriverFrame* frame)
{
    uint64_t bytes = 0;
    for (uint32_t p = 0; p < frame->passCount; ++p)
    {
        if ((frame->passes[p].commandTypes & (COUNTED_DRAWS | GUARDED_DISPATCHES)) == 0)
        {
            continue;
        }
        for (uint32_t chunk = frame->passes[p].firstChunk; chunk != 0;
             chunk = frame->chunks[chunk - 1].next)
        {
            const mrhiCommandChunk* at = &frame->chunks[chunk - 1];
            for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
            {
                if (mrhiMetalIsCounted(&at->commands[i]))
                {
                    bytes += (at->commands[i].b >> 32) * mrhiMetalRecordBytes(&at->commands[i]);
                }
                bytes += at->commands[i].type == mrhiCommandDispatchIndirect
                             ? MRHI_METAL_GUARDED_BYTES
                             : 0;
            }
        }
    }
    return bytes;
}

void mrhiMetalClampPass(const mrhiMetalEncoder* encoder)
{
    if ((encoder->pass->commandTypes & COUNTED_DRAWS) == 0)
    {
        return;
    }
    id<MTLComputeCommandEncoder> compute = nil;
    uint64_t clampedAt = encoder->clampedAt;
    for (uint32_t chunk = encoder->pass->firstChunk; chunk != 0;
         chunk = encoder->frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &encoder->frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            const mrhiCommand* command = &at->commands[i];
            if (!mrhiMetalIsCounted(command))
            {
                continue;
            }
            if (compute == nil)
            {
                compute = [encoder->commands computeCommandEncoder];
                [compute setComputePipelineState:encoder->clamp];
            }
            uint32_t most = (uint32_t)(command->b >> 32);
            const uint32_t shape[2] = {most, (uint32_t)(mrhiMetalRecordBytes(command) / 4)};
            [compute setBuffer:encoder->objects[command->a - 1]
                        offset:(NSUInteger)command->c
                       atIndex:0];
            [compute setBuffer:encoder->objects[(uint32_t)command->b - 1]
                        offset:(NSUInteger)command->d
                       atIndex:1];
            [compute setBuffer:encoder->clamped offset:(NSUInteger)clampedAt atIndex:2];
            [compute setBytes:shape length:sizeof(shape) atIndex:3];
            [compute dispatchThreadgroups:MTLSizeMake((most + 63) / 64, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            clampedAt += most * mrhiMetalRecordBytes(command);
        }
    }
    [compute endEncoding];
}

void mrhiMetalGuardPass(const mrhiMetalEncoder* encoder)
{
    if ((encoder->pass->commandTypes & GUARDED_DISPATCHES) == 0)
    {
        return;
    }
    id<MTLComputeCommandEncoder> compute = nil;
    uint64_t guardedAt = encoder->clampedAt;
    // The pipeline each dispatch runs: the last one set before it.
    const mrhiMetalPipeline* pipeline = nullptr;
    for (uint32_t chunk = encoder->pass->firstChunk; chunk != 0;
         chunk = encoder->frame->chunks[chunk - 1].next)
    {
        const mrhiCommandChunk* at = &encoder->frame->chunks[chunk - 1];
        for (uint32_t i = 0; i < at->count; i += 1u + at->commands[i].payload)
        {
            const mrhiCommand* command = &at->commands[i];
            if (command->type == mrhiCommandComputePipeline)
            {
                pipeline = (const mrhiMetalPipeline*)(uintptr_t)command->b;
            }
            if (command->type != mrhiCommandDispatchIndirect)
            {
                continue;
            }
            MRHI_ASSERT(pipeline != nullptr);
            if (compute == nil)
            {
                compute = [encoder->commands computeCommandEncoder];
                [compute setComputePipelineState:encoder->guard];
            }
            const uint32_t shape[3] = {encoder->workgroupsPerDimension, pipeline->flatIndices,
                                       pipeline->invocations};
            [compute setBuffer:encoder->objects[command->a - 1]
                        offset:(NSUInteger)command->c
                       atIndex:0];
            [compute setBuffer:encoder->clamped offset:(NSUInteger)guardedAt atIndex:1];
            [compute setBytes:shape length:sizeof(shape) atIndex:2];
            [compute dispatchThreadgroups:MTLSizeMake(1, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            guardedAt += MRHI_METAL_GUARDED_BYTES;
        }
    }
    [compute endEncoding];
}
