// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Subgraphs inlined at build: counted first, then emitted
// scope by scope, each scope mapping its nodes, parameters, clips,
// databases and sync groups into the flat source.

#include "graph_inline.h"

#include "allocator.h"
#include "graph_check.h"
#include "invariant.h"
#include "skeleton_view.h"

#include "maul-anim/base.h"
#include "maul-anim/bodyik.h"
#include "maul-anim/build.h"
#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"
#include "maul-anim/learned.h"
#include "maul-anim/match.h"
#include "maul-anim/mirror.h"
#include "maul-anim/retarget.h"
#include "maul-anim/skeleton.h"
#include "maul-anim/spring.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct Totals
{
    uint64_t nodes;
    uint64_t inputs;
    uint64_t weights;
    uint64_t clips;
    uint64_t groups;
    uint64_t transitions;
    uint64_t conditions;
    uint64_t databases;
    uint64_t queries;
    uint64_t models;
    uint64_t springSets;
    uint64_t effectors;
    uint64_t feet;
    uint64_t modifiers;
    uint64_t lockedFeet;
} Totals;

static uint32_t WeightCount(const maniGraphNodeSource* node)
{
    if (node->kind == maniGraphNodeBlend)
    {
        return node->inputCount;
    }
    return node->kind == maniGraphNodeAdditive && node->inputCount > 0 ? node->inputCount - 1 : 0;
}

// A motion matching or learned node's query, when its count is in range
// (out of range, the check refuses it, and Remap copies none).
static uint32_t QueryCount(const maniGraphNodeSource* node)
{
    bool match = node->kind == maniGraphNodeMatch;
    bool learned = node->kind == maniGraphNodeLearned;
    const uint32_t* query = match ? node->match.query : (learned ? node->learned.query : NULL);
    uint32_t count = match ? node->match.queryCount : (learned ? node->learned.queryCount : 0u);
    return query != NULL && count <= MANI_MAX_MATCH_FEATURES ? count : 0u;
}

// A full-body node's effectors, when their count is in range (out of
// range, the check refuses them, and Remap copies none).
static uint32_t EffectorCount(const maniGraphNodeSource* node)
{
    bool body = node->kind == maniGraphNodeBodyXpbd || node->kind == maniGraphNodeBodySdls;
    return body && node->body.effectors != NULL &&
                   node->body.effectorCount <= MANI_MAX_BODY_IK_EFFECTORS
               ? node->body.effectorCount
               : 0u;
}

// A foot placement node's feet, when their count is in range (out of
// range, the check refuses them, and Remap copies none).
static uint32_t FootCount(const maniGraphNodeSource* node)
{
    return node->kind == maniGraphNodeFeet && node->feet.feet != NULL &&
                   node->feet.count <= MANI_MAX_FEET
               ? node->feet.count
               : 0u;
}

// A modify node's modifiers, when their count is in range (out of
// range, the check refuses them, and Remap copies none).
static uint32_t ModifierCount(const maniGraphNodeSource* node)
{
    return node->kind == maniGraphNodeModify && node->modify.modifiers != NULL &&
                   node->modify.count <= MANI_MAX_GRAPH_MODIFIERS
               ? node->modify.count
               : 0u;
}

// A foot lock node's feet, when their count is in range (out of range,
// the check refuses them, and Remap copies none).
static uint32_t LockedFootCount(const maniGraphNodeSource* node)
{
    return node->kind == maniGraphNodeFootLock && node->footLock.feet != NULL &&
                   node->footLock.count <= MANI_MAX_FEET
               ? node->footLock.count
               : 0u;
}

// A machine's transitions and conditions, when its counts are in range
// (out of range, the check refuses them, and Remap copies none).
MANI_NODISCARD static bool MachineCopied(const maniGraphNodeSource* node)
{
    const maniGraphMachineNodeSource* m = &node->machine;
    bool ok = node->kind == maniGraphNodeMachine && m->transitions != NULL &&
              m->transitionCount <= MANI_MAX_GRAPH_TRANSITIONS;
    for (uint32_t k = 0; k < m->transitionCount && ok; ++k)
    {
        ok = m->transitions[k].conditionCount <= MANI_MAX_GRAPH_CONDITIONS &&
             (m->transitions[k].conditions != NULL || m->transitions[k].conditionCount == 0);
    }
    return ok;
}

static void Transitions(const maniGraphNodeSource* node, Totals* t)
{
    if (!MachineCopied(node))
    {
        return;
    }
    t->transitions += node->machine.transitionCount;
    for (uint32_t k = 0; k < node->machine.transitionCount; ++k)
    {
        t->conditions += node->machine.transitions[k].conditionCount;
    }
}

