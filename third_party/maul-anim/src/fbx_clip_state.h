// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The state of an FBX clip build, shared by the bones'
// sampling (fbx_clip.c) and the float tracks (fbx_tracks.c).

#ifndef MAUL_ANIM_SRC_FBX_CLIP_STATE_H
#define MAUL_ANIM_SRC_FBX_CLIP_STATE_H

#include "arena.h"
#include "basis.h"
#include "fbx_anim.h"
#include "fbx_document.h"
#include "fbx_sample.h"
#include "fbx_work.h"
#include "fbx_world.h"

#include "maul-anim/build.h"
#include "maul-anim/import.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct maniFbxClipState
{
    const maniFbx* fbx;
    const maniSkeleton* skeleton;
    const maniFbxOptions* options;
    maniBasis basis;
    maniArena arena;
    maniFbxAnimation animation;
    maniFbxSampler sampler;
    uint32_t boneCount;
    // Per bone: its model (MANI_FBX_NONE for none) and its rule.
    uint32_t* modelOf;
    uint8_t* rule;
    // Per model: needed for the worlds.
    uint8_t* needed;
    maniFbxWorld* worlds;
    // The rate as the builder takes it, and as the source states it
    // (NTSC's 30000 / 1001 exactly), for the ticks of samples.
    float rate;
    double exactRate;
    float duration;
    uint32_t sampleCount;
    // The builder's sample times, and the poses: sampleCount by boneCount.
    float* times;
    maniTransform* poses;
    maniBoneTrackSource* tracks;
    uint32_t trackCount;
    maniFloatTrackSource* floats;
    uint32_t floatCount;
    // Per float track, its model, for refusals.
    uint32_t* floatModel;
    // The weight bindings of the blend shape channels kept.
    uint32_t blendBound;
    // Per model, whether it is a mesh of the skeleton: a bone of it, or
    // carrying a skin within it. NULL until a blend shape asks.
    uint8_t* meshes;
    // The steps the build may still take.
    maniFbxWork work;
} maniFbxClipState;

// Sample k's time in the stack, in seconds: k frames of the exact rate
// in whole ticks from its start, the last at its stop (a single sample
// has no span: its stop is its start).
double maniFbxClipStackTime(const maniFbxClipState* c, uint32_t k);

// The same for any grid: count samples over a stack's range at a rate.
double maniFbxGridTime(const maniFbx* fbx, const maniFbxAnimation* animation, double exactRate,
                       uint32_t count, uint32_t k);

// More steps for what a clip stores at every sample: for each bone as many as
// its three channels on five layers take, and for each float track as many as
// the same on four. What is stored costs the host's memory, so a file cannot
// ask for it for nothing.
#define MANI_FBX_BONE_STEPS  16u
#define MANI_FBX_FLOAT_STEPS 4u
void maniFbxAllowStored(maniFbxClipState* c, uint64_t stepsASample);

// The rate of a clip built with sampleRate 0: the scene's when it is at
// most 120 a second, else 30.
double maniFbxDefaultRate(const maniFbx* fbx);

#endif // MAUL_ANIM_SRC_FBX_CLIP_STATE_H
