// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// An IK or full-body node's data words: bones,
// parameters, axes and scalars as graph_file.h lays them out, a chain's
// limits one per turning bone with the words a limit's kind leaves
// unused 0.

#include "graph_build_ik.h"

#include "bytes.h"
#include "graph_build_words.h"
#include "graph_file.h"
#include "ik_chain.h"

#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"
#include "maul-anim/ik.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// A two-bone node's words: its bones and parameters, hinge and scalars.
static uint32_t PutTwoBone(uint8_t* d, uint32_t at, const maniGraphTwoBoneNodeSource* s)
{
    const uint32_t head[5] = {s->start, s->middle, s->end, s->goal, s->pole};
    const float hinge[3] = {s->hinge.x, s->hinge.y, s->hinge.z};
    at = maniGraphPutFloats(d, maniGraphPutWords(d, at, head, 5), hinge, 3);
    return maniGraphPutScalar(
        d, maniGraphPutScalar(d, maniGraphPutScalar(d, at, s->twist), s->soften), s->weight);
}

// An aim node's words: its count and parameters, its bones and shares
// (1 each for equal ones) with zeros past the count, axes and scalars.
static uint32_t PutAim(uint8_t* d, uint32_t at, const maniGraphAimNodeSource* s)
{
    uint32_t bones[MANI_MAX_AIM_BONES] = {0};
    float shares[MANI_MAX_AIM_BONES] = {0};
    for (uint32_t k = 0; k < s->count; ++k)
    {
        bones[k] = s->bones[k];
        shares[k] = s->shares != NULL ? s->shares[k] : 1.0f;
    }
    const uint32_t head[3] = {s->count, s->goal, s->pole};
    const float axes[9] = {s->forward.x, s->forward.y, s->forward.z, s->offset.x, s->offset.y,
                           s->offset.z,  s->up.x,      s->up.y,      s->up.z};
    at = maniGraphPutWords(d, maniGraphPutWords(d, at, head, 3), bones, MANI_MAX_AIM_BONES);
    at = maniGraphPutFloats(d, maniGraphPutFloats(d, at, shares, MANI_MAX_AIM_BONES), axes, 9);
    return maniGraphPutScalar(
        d, maniGraphPutScalar(d, maniGraphPutScalar(d, at, s->twist), s->cone), s->weight);
}

// A foot placement node's words: its count, pelvis, up and scalars,
// then each foot's bones, parameters, hinge and weight, with zeros for
// the feet past the count.
static uint32_t PutFeet(uint8_t* d, uint32_t at, const maniGraphFeetNodeSource* s)
{
    const uint32_t head[2] = {s->count, s->pelvis};
    const float up[3] = {s->up.x, s->up.y, s->up.z};
    at = maniGraphPutFloats(d, maniGraphPutWords(d, at, head, 2), up, 3);
    at = maniGraphPutScalar(d, maniGraphPutScalar(d, maniGraphPutScalar(d, at, s->drop), s->tilt),
                            s->soften);
    for (uint32_t k = 0; k < MANI_MAX_FEET; ++k)
    {
        const maniGraphFootSource none = {0, 0, 0, 0, 0, 0, {0.0f, 0.0f, 0.0f}, {0, 0.0f}};
        const maniGraphFootSource* f = k < s->count ? &s->feet[k] : &none;
        const uint32_t words[6] = {f->hip, f->knee, f->ankle, f->ground, f->normal, f->pole};
        const float hinge[3] = {f->hinge.x, f->hinge.y, f->hinge.z};
        at = maniGraphPutFloats(d, maniGraphPutWords(d, at, words, 6), hinge, 3);
        at = maniGraphPutScalar(d, at, f->weight);
    }
    return at;
}