// A subgraph's sync groups each with a name, the key it joins the
// graph's groups by.
MANI_NODISCARD static bool GroupsNamed(const maniGraphSource* source)
{
    for (uint32_t k = 0; k < source->syncGroupCount; ++k)
    {
        if (source->syncGroups[k].name == NULL)
        {
            return false;
        }
    }
    return true;
}

// What a source and its subgraphs hold; false past the depth, with a
// subgraph node naming no graph or a graph without nodes, with a list
// the check would refuse in the root, with a subgraph's sync group
// without its name, or with more nodes in all than MANI_MAX_GRAPH_NODES.
// past is set when a bound refused it: the depth, a list, the nodes.
MANI_NODISCARD static bool Count(const maniGraphSource* source, uint32_t depth, Totals* t,
                                 bool* past)
{
    if (depth > MANI_MAX_GRAPH_DEPTH || maniGraphListsPast(source))
    {
        *past = true;
        return false;
    }
    if (source->nodeCount == 0 || source->nodes == NULL || !maniGraphListsValid(source) ||
        (depth > 0 && !GroupsNamed(source)))
    {
        return false;
    }
    t->clips += source->clipCount;
    t->groups += source->syncGroupCount;
    t->databases += source->databaseCount;
    t->models += source->modelCount;
    t->springSets += source->springSetCount;
    for (uint32_t i = 0; i < source->nodeCount; ++i)
    {
        const maniGraphNodeSource* node = &source->nodes[i];
        t->inputs += node->inputCount;
        t->weights += WeightCount(node);
        t->queries += QueryCount(node);
        t->queries += node->kind == maniGraphNodeMachine && node->machine.target != NULL ? 1u : 0u;
        t->effectors += EffectorCount(node);
        t->feet += FootCount(node);
        t->modifiers += ModifierCount(node);
        t->lockedFeet += LockedFootCount(node);
        Transitions(node, t);
        if (node->kind != maniGraphNodeSubgraph)
        {
            continue;
        }
        const maniGraphSource* sub = node->subgraph.graph;
        if (sub == NULL || sub->nodeCount == 0 || !Count(sub, depth + 1, t, past))
        {
            return false;
        }
        t->nodes += sub->nodeCount - 1;
    }
    *past = t->nodes > MANI_MAX_GRAPH_NODES;
    return !*past;
}

MANI_NODISCARD static bool HasSubgraph(const maniGraphSource* source)
{
    for (uint32_t i = 0; i < source->nodeCount; ++i)
    {
        if (source->nodes[i].kind == maniGraphNodeSubgraph)
        {
            return true;
        }
    }
    return false;
}

// A graph's scope while it is emitted: its own node j stands at Place.
typedef struct Scope
{
    const maniGraphSource* graph;
    const uint32_t* parameters;
    const struct Scope* outer;
    uint32_t place;
    uint32_t base;
} Scope;

typedef struct Flat
{
    maniGraphNodeSource* nodes;
    uint32_t* inputs;
    maniGraphScalar* weights;
    maniGraphClipSource* clips;
    maniGraphSyncGroupSource* groups;
    maniGraphTransitionSource* transitions;
    maniGraphConditionSource* conditions;
    maniGraphDatabaseSource* databases;
    uint32_t* queries;
    maniGraphModelSource* models;
    maniGraphSpringSetSource* springSets;
    maniGraphEffectorSource* effectors;
    maniGraphFootSource* feet;
    maniGraphModifierSource* modifiers;
    maniGraphLockedFootSource* lockedFeet;
    // The mirror map: the root's, or the first subgraph's naming one.
    const maniMirrorMap* mirrorMap;
    uint32_t nodeCount;
    uint32_t inputCount;
    uint32_t weightCount;
    uint32_t clipCount;
    uint32_t groupCount;
    uint32_t transitionCount;
    uint32_t conditionCount;
    uint32_t databaseCount;
    uint32_t queryCount;
    uint32_t modelCount;
    uint32_t springSetCount;
    uint32_t effectorCount;
    uint32_t footCount;
    uint32_t modifierCount;
    uint32_t lockedFootCount;
} Flat;

// One more item fits a list's part of the block, which ends where the
// next part begins: Count sized each part from the list's total.
#define ROOM(items, count, next) ((const uint8_t*)((items) + (count) + 1) <= (const uint8_t*)(next))

static uint32_t Place(const Scope* s, uint32_t j)
{
    if (j >= s->graph->nodeCount)
    {
        return UINT32_MAX;
    }
    if (s->outer == NULL)
    {
        return j;
    }
    uint32_t out = s->graph->output;
    return j == out ? s->place : s->base + j - (j > out ? 1u : 0u);
}

