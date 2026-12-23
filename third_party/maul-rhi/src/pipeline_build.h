// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Pipelines the program has built on a thread of its choice
// (mrhi_buildByProgram): what a build needs, copied at the creation, and
// a word per pipeline slot, through which the building thread and the
// device's hand it to each other.

#ifndef MAUL_RHI_SRC_PIPELINE_BUILD_H
#define MAUL_RHI_SRC_PIPELINE_BUILD_H

#include "device_core.h"

// What a build is given: a pipeline as its driver makes it, one of the
// two, with everything it points at but the reflection in the same
// allocation.
typedef struct mrhiKeptPipeline
{
    size_t bytes;
    bool compute;
    mrhiDriverComputePipeline computed;
    mrhiDriverGraphicsPipeline drawn;
    mrhiGraphicsPipelineDef def;
} mrhiKeptPipeline;

// Whether a def's build is one the library knows, else counted as misuse.
MRHI_NODISCARD bool mrhiCheckPipelineBuild(mrhiDevice* device, mrhiPipelineBuild build);

// Makes a pipeline in the driver for a slot taken, and keeps a copy of
// one the program has built in the slot. One of the two is given.
// Success, or the refusal with nothing left of it.
mrhiResult mrhiMakePipeline(mrhiDevice* device, uint32_t index1,
                            const mrhiDriverComputePipeline* compute,
                            const mrhiDriverGraphicsPipeline* graphics);

// Opens a made pipeline's slot to builds, or to none, and closes it as
// its pipeline goes. A close is false while a build runs, which keeps the
// slot until mrhiTakeBuilt finds the build ended.
void mrhiOpenBuild(mrhiDevice* device, uint32_t index1, uint32_t generation);
MRHI_NODISCARD bool mrhiCloseBuild(mrhiDevice* device, uint32_t index1);

// Takes no more builds of a pipeline the device's loss has answered. One
// that runs goes on.
void mrhiEndBuild(mrhiDevice* device, uint32_t index1);

// Frees what a build was given, once none can run.
void mrhiDropKept(mrhiDevice* device, uint32_t index1);

// Answers the pipelines whose builds have ended, and frees the slots of
// those destroyed meanwhile.
void mrhiTakeBuilt(mrhiDevice* device);

// Whether a driver's own answer for a pipeline is held until its build
// was asked for.
MRHI_NODISCARD bool mrhiHoldsAnswer(mrhiDevice* device, uint32_t index1, mrhiResult outcome);

// Whether a thread is building one of the device's pipelines.
MRHI_NODISCARD bool mrhiIsBuilding(const mrhiDevice* device);

// Builds a pipeline of a kind, on any thread: the public calls' statuses.
mrhiResult mrhiBuildPipeline(mrhiDevice* device, mrhiPipelineKind kind, uint32_t index1,
                             uint32_t generation);

#endif // MAUL_RHI_SRC_PIPELINE_BUILD_H
