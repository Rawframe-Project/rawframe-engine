// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// FBX models at a time of a stack: each needed model's local
// inputs, as its properties give them, overridden by what the stack
// animates, composed and evaluated parents first as at rest.

#ifndef MAUL_ANIM_SRC_FBX_SAMPLE_H
#define MAUL_ANIM_SRC_FBX_SAMPLE_H

#include "fbx_anim.h"
#include "fbx_document.h"
#include "fbx_transform.h"
#include "fbx_world.h"

#include "maul-anim/import.h"

#include <stdint.h>

enum
{
    maniFbxSamplerNone = 0xff
};

typedef struct maniFbxSampler
{
    const maniFbx* fbx;
    const maniFbxAnimation* animation;
    // The needed models, parents first, and their inputs at rest; each
    // one's run of channels (its first and count); each channel's input
    // (vectors then integers; maniFbxSamplerNone for no input of a needed
    // model).
    uint32_t* order;
    maniFbxLocalInputs* rest;
    uint32_t* runs;
    uint8_t* inputs;
    // Each model's inputs at its last sample and their local, kept so a
    // sample that leaves them as they were composes nothing (set marks
    // the models sampled once).
    maniFbxLocalInputs* last;
    maniFbxLocal* locals;
    uint8_t* set;
    uint32_t count;
} maniFbxSampler;

// Prepares to sample the models marked in needed (a byte per model; a
// needed model's parent is needed too); refused as maniFbxModelLocal,
// Capacity when the allocator fails.
maniImportResult maniFbxStartSampler(const maniFbx* fbx, const maniFbxAnimation* animation,
                                     const uint8_t* needed, maniFbxSampler* out);

// What a sample evaluates: the needed models and the channels on them.
uint64_t maniFbxSamplerWork(const maniFbxSampler* sampler);

void maniFbxReleaseSampler(maniFbxSampler* sampler);

// The needed models' worlds at a time in seconds, into worlds (one per
// model); refused (Property, item: the model) for an animated integer
// input not whole or out of its range. It keeps each model's last
// inputs and local in the sampler, so one sampler is used by one thread
// at a time.
maniImportResult maniFbxSampleWorlds(const maniFbxSampler* sampler, double time,
                                     maniFbxWorld* worlds);

#endif // MAUL_ANIM_SRC_FBX_SAMPLE_H