// A parameter of the scope as the root's: through each map outward;
// MANI_NO_PARAMETER stays, one past a map becomes UINT32_MAX - 1.
static uint32_t Resolve(const Scope* s, uint32_t parameter)
{
    for (; s->outer != NULL && parameter != MANI_NO_PARAMETER; s = s->outer)
    {
        if (parameter >= s->graph->parameterCount)
        {
            return UINT32_MAX - 1;
        }
        // SubgraphValid refused a subgraph with parameters and no map.
        MANI_ASSERT(s->parameters != NULL);
        parameter = s->parameters[parameter];
    }
    return parameter;
}

static uint64_t MapIdentity(const maniRetargetMap* map)
{
    return map != NULL ? map->identity : 0;
}

// A subgraph's slot joins the flat slot of its asset's identity (a clip's
// through the same map), or the
// first flat slot without an asset if it has none (the checks refuse
// it): Totals counts a slot once for every subgraph node, so the slots
// joined never outnumber it. A slot past its own graph's list, the root's
// as well as a subgraph's, becomes OUTSIDE, past every flat list, which
// the check refuses at the node: the flat lists hold the subgraphs' slots
// after the root's, and a root slot must not name one of them.
#define OUTSIDE (UINT32_MAX - 1)

static uint32_t ClipSlot(const Scope* s, Flat* f, uint32_t slot)
{
    if (slot >= s->graph->clipCount)
    {
        return OUTSIDE;
    }
    if (s->outer == NULL)
    {
        return slot;
    }
    const maniGraphClipSource* c = &s->graph->clips[slot];
    for (uint32_t k = 0; k < f->clipCount; ++k)
    {
        const maniClip* other = f->clips[k].clip;
        bool same = other != NULL && c->clip != NULL
                        ? maniClip_GetIdentity(other) == maniClip_GetIdentity(c->clip)
                        : other == c->clip;
        if (same && MapIdentity(f->clips[k].retargetMap) == MapIdentity(c->retargetMap))
        {
            return k;
        }
    }
    MANI_ASSERT(ROOM(f->clips, f->clipCount, f->groups));
    f->clips[f->clipCount] = *c;
    return f->clipCount++;
}

static uint32_t DatabaseSlot(const Scope* s, Flat* f, uint32_t slot)
{
    if (slot >= s->graph->databaseCount)
    {
        return OUTSIDE;
    }
    if (s->outer == NULL)
    {
        return slot;
    }
    const maniGraphDatabaseSource* d = &s->graph->databases[slot];
    for (uint32_t k = 0; k < f->databaseCount; ++k)
    {
        const maniMotionDatabase* other = f->databases[k].database;
        if (other != NULL && d->database != NULL ? maniMotionDatabase_GetIdentity(other) ==
                                                       maniMotionDatabase_GetIdentity(d->database)
                                                 : other == d->database)
        {
            return k;
        }
    }
    // Its clips join the root's too, whether or not a clip node plays
    // them.
    for (uint32_t k = 0; k < s->graph->clipCount && d->database != NULL; ++k)
    {
        const maniClip* clip = s->graph->clips[k].clip;
        for (uint32_t c = 0; c < d->database->clipCount && clip != NULL; ++c)
        {
            if (maniMotionDatabase_GetClipIdentity(d->database, c) == maniClip_GetIdentity(clip))
            {
                (void)ClipSlot(s, f, k);
            }
        }
    }
    MANI_ASSERT(ROOM(f->databases, f->databaseCount, f->queries));
    f->databases[f->databaseCount] = *d;
    return f->databaseCount++;
}

static uint32_t ModelSlot(const Scope* s, Flat* f, uint32_t slot)
{
    if (slot >= s->graph->modelCount)
    {
        return OUTSIDE;
    }
    if (s->outer == NULL)
    {
        return slot;
    }
    const maniGraphModelSource* m = &s->graph->models[slot];
    for (uint32_t k = 0; k < f->modelCount; ++k)
    {
        const maniLearnedModel* other = f->models[k].model;
        if (other != NULL && m->model != NULL
                ? maniLearnedModel_GetIdentity(other) == maniLearnedModel_GetIdentity(m->model)
                : other == m->model)
        {
            return k;
        }
    }
    MANI_ASSERT(ROOM(f->models, f->modelCount, f->springSets));
    f->models[f->modelCount] = *m;
    return f->modelCount++;
}

static uint32_t SpringSetSlot(const Scope* s, Flat* f, uint32_t slot)
{
    if (slot >= s->graph->springSetCount)
    {
        return OUTSIDE;
    }
    if (s->outer == NULL)
    {
        return slot;
    }
    const maniGraphSpringSetSource* p = &s->graph->springSets[slot];
    for (uint32_t k = 0; k < f->springSetCount; ++k)
    {
        const maniSpringSet* other = f->springSets[k].set;
        if (other != NULL && p->set != NULL
                ? maniSpringSet_GetIdentity(other) == maniSpringSet_GetIdentity(p->set)
                : other == p->set)
        {
            return k;
        }
    }
    MANI_ASSERT(ROOM(f->springSets, f->springSetCount, f->effectors));
    f->springSets[f->springSetCount] = *p;
    return f->springSetCount++;
}