// A limit's kind and numbers, the words its kind leaves unused 0.
static uint32_t PutLimit(uint8_t* d, uint32_t at, const maniJointLimit* l)
{
    bool cone = l->kind == maniJointLimitCone;
    bool hinge = l->kind == maniJointLimitHinge;
    const float words[8] = {hinge ? l->axis.x : 0.0f,  hinge ? l->axis.y : 0.0f,
                            hinge ? l->axis.z : 0.0f,  cone ? l->cone : 0.0f,
                            hinge ? l->low : 0.0f,     hinge ? l->high : 0.0f,
                            cone ? l->twistLow : 0.0f, cone ? l->twistHigh : 0.0f};
    const uint32_t kind = (uint32_t)l->kind;
    return maniGraphPutFloats(d, maniGraphPutWords(d, at, &kind, 1), words, 8);
}

// A modify node's words: its count, then each modifier's kind, weight
// and its kind's members, a limit's unused words 0, and zeros for the
// rest of its words and for the modifiers past the count.
static uint32_t PutModify(uint8_t* d, uint32_t at, const maniGraphModifyNodeSource* s)
{
    at = maniGraphPutWords(d, at, &s->count, 1);
    for (uint32_t k = 0; k < s->count; ++k)
    {
        const maniGraphModifierSource* m = &s->modifiers[k];
        uint32_t end = at + MANI_GRAPH_MODIFIER_WORDS;
        const uint32_t kind = (uint32_t)m->kind;
        at = maniGraphPutScalar(d, maniGraphPutWords(d, at, &kind, 1), m->weight);
        if (m->kind == maniModifierCopy)
        {
            const maniCopyModifier* c = &m->copy;
            const uint32_t words[4] = {c->source, c->target, c->channels, c->model ? 1u : 0u};
            const maniTransform* o = &c->offset;
            const float offset[10] = {
                o->translation.x, o->translation.y, o->translation.z, o->rotation.x, o->rotation.y,
                o->rotation.z,    o->rotation.w,    o->scale.x,       o->scale.y,    o->scale.z};
            (void)maniGraphPutFloats(d, maniGraphPutWords(d, at, words, 4), offset, 10);
        }
        else if (m->kind == maniModifierTwist)
        {
            const maniGraphTwistSource* t = &m->twist;
            const float axis[3] = {t->axis.x, t->axis.y, t->axis.z};
            at = maniGraphPutFloats(d, maniGraphPutWords(d, at, &t->source, 1), axis, 3);
            at = maniGraphPutWords(d, at, &t->count, 1);
            at = maniGraphPutWords(d, at, t->bones, t->count) + MANI_MAX_TWIST_BONES - t->count;
            (void)maniGraphPutFloats(d, at, t->shares, t->count);
        }
        else
        {
            const maniLimitModifier* l = &m->limit;
            const float axis[3] = {l->axis.x, l->axis.y, l->axis.z};
            const uint32_t box = l->box ? 1u : 0u;
            const float bounds[6] = {l->low.x, l->low.y, l->low.z, l->high.x, l->high.y, l->high.z};
            at = maniGraphPutFloats(d, maniGraphPutWords(d, at, &l->bone, 1), axis, 3);
            at = PutLimit(d, at, &l->rotation);
            (void)maniGraphPutFloats(d, maniGraphPutWords(d, at, &box, 1), bounds, 6);
        }
        at = end;
    }
    return at + (MANI_MAX_GRAPH_MODIFIERS - s->count) * MANI_GRAPH_MODIFIER_WORDS;
}

// A chain node's words: its bones, parameters, counts and numbers, its
// scalars, then its limits (one per turning bone, or none), each with
// the words its kind leaves unused 0.
static uint32_t PutChain(const maniGraphSource* source, uint8_t* d, uint32_t at,
                         const maniGraphChainNodeSource* s)
{
    uint32_t bones[MANI_MAX_IK_CHAIN_BONES];
    uint32_t count = maniIkChainPath(source->skeleton, s->root, s->end, bones);
    uint32_t limits = s->limits != NULL ? count - 1 : 0u;
    const uint32_t head[6] = {s->root, s->end, s->goal, s->pole, s->rotation, s->iterations};
    const float numbers[2] = {s->tolerance, s->step};
    at = maniGraphPutFloats(d, maniGraphPutWords(d, at, head, 6), numbers, 2);
    at = maniGraphPutScalar(d, maniGraphPutScalar(d, at, s->rotationWeight), s->weight);
    at = maniGraphPutWords(d, at, &limits, 1);
    for (uint32_t k = 0; k < limits; ++k)
    {
        at = PutLimit(d, at, &s->limits[k]);
    }
    return at;
}