// MANI_NO_SYNC_GROUP stays.
static uint32_t GroupSlot(const Scope* s, Flat* f, uint32_t group)
{
    if (group == MANI_NO_SYNC_GROUP)
    {
        return group;
    }
    if (group >= s->graph->syncGroupCount)
    {
        return OUTSIDE;
    }
    if (s->outer == NULL)
    {
        return group;
    }
    const maniGraphSyncGroupSource* g = &s->graph->syncGroups[group];
    for (uint32_t k = 0; k < f->groupCount; ++k)
    {
        const maniGraphSyncGroupSource* h = &f->groups[k];
        if (h->nameLength == g->nameLength && h->name != NULL && g->name != NULL &&
            memcmp(h->name, g->name, g->nameLength) == 0)
        {
            return k;
        }
    }
    MANI_ASSERT(ROOM(f->groups, f->groupCount, f->transitions));
    f->groups[f->groupCount] = *g;
    return f->groupCount++;
}

static maniGraphScalar Scalar(const Scope* s, maniGraphScalar v)
{
    return (maniGraphScalar){Resolve(s, v.parameter), v.value};
}

// A machine's transitions copied, their conditions' parameters as the
// root reads them.
static void RemapMachine(const Scope* s, Flat* f, maniGraphNodeSource* node)
{
    if (node->kind == maniGraphNodeMachine && node->machine.target != NULL)
    {
        uint32_t* target = f->queries + f->queryCount++;
        *target = Resolve(s, *node->machine.target);
        node->machine.target = target;
    }
    if (!MachineCopied(node))
    {
        return;
    }
    maniGraphMachineNodeSource* m = &node->machine;
    maniGraphTransitionSource* to = f->transitions + f->transitionCount;
    for (uint32_t k = 0; k < m->transitionCount; ++k)
    {
        to[k] = m->transitions[k];
        maniGraphConditionSource* c = f->conditions + f->conditionCount;
        for (uint32_t j = 0; j < to[k].conditionCount; ++j)
        {
            c[j] = to[k].conditions[j];
            bool reads =
                c[j].kind == maniGraphConditionParameter || c[j].kind == maniGraphConditionTrigger;
            c[j].parameter = reads ? Resolve(s, c[j].parameter) : c[j].parameter;
        }
        to[k].conditions = to[k].conditionCount > 0 ? c : NULL;
        f->conditionCount += to[k].conditionCount;
    }
    m->transitions = to;
    f->transitionCount += m->transitionCount;
}

// A motion matching node's database, parameters and query as the root
// reads them.
static void RemapMatch(const Scope* s, Flat* f, maniGraphMatchNodeSource* m, uint32_t queries)
{
    m->database = DatabaseSlot(s, f, m->database);
    m->trigger = Resolve(s, m->trigger);
    m->requiredTags.parameter = Resolve(s, m->requiredTags.parameter);
    m->excludedTags.parameter = Resolve(s, m->excludedTags.parameter);
    m->duration = Scalar(s, m->duration);
    uint32_t* to = f->queries + f->queryCount;
    for (uint32_t q = 0; q < queries; ++q)
    {
        to[q] = Resolve(s, m->query[q]);
    }
    f->queryCount += queries;
    m->query = queries > 0 ? to : m->query;
}

// A learned node's model, parameters and query as the root reads them.
static void RemapLearned(const Scope* s, Flat* f, maniGraphLearnedNodeSource* l, uint32_t queries)
{
    l->model = ModelSlot(s, f, l->model);
    l->trigger = Resolve(s, l->trigger);
    l->requiredTags.parameter = Resolve(s, l->requiredTags.parameter);
    l->excludedTags.parameter = Resolve(s, l->excludedTags.parameter);
    l->duration = Scalar(s, l->duration);
    uint32_t* to = f->queries + f->queryCount;
    for (uint32_t q = 0; q < queries; ++q)
    {
        to[q] = Resolve(s, l->query[q]);
    }
    f->queryCount += queries;
    l->query = queries > 0 ? to : l->query;
}

// A blend's or an additive node's weights as the root reads them.
static void RemapWeights(const Scope* s, Flat* f, maniGraphNodeSource* node)
{
    bool blend = node->kind == maniGraphNodeBlend;
    const maniGraphScalar* from = blend ? node->blend.weights : node->additive.weights;
    maniGraphScalar* to = f->weights + f->weightCount;
    for (uint32_t k = 0; k < WeightCount(node) && from != NULL; ++k)
    {
        to[k] = Scalar(s, from[k]);
    }
    f->weightCount += WeightCount(node);
    if (blend)
    {
        node->blend.weights = from != NULL ? to : NULL;
    }
    else
    {
        node->additive.weights = from != NULL ? to : NULL;
    }
}

// A full-body node's effectors, their parameters and scalars as the
// root reads them, and its weight.
static void RemapBody(const Scope* s, Flat* f, maniGraphBodyNodeSource* b, uint32_t effectors)
{
    maniGraphEffectorSource* to = f->effectors + f->effectorCount;
    for (uint32_t e = 0; e < effectors; ++e)
    {
        to[e] = b->effectors[e];
        to[e].position = Resolve(s, to[e].position);
        to[e].rotation = Resolve(s, to[e].rotation);
        to[e].positionWeight = Scalar(s, to[e].positionWeight);
        to[e].rotationWeight = Scalar(s, to[e].rotationWeight);
    }
    f->effectorCount += effectors;
    b->effectors = effectors > 0 ? to : b->effectors;
    b->weight = Scalar(s, b->weight);
}

// A foot placement node's feet, their parameters and scalars as the
// root reads them, and its scalars.
static void RemapFeet(const Scope* s, Flat* f, maniGraphFeetNodeSource* n, uint32_t feet)
{
    maniGraphFootSource* to = f->feet + f->footCount;
    for (uint32_t k = 0; k < feet; ++k)
    {
        to[k] = n->feet[k];
        to[k].ground = Resolve(s, to[k].ground);
        to[k].normal = Resolve(s, to[k].normal);
        to[k].pole = Resolve(s, to[k].pole);
        to[k].weight = Scalar(s, to[k].weight);
    }
    f->footCount += feet;
    n->feet = feet > 0 ? to : n->feet;
    n->drop = Scalar(s, n->drop);
    n->tilt = Scalar(s, n->tilt);
    n->soften = Scalar(s, n->soften);
}

// A modify node's modifiers, their weights as the root reads them.
static void RemapModify(const Scope* s, Flat* f, maniGraphModifyNodeSource* n, uint32_t count)
{
    maniGraphModifierSource* to = f->modifiers + f->modifierCount;
    for (uint32_t k = 0; k < count; ++k)
    {
        to[k] = n->modifiers[k];
        to[k].weight = Scalar(s, to[k].weight);
    }
    f->modifierCount += count;
    n->modifiers = count > 0 ? to : n->modifiers;
}

// A foot lock node's feet, their parameters as the root reads them, and
// its scalar and parameters.
static void RemapFootLock(const Scope* s, Flat* f, maniGraphFootLockNodeSource* n, uint32_t feet)
{
    maniGraphLockedFootSource* to = f->lockedFeet + f->lockedFootCount;
    for (uint32_t k = 0; k < feet; ++k)
    {
        to[k] = n->feet[k];
        to[k].planted = Resolve(s, to[k].planted);
        to[k].pole = Resolve(s, to[k].pole);
    }
    f->lockedFootCount += feet;
    n->feet = feet > 0 ? to : n->feet;
    n->release = Scalar(s, n->release);
    n->reset = Resolve(s, n->reset);
    n->position = Resolve(s, n->position);
    n->rotation = Resolve(s, n->rotation);
}

// A blend space's position as the root reads it.
static void RemapPosition(const Scope* s, maniGraphNodeSource* node)
{
    maniGraphPosition* p = node->kind == maniGraphNodeBlendSpace1D ? &node->blendSpace1D.position
                           : node->kind == maniGraphNodeBlendSpaceBands
                               ? &node->bands.position
                               : &node->triangulated.position;
    p->vector = Resolve(s, p->vector);
    p->x = Scalar(s, p->x);
    p->y = Scalar(s, p->y);
}

// An IK node's parameters and scalars as the root reads them.
static void RemapIk(const Scope* s, maniGraphNodeSource* node)
{
    switch (node->kind)
    {
    case maniGraphNodeTwoBone:
        node->twoBone.goal = Resolve(s, node->twoBone.goal);
        node->twoBone.pole = Resolve(s, node->twoBone.pole);
        node->twoBone.twist = Scalar(s, node->twoBone.twist);
        node->twoBone.soften = Scalar(s, node->twoBone.soften);
        node->twoBone.weight = Scalar(s, node->twoBone.weight);
        return;
    case maniGraphNodeAim:
        node->aim.goal = Resolve(s, node->aim.goal);
        node->aim.pole = Resolve(s, node->aim.pole);
        node->aim.twist = Scalar(s, node->aim.twist);
        node->aim.cone = Scalar(s, node->aim.cone);
        node->aim.weight = Scalar(s, node->aim.weight);
        return;
    case maniGraphNodeCcd:
    case maniGraphNodeFabrik:
        node->chain.goal = Resolve(s, node->chain.goal);
        node->chain.pole = Resolve(s, node->chain.pole);
        node->chain.rotation = Resolve(s, node->chain.rotation);
        node->chain.rotationWeight = Scalar(s, node->chain.rotationWeight);
        node->chain.weight = Scalar(s, node->chain.weight);
        return;
    default:
        return;
    }
}