// A full-body node's words: its head and counts, its effectors (the
// rotation weight the number 0 without a rotation), then its settings.
static uint32_t PutBody(uint8_t* d, uint32_t at, const maniGraphBodyNodeSource* s)
{
    const uint32_t head[4] = {s->top, (uint32_t)s->topMode, s->stretch ? 1u : 0u, s->iterations};
    const uint32_t counts[2] = {s->effectorCount, s->boneCount};
    at = maniGraphPutScalar(
        d, maniGraphPutFloats(d, maniGraphPutWords(d, at, head, 4), &s->tolerance, 1), s->weight);
    at = maniGraphPutWords(d, at, counts, 2);
    const maniGraphScalar zero = {.parameter = MANI_NO_PARAMETER, .value = 0.0f};
    for (uint32_t e = 0; e < s->effectorCount; ++e)
    {
        const maniGraphEffectorSource* f = &s->effectors[e];
        const uint32_t words[3] = {f->bone, f->position, f->rotation};
        const float numbers[2] = {f->strength, f->pullChain};
        at = maniGraphPutScalar(d, maniGraphPutWords(d, at, words, 3), f->positionWeight);
        at = maniGraphPutScalar(d, at, f->rotation == MANI_NO_PARAMETER ? zero : f->rotationWeight);
        at = maniGraphPutFloats(d, at, numbers, 2);
    }
    for (uint32_t k = 0; k < s->boneCount; ++k)
    {
        const maniBodyBone* b = &s->bones[k];
        const float rest[5] = {b->preferred.x, b->preferred.y, b->preferred.z, b->rotationStiffness,
                               b->positionStiffness};
        at = maniGraphPutFloats(d, PutLimit(d, maniGraphPutWords(d, at, &b->bone, 1), &b->limit),
                                rest, 5);
    }
    return at;
}

// An IK node's words (kinds two-bone to full-body SDLS, and foot
// placement), by its kind.
uint32_t maniGraphPutIk(const maniGraphSource* source, uint8_t* d, uint32_t at,
                        const maniGraphNodeSource* node)
{
    switch (node->kind)
    {
    case maniGraphNodeTwoBone:
        return PutTwoBone(d, at, &node->twoBone);
    case maniGraphNodeAim:
        return PutAim(d, at, &node->aim);
    case maniGraphNodeFeet:
        return PutFeet(d, at, &node->feet);
    case maniGraphNodeModify:
        return PutModify(d, at, &node->modify);
    case maniGraphNodeBodyXpbd:
    case maniGraphNodeBodySdls:
        return PutBody(d, at, &node->body);
    default:
        return PutChain(source, d, at, &node->chain);
    }
}

uint32_t maniGraphPutFootLock(uint8_t* d, uint32_t at, const maniGraphFootLockNodeSource* s,
                              uint32_t block)
{
    at = maniGraphPutScalar(d, maniGraphPutWords(d, at, &s->count, 1), s->release);
    const uint32_t words[4] = {s->reset, s->position, s->rotation, block};
    at = maniGraphPutWords(d, at, words, 4);
    for (uint32_t k = 0; k < s->count; ++k)
    {
        const maniGraphLockedFootSource* f = &s->feet[k];
        const uint32_t leg[5] = {f->hip, f->knee, f->ankle, f->planted, f->pole};
        const float hinge[3] = {f->hinge.x, f->hinge.y, f->hinge.z};
        at = maniGraphPutFloats(d, maniGraphPutWords(d, at, leg, 5), hinge, 3);
    }
    return at + (MANI_MAX_FEET - s->count) * MANI_GRAPH_LOCKED_FOOT_WORDS;
}