static void RemapSpring(const Scope* s, Flat* f, maniGraphSpringNodeSource* spring)
{
    spring->springSet = SpringSetSlot(s, f, spring->springSet);
    spring->position = Resolve(s, spring->position);
    spring->rotation = Resolve(s, spring->rotation);
    spring->reset = Resolve(s, spring->reset);
    spring->force = Resolve(s, spring->force);
    spring->air = Resolve(s, spring->air);
}

// A node's parameters, clip, sync group and weights as the root reads
// them.
static void Remap(const Scope* s, Flat* f, maniGraphNodeSource* node)
{
    switch (node->kind)
    {
    case maniGraphNodeMatch:
        RemapMatch(s, f, &node->match, QueryCount(node));
        return;
    case maniGraphNodeLearned:
        RemapLearned(s, f, &node->learned, QueryCount(node));
        return;
    case maniGraphNodeClip:
        node->clip.clip = ClipSlot(s, f, node->clip.clip);
        node->clip.syncGroup = GroupSlot(s, f, node->clip.syncGroup);
        node->clip.speed = Scalar(s, node->clip.speed);
        return;
    case maniGraphNodeBlend:
    case maniGraphNodeAdditive:
        RemapWeights(s, f, node);
        return;
    case maniGraphNodeSelect:
        node->select.parameter = Resolve(s, node->select.parameter);
        return;
    case maniGraphNodePose:
        node->pose.parameter = Resolve(s, node->pose.parameter);
        return;
    case maniGraphNodeTimeScale:
        node->timeScale.scale = Scalar(s, node->timeScale.scale);
        return;
    case maniGraphNodeSeek:
        node->seek.trigger = Resolve(s, node->seek.trigger);
        node->seek.time = Scalar(s, node->seek.time);
        return;
    case maniGraphNodeBlendSpace1D:
    case maniGraphNodeBlendSpaceTriangles:
    case maniGraphNodeBlendSpaceBands:
        RemapPosition(s, node);
        return;
    case maniGraphNodeMachine:
        RemapMachine(s, f, node);
        return;
    case maniGraphNodeInertialize:
        node->inertialize.trigger = Resolve(s, node->inertialize.trigger);
        node->inertialize.duration = Scalar(s, node->inertialize.duration);
        return;
    case maniGraphNodeSpring:
        RemapSpring(s, f, &node->spring);
        return;
    case maniGraphNodeTurnLimit:
        node->turnLimit.speed = Scalar(s, node->turnLimit.speed);
        node->turnLimit.reset = Resolve(s, node->turnLimit.reset);
        return;
    case maniGraphNodeTwoBone:
    case maniGraphNodeAim:
    case maniGraphNodeCcd:
    case maniGraphNodeFabrik:
        RemapIk(s, node);
        return;
    case maniGraphNodeBodyXpbd:
    case maniGraphNodeBodySdls:
        RemapBody(s, f, &node->body, EffectorCount(node));
        return;
    case maniGraphNodeFeet:
        RemapFeet(s, f, &node->feet, FootCount(node));
        return;
    case maniGraphNodeModify:
        RemapModify(s, f, &node->modify, ModifierCount(node));
        return;
    case maniGraphNodeFootLock:
        RemapFootLock(s, f, &node->footLock, LockedFootCount(node));
        return;
    case maniGraphNodeOneShot:
        node->oneShot.fire = Resolve(s, node->oneShot.fire);
        node->oneShot.fadeOutTrigger = Resolve(s, node->oneShot.fadeOutTrigger);
        node->oneShot.abort = Resolve(s, node->oneShot.abort);
        return;
    default:
        return;
    }
}

// The subgraph a node names, of the skeleton, its parameters mapped to
// this scope's of their types, its output in range, taking no inputs.
MANI_NODISCARD static bool SubgraphValid(const Scope* s, const maniGraphNodeSource* node,
                                         const maniSkeleton* skeleton)
{
    const maniGraphSource* sub = node->subgraph.graph;
    if (node->inputCount != 0 || !maniSkeletonValid(sub->skeleton) ||
        maniSkeleton_GetIdentity(sub->skeleton) != maniSkeleton_GetIdentity(skeleton) ||
        sub->output >= sub->nodeCount ||
        (sub->parameterCount > 0 && (node->subgraph.parameters == NULL || sub->parameters == NULL)))
    {
        return false;
    }
    for (uint32_t k = 0; k < sub->parameterCount; ++k)
    {
        uint32_t p = node->subgraph.parameters[k];
        if (p >= s->graph->parameterCount ||
            s->graph->parameters[p].type != sub->parameters[k].type)
        {
            return false;
        }
    }
    return true;
}

static maniBuildResult Emit(const Scope* s, Flat* f, const maniSkeleton* skeleton);

static maniBuildResult EmitNode(const Scope* s, Flat* f, const maniSkeleton* skeleton, uint32_t j)
{
    uint32_t place = Place(s, j);
    maniGraphNodeSource node = s->graph->nodes[j];
    if (node.kind == maniGraphNodeSubgraph)
    {
        if (!SubgraphValid(s, &node, skeleton))
        {
            return maniGraphRefuse(maniBuildReasonNode, place, 0);
        }
        const maniGraphSource* sub = node.subgraph.graph;
        if (sub->mirrorMap != NULL && f->mirrorMap != NULL &&
            sub->mirrorMap->identity != f->mirrorMap->identity)
        {
            return maniGraphRefuse(maniBuildReasonMirrorGraph, place, 0);
        }
        f->mirrorMap = f->mirrorMap != NULL ? f->mirrorMap : sub->mirrorMap;
        // Count refused a subgraph node naming no graph or one without
        // nodes.
        MANI_ASSERT(sub != NULL && sub->nodeCount > 0);
        Scope inner = {sub, node.subgraph.parameters, s, place, f->nodeCount};
        f->nodeCount += sub->nodeCount - 1;
        return Emit(&inner, f, skeleton);
    }
    uint32_t* inputs = f->inputs + f->inputCount;
    for (uint32_t k = 0; k < node.inputCount && node.inputs != NULL; ++k)
    {
        inputs[k] = Place(s, node.inputs[k]);
    }
    f->inputCount += node.inputCount;
    node.inputs = node.inputs != NULL ? inputs : NULL;
    Remap(s, f, &node);
    MANI_ASSERT(place < f->nodeCount);
    f->nodes[place] = node;
    return (maniBuildResult){mani_success, maniBuildReasonNone, 0, 0};
}

// Emits a scope's nodes; the counting before it bounds the nesting.
static maniBuildResult Emit(const Scope* s, Flat* f, const maniSkeleton* skeleton)
{
    maniBuildResult r = {mani_success, maniBuildReasonNone, 0, 0};
    for (uint32_t j = 0; j < s->graph->nodeCount && r.result == mani_success; ++j)
    {
        r = EmitNode(s, f, skeleton, j);
    }
    return r;
}

// The totals within the lists' limits.
MANI_NODISCARD static bool TotalsFit(const Totals* t)
{
    return t->inputs <= UINT32_MAX && t->weights <= UINT32_MAX &&
           t->clips <= MANI_MAX_GRAPH_CLIPS && t->groups <= MANI_MAX_GRAPH_SYNC_GROUPS &&
           t->transitions <= UINT32_MAX && t->conditions <= UINT32_MAX &&
           t->databases <= MANI_MAX_GRAPH_DATABASES && t->queries <= UINT32_MAX &&
           t->models <= MANI_MAX_GRAPH_MODELS && t->springSets <= MANI_MAX_GRAPH_SPRING_SETS &&
           t->effectors <= UINT32_MAX && t->feet <= UINT32_MAX && t->modifiers <= UINT32_MAX &&
           t->lockedFeet <= UINT32_MAX;
}

// The root's slots and sync groups first, as it lists them.
static void CopyRoot(const maniGraphSource* source, Flat* f)
{
    for (uint32_t k = 0; k < source->modelCount && source->models != NULL; ++k)
    {
        f->models[f->modelCount++] = source->models[k];
    }
    for (uint32_t k = 0; k < source->springSetCount && source->springSets != NULL; ++k)
    {
        f->springSets[f->springSetCount++] = source->springSets[k];
    }
    for (uint32_t k = 0; k < source->databaseCount && source->databases != NULL; ++k)
    {
        f->databases[f->databaseCount++] = source->databases[k];
    }
    for (uint32_t k = 0; k < source->clipCount && source->clips != NULL; ++k)
    {
        f->clips[f->clipCount++] = source->clips[k];
    }
    for (uint32_t k = 0; k < source->syncGroupCount && source->syncGroups != NULL; ++k)
    {
        f->groups[f->groupCount++] = source->syncGroups[k];
    }
}

// The flat lists in place of the source's.
static void Publish(const Flat* f, maniGraphSource* source)
{
    source->nodes = f->nodes;
    source->nodeCount = f->nodeCount;
    source->clips = f->clips;
    source->clipCount = f->clipCount;
    source->syncGroups = f->groups;
    source->syncGroupCount = f->groupCount;
    source->databases = f->databases;
    source->databaseCount = f->databaseCount;
    source->models = f->models;
    source->modelCount = f->modelCount;
    source->springSets = f->springSets;
    source->springSetCount = f->springSetCount;
    source->mirrorMap = f->mirrorMap;
}

// The graph's and its subgraphs' totals, each within its list's bound.
static maniBuildResult CountAll(const maniGraphSource* source, Totals* t)
{
    bool past = false;
    if (!Count(source, 0, t, &past))
    {
        return past ? maniGraphPastLimit(maniBuildReasonCount, 0, 0)
                    : maniGraphRefuse(maniBuildReasonCount, 0, 0);
    }
    return TotalsFit(t) ? (maniBuildResult){mani_success, maniBuildReasonNone, 0, 0}
                        : maniGraphPastLimit(maniBuildReasonCount, 0, 0);
}

// The lists of the block, in the order Count sized them.
#define PARTS 15

static Flat Parts(void* const* parts, const maniGraphSource* source)
{
    return (Flat){.nodes = parts[0],
                  .inputs = parts[1],
                  .weights = parts[2],
                  .clips = parts[3],
                  .groups = parts[4],
                  .transitions = parts[5],
                  .conditions = parts[6],
                  .databases = parts[7],
                  .queries = parts[8],
                  .models = parts[9],
                  .springSets = parts[10],
                  .effectors = parts[11],
                  .feet = parts[12],
                  .modifiers = parts[13],
                  .lockedFeet = parts[14],
                  .mirrorMap = source->mirrorMap,
                  .nodeCount = source->nodeCount};
}

maniBuildResult maniInlineSubgraphs(const maniGraphSource* source, const maniAllocator* allocator,
                                    maniGraphFlat* out)
{
    *out = (maniGraphFlat){*source, NULL, 0};
    if (source->nodes == NULL || !HasSubgraph(source))
    {
        return (maniBuildResult){mani_success, maniBuildReasonNone, 0, 0};
    }
    Totals t = {.nodes = source->nodeCount};
    maniBuildResult counted = CountAll(source, &t);
    if (counted.result != mani_success)
    {
        return counted;
    }
    size_t sizes[PARTS] = {(size_t)t.nodes * sizeof(maniGraphNodeSource),
                           (size_t)t.inputs * sizeof(uint32_t),
                           (size_t)t.weights * sizeof(maniGraphScalar),
                           (size_t)t.clips * sizeof(maniGraphClipSource),
                           (size_t)t.groups * sizeof(maniGraphSyncGroupSource),
                           (size_t)t.transitions * sizeof(maniGraphTransitionSource),
                           (size_t)t.conditions * sizeof(maniGraphConditionSource),
                           (size_t)t.databases * sizeof(maniGraphDatabaseSource),
                           (size_t)t.queries * sizeof(uint32_t),
                           (size_t)t.models * sizeof(maniGraphModelSource),
                           (size_t)t.springSets * sizeof(maniGraphSpringSetSource),
                           (size_t)t.effectors * sizeof(maniGraphEffectorSource),
                           (size_t)t.feet * sizeof(maniGraphFootSource),
                           (size_t)t.modifiers * sizeof(maniGraphModifierSource),
                           (size_t)t.lockedFeet * sizeof(maniGraphLockedFootSource)};
    size_t total = 0;
    for (int k = 0; k < PARTS; ++k)
    {
        sizes[k] = (sizes[k] + 7u) & ~(size_t)7u;
        total += sizes[k];
    }
    uint8_t* block = maniAllocate(allocator, total, 1, 8);
    if (block == NULL)
    {
        return (maniBuildResult){mani_errorCapacity, maniBuildReasonNone, 0, 0};
    }
    void* parts[PARTS];
    size_t at = 0;
    for (int k = 0; k < PARTS; ++k)
    {
        parts[k] = block + at;
        at += sizes[k];
    }
    MANI_ASSERT(at == total);
    Flat f = Parts(parts, source);
    CopyRoot(source, &f);
    Scope root = {source, NULL, NULL, 0, 0};
    maniBuildResult r = Emit(&root, &f, source->skeleton);
    // Count counted every item the scopes emit or join, so none ran past
    // its list, and every subgraph's nodes when none was refused.
    MANI_ASSERT(f.nodeCount <= t.nodes && f.inputCount <= t.inputs && f.weightCount <= t.weights &&
                f.transitionCount <= t.transitions && f.conditionCount <= t.conditions &&
                f.queryCount <= t.queries && f.effectorCount <= t.effectors &&
                f.footCount <= t.feet && f.modifierCount <= t.modifiers &&
                f.lockedFootCount <= t.lockedFeet);
    MANI_ASSERT(r.result != mani_success || f.nodeCount == t.nodes);
    out->block = block;
    out->blockSize = total;
    Publish(&f, &out->source);
    return r;
}

void maniReleaseInlined(maniGraphFlat* flat, const maniAllocator* allocator)
{
    maniRelease(allocator, flat->block, flat->blockSize, 1, 8);
    flat->block = NULL;
}
