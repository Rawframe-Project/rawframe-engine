// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A graph source written as its JSON text form: built first,
// so only a source that builds is written; then each list item on a line
// of its own, parameters, clips, sync groups, databases (when
// it has any) and bones by name, nodes by their place in the source,
// subgraphs as nested graphs, and numbers as the shortest binary32 text.
// Counted once, then written.

#include "allocator.h"
#include "builder.h"
#include "carry_blend.h"
#include "fpenv.h"
#include "graph_json_body.h"
#include "graph_json_ik.h"
#include "graph_json_modify.h"
#include "graph_json_search.h"
#include "graph_json_write.h"
#include "invariant.h"

#include "maul-anim/base.h"
#include "maul-anim/blend.h"
#include "maul-anim/build.h"
#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef maniGraphWriter Writer;

static const char* const kTypes[] = {"bool", "int",  "float",   "vec2",
                                     "vec3", "quat", "trigger", "pose"};

// A parameter's value of its type: true or false, an integer, a number
// or an array of 2 to 4 numbers.
static void PutValue(Writer* w, maniGraphParameterType type, maniGraphValue v)
{
    if (type == maniGraphParameterBool || type == maniGraphParameterTrigger)
    {
        maniGraphJsonPutBool(w, v.b != 0);
        return;
    }
    if (type == maniGraphParameterInt)
    {
        maniGraphJsonPutInt(w, v.i);
        return;
    }
    if (type == maniGraphParameterFloat)
    {
        maniGraphJsonPutFloat(w, v.f[0]);
        return;
    }
    uint32_t n = type == maniGraphParameterVec2 ? 2u : (type == maniGraphParameterVec3 ? 3u : 4u);
    maniGraphJsonPutText(w, "[");
    for (uint32_t k = 0; k < n; ++k)
    {
        maniGraphJsonPutText(w, k > 0 ? ", " : "");
        maniGraphJsonPutFloat(w, v.f[k]);
    }
    maniGraphJsonPutText(w, "]");
}

// Whether a parameter's default is the one the reader gives when it is
// left out: false, 0, zeros, or the identity rotation.
MANI_NODISCARD static bool DefaultValue(maniGraphParameterType type, maniGraphValue v)
{
    if (type == maniGraphParameterBool || type == maniGraphParameterTrigger)
    {
        return v.b == 0;
    }
    if (type == maniGraphParameterInt)
    {
        return v.i == 0;
    }
    uint32_t n = type == maniGraphParameterFloat  ? 1u
                 : type == maniGraphParameterVec2 ? 2u
                 : type == maniGraphParameterVec3 ? 3u
                                                  : 4u;
    bool same = true;
    for (uint32_t k = 0; k < n; ++k)
    {
        float fallback = type == maniGraphParameterQuat && k == 3 ? 1.0f : 0.0f;
        same = same && maniGraphJsonIsDefault(v.f[k], fallback);
    }
    return same;
}

static void PutParameter(Writer* w, const maniGraphParameterSource* p)
{
    maniGraphJsonPutText(w, "{");
    maniGraphJsonPutKey(w, "name");
    maniGraphJsonPutString(w, p->name, p->nameLength);
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "type");
    // The build refused any other type.
    MANI_ASSERT((uint32_t)p->type < sizeof kTypes / sizeof kTypes[0]);
    maniGraphJsonPutString(w, kTypes[p->type], (uint32_t)strlen(kTypes[p->type]));
    if (p->type != maniGraphParameterPose && !DefaultValue(p->type, p->defaultValue))
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "default");
        PutValue(w, p->type, p->defaultValue);
    }
    if (p->bounded != 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "minimum");
        PutValue(w, p->type, p->minimum);
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "maximum");
        PutValue(w, p->type, p->maximum);
    }
    maniGraphJsonPutText(w, "}");
}

static void PutClipNode(Writer* w, const maniGraphSource* source, const maniGraphClipNodeSource* c)
{
    static const char* const kLoops[] = {"\"clip\"", "\"clamp\"", "\"repeat\""};
    // The build refused a slot past the clips and any other loop policy.
    MANI_ASSERT(c->clip < source->clipCount);
    MANI_ASSERT((uint32_t)c->loop < sizeof kLoops / sizeof kLoops[0]);
    const maniGraphClipSource* clip = &source->clips[c->clip];
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "clip");
    maniGraphJsonPutString(w, clip->name, clip->nameLength);
    if (c->syncGroup != MANI_NO_SYNC_GROUP)
    {
        MANI_ASSERT(c->syncGroup < source->syncGroupCount);
        const maniGraphSyncGroupSource* g = &source->syncGroups[c->syncGroup];
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "syncGroup");
        maniGraphJsonPutString(w, g->name, g->nameLength);
    }
    maniGraphJsonPutScalarOr(w, source, "speed", c->speed, 1.0f);
    if (c->loop != 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "loop");
        maniGraphJsonPutText(w, kLoops[c->loop]);
    }
    if ((c->flags & maniGraphClipLeader) != 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "leader");
        maniGraphJsonPutBool(w, true);
    }
}

// A mask's chains (when it has any) and default weight (when not 0),
// first after the separator given.
static void PutMaskNode(Writer* w, const maniGraphMaskNodeSource* m, const char* first)
{
    const char* separator = first;
    if (m->chainCount > 0)
    {
        maniGraphJsonPutText(w, separator);
        maniGraphJsonPutKey(w, "chains");
        maniGraphJsonPutText(w, "[");
        separator = ", ";
    }
    for (uint32_t k = 0; k < m->chainCount; ++k)
    {
        size_t length = 0;
        const char* name = maniSkeleton_GetBoneName(w->skeleton, m->chains[k].bone, &length);
        // The build refused a chain on a bone past the skeleton's.
        MANI_ASSERT(name != NULL);
        maniGraphJsonPutText(w, k > 0 ? ", " : "");
        maniGraphJsonPutText(w, "{");
        maniGraphJsonPutKey(w, "bone");
        maniGraphJsonPutString(w, name, length);
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "weight");
        maniGraphJsonPutFloat(w, m->chains[k].weight);
        if (m->chains[k].subtree)
        {
            maniGraphJsonPutText(w, ", ");
            maniGraphJsonPutKey(w, "subtree");
            maniGraphJsonPutBool(w, true);
        }
        maniGraphJsonPutText(w, "}");
    }
    if (m->chainCount > 0)
    {
        maniGraphJsonPutText(w, "]");
    }
    if (!maniGraphJsonIsDefault(m->defaultWeight, 0.0f))
    {
        maniGraphJsonPutText(w, separator);
        maniGraphJsonPutKey(w, "defaultWeight");
        maniGraphJsonPutFloat(w, m->defaultWeight);
    }
}

// ", mask: {...}" for a node's mask, when it has one.
static void PutMaskMember(Writer* w, const maniGraphMaskNodeSource* m)
{
    if (m != NULL)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "mask");
        maniGraphJsonPutText(w, "{");
        PutMaskNode(w, m, "");
        maniGraphJsonPutText(w, "}");
    }
}

// An inertialize node: its method and times for dead blending only.
static void PutInertialize(Writer* w, const maniGraphSource* source,
                           const maniGraphInertializeNodeSource* s)
{
    if (s->trigger != MANI_NO_PARAMETER)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "trigger");
        maniGraphJsonPutParameterName(w, source, s->trigger);
    }
    if (s->method == maniGraphDeadBlending)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "method");
        maniGraphJsonPutText(w, "\"deadBlending\"");
    }
    maniGraphJsonPutScalarOr(w, source, "duration", s->duration, 0.0f);
    if (s->method == maniGraphDeadBlending)
    {
        // Left out at the reader's defaults.
        maniGraphJsonPutNumberOr(w, "stopTime", s->stopTime, MANI_CARRY_STOP_TIME);
        maniGraphJsonPutNumberOr(w, "glideTime", s->glideTime, MANI_CARRY_GLIDE_TIME);
        maniGraphJsonPutNumberOr(w, "maxSpeed", s->maxSpeed, 0.0f);
    }
}

// A one-shot's triggers (those it has), curve, fades and mask (when it
// has one).
static void PutShot(Writer* w, const maniGraphSource* source, const maniGraphOneShotNodeSource* s)
{
    static const char* const kKeys[3] = {"fire", "fadeOutTrigger", "abort"};
    const uint32_t triggers[3] = {s->fire, s->fadeOutTrigger, s->abort};
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (triggers[k] != MANI_NO_PARAMETER)
        {
            maniGraphJsonPutText(w, ", ");
            maniGraphJsonPutKey(w, kKeys[k]);
            maniGraphJsonPutParameterName(w, source, triggers[k]);
        }
    }
    if (s->curve == maniGraphFadeSmoothstep)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "curve");
        maniGraphJsonPutText(w, "\"smoothstep\"");
    }
    maniGraphJsonPutNumberOr(w, "fadeIn", s->fadeIn, 0.0f);
    maniGraphJsonPutNumberOr(w, "fadeOut", s->fadeOut, 0.0f);
    PutMaskMember(w, s->mask);
}

// A turn limit node: its speed, its reset trigger and mask when it has
// them.
static void PutTurn(Writer* w, const maniGraphSource* source, const maniGraphTurnLimitNodeSource* s)
{
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "speed");
    maniGraphJsonPutScalar(w, source, s->speed);
    if (s->reset != MANI_NO_PARAMETER)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "reset");
        maniGraphJsonPutParameterName(w, source, s->reset);
    }
    PutMaskMember(w, s->mask);
}

// A seek node: its trigger and time.
static void PutSeek(Writer* w, const maniGraphSource* source, const maniGraphSeekNodeSource* s)
{
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "trigger");
    maniGraphJsonPutParameterName(w, source, s->trigger);
    maniGraphJsonPutScalarOr(w, source, "time", s->time, 0.0f);
}

// Tags: their bits, or {"parameter": name}.
// A spring node's set by its slot's name, and the parameters it has.
static void PutSpring(Writer* w, const maniGraphSource* source, const maniGraphSpringNodeSource* s)
{
    MANI_ASSERT(s->springSet < source->springSetCount);
    const maniGraphSpringSetSource* set = &source->springSets[s->springSet];
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "springSet");
    maniGraphJsonPutString(w, set->name, set->nameLength);
    const char* const keys[5] = {"position", "rotation", "reset", "force", "air"};
    const uint32_t parameters[5] = {s->position, s->rotation, s->reset, s->force, s->air};
    for (uint32_t k = 0; k < 5; ++k)
    {
        if (parameters[k] != MANI_NO_PARAMETER)
        {
            maniGraphJsonPutText(w, ", ");
            maniGraphJsonPutKey(w, keys[k]);
            maniGraphJsonPutParameterName(w, source, parameters[k]);
        }
    }
}

static void PutGraph(Writer* w, const maniGraphSource* source, uint32_t depth, bool top);

// A blend space's position: a vec2 parameter, or x (and, in a plane,
// y).
static void PutPosition(Writer* w, const maniGraphSource* source, const maniGraphPosition* p,
                        bool plane)
{
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "position");
    maniGraphJsonPutText(w, "{");
    if (p->vector != MANI_NO_PARAMETER)
    {
        maniGraphJsonPutKey(w, "vector");
        maniGraphJsonPutParameterName(w, source, p->vector);
    }
    else
    {
        maniGraphJsonPutKey(w, "x");
        maniGraphJsonPutScalar(w, source, p->x);
        if (plane)
        {
            maniGraphJsonPutScalarOr(w, source, "y", p->y, 0.0f);
        }
    }
    maniGraphJsonPutText(w, "}");
}

// A blend space's points: numbers on a line, [x, y] pairs in a plane.
static void PutPoints(Writer* w, const float* points, uint32_t count, bool pairs)
{
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "points");
    maniGraphJsonPutText(w, "[");
    for (uint32_t k = 0; k < count; ++k)
    {
        maniGraphJsonPutText(w, k > 0 ? ", " : "");
        if (!pairs)
        {
            maniGraphJsonPutFloat(w, points[k]);
            continue;
        }
        maniGraphJsonPutText(w, "[");
        maniGraphJsonPutFloat(w, points[2 * k]);
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutFloat(w, points[2 * k + 1]);
        maniGraphJsonPutText(w, "]");
    }
    maniGraphJsonPutText(w, "]");
}

// A triangulated space's authored triangles, three inputs each; nothing
// for a Delaunay triangulation.
static void PutTriangles(Writer* w, const maniGraphTrianglesNodeSource* s)
{
    if (s->triangleCount == 0)
    {
        return;
    }
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "triangles");
    maniGraphJsonPutText(w, "[");
    for (uint32_t t = 0; t < s->triangleCount; ++t)
    {
        maniGraphJsonPutText(w, t > 0 ? ", [" : "[");
        for (uint32_t k = 0; k < 3; ++k)
        {
            maniGraphJsonPutText(w, k > 0 ? ", " : "");
            maniGraphJsonPutUnsigned(w, s->triangles[3 * (size_t)t + k]);
        }
        maniGraphJsonPutText(w, "]");
    }
    maniGraphJsonPutText(w, "]");
}

// A condition in its form: a parameter compared with a value of its
// type, a trigger, or time in state.
static void PutCondition(Writer* w, const maniGraphSource* source,
                         const maniGraphConditionSource* c)
{
    static const char* const kCompares[] = {"\"==\"", "\"!=\"", "\"<\"",
                                            "\"<=\"", "\">\"",  "\">=\""};
    maniGraphJsonPutText(w, "{");
    if (c->kind == maniGraphConditionTimeInState || c->kind == maniGraphConditionPhase)
    {
        maniGraphJsonPutKey(w, c->kind == maniGraphConditionPhase ? "phase" : "timeInState");
        maniGraphJsonPutFloat(w, c->value.f[0]);
    }
    else if (c->kind == maniGraphConditionFinished)
    {
        maniGraphJsonPutKey(w, "finished");
        maniGraphJsonPutBool(w, true);
    }
    else if (c->kind == maniGraphConditionEvent)
    {
        maniGraphJsonPutKey(w, "event");
        maniGraphJsonPutString(w, c->event, c->eventLength);
    }
    else if (c->kind == maniGraphConditionTrigger)
    {
        maniGraphJsonPutKey(w, "trigger");
        maniGraphJsonPutParameterName(w, source, c->parameter);
    }
    else
    {
        // The build refused a parameter past the list and any other
        // comparison.
        MANI_ASSERT(c->parameter < source->parameterCount);
        MANI_ASSERT((uint32_t)c->compare < sizeof kCompares / sizeof kCompares[0]);
        maniGraphParameterType type = source->parameters[c->parameter].type;
        maniGraphJsonPutKey(w, "parameter");
        maniGraphJsonPutParameterName(w, source, c->parameter);
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "compare");
        maniGraphJsonPutText(w, kCompares[c->compare]);
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "value");
        if (type == maniGraphParameterBool)
        {
            maniGraphJsonPutBool(w, c->value.b != 0);
        }
        else if (type == maniGraphParameterInt)
        {
            maniGraphJsonPutInt(w, c->value.i);
        }
        else
        {
            maniGraphJsonPutFloat(w, c->value.f[0]);
        }
    }
    maniGraphJsonPutText(w, "}");
}

static void PutTransition(Writer* w, const maniGraphSource* source,
                          const maniGraphTransitionSource* t)
{
    static const char* const kKeys[3] = {"interruption", "entry", "fade"};
    static const char* const kWords[3][3] = {{"\"none\"", "\"higher\"", "\"any\""},
                                             {"\"restart\"", "\"keep\"", "\"match\""},
                                             {"\"linear\"", "\"smoothstep\"", "\"inertial\""}};
    const int32_t choices[3] = {t->interruption, t->entry, t->fade};
    maniGraphJsonPutText(w, "{");
    maniGraphJsonPutKey(w, "from");
    if (t->from == MANI_GRAPH_ANY_STATE)
    {
        maniGraphJsonPutText(w, "\"any\"");
    }
    else
    {
        maniGraphJsonPutUnsigned(w, t->from);
    }
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "to");
    maniGraphJsonPutUnsigned(w, t->to);
    if (t->priority != 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "priority");
        maniGraphJsonPutUnsigned(w, t->priority);
    }
    // The first word of each, the reader's when it is left out.
    for (uint32_t k = 0; k < 3; ++k)
    {
        // The build refused any other interruption, entry or fade.
        MANI_ASSERT((uint32_t)choices[k] < 3);
        if (choices[k] != 0)
        {
            maniGraphJsonPutText(w, ", ");
            maniGraphJsonPutKey(w, kKeys[k]);
            maniGraphJsonPutText(w, kWords[k][choices[k]]);
        }
    }
    maniGraphJsonPutNumberOr(w, "duration", t->duration, 0.0f);
    maniGraphJsonPutNumberOr(w, "cooldown", t->cooldown, 0.0f);
    if (t->conditionCount > 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "conditions");
        maniGraphJsonPutText(w, "[");
    }
    for (uint32_t c = 0; c < t->conditionCount; ++c)
    {
        maniGraphJsonPutText(w, c > 0 ? ", " : "");
        PutCondition(w, source, &t->conditions[c]);
    }
    maniGraphJsonPutText(w, t->conditionCount > 0 ? "]}" : "}");
}

// A machine's entry, chain limit, transitions and finals, on the node's
// line.
static void PutMachine(Writer* w, const maniGraphSource* source,
                       const maniGraphMachineNodeSource* m)
{
    static const char* const kKeys[2] = {"entry", "chainLimit"};
    const uint32_t words[2] = {m->entry, m->chainLimit};
    if (m->target != NULL)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "target");
        maniGraphJsonPutParameterName(w, source, *m->target);
    }
    for (uint32_t k = 0; k < 2; ++k)
    {
        if (words[k] != 0)
        {
            maniGraphJsonPutText(w, ", ");
            maniGraphJsonPutKey(w, kKeys[k]);
            maniGraphJsonPutUnsigned(w, words[k]);
        }
    }
    if (m->transitionCount > 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "transitions");
        maniGraphJsonPutText(w, "[");
        for (uint32_t t = 0; t < m->transitionCount; ++t)
        {
            maniGraphJsonPutText(w, t > 0 ? ", " : "");
            PutTransition(w, source, &m->transitions[t]);
        }
        maniGraphJsonPutText(w, "]");
    }
    if (m->finalCount > 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "finals");
        maniGraphJsonPutText(w, "[");
        for (uint32_t k = 0; k < m->finalCount; ++k)
        {
            maniGraphJsonPutText(w, k > 0 ? ", " : "");
            maniGraphJsonPutUnsigned(w, m->finals[k]);
        }
        maniGraphJsonPutText(w, "]");
    }
}

static void PutSubgraphNode(Writer* w, const maniGraphSource* source,
                            const maniGraphSubgraphNodeSource* s, uint32_t depth)
{
    if (s->graph->parameterCount > 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "parameters");
        maniGraphJsonPutText(w, "{");
        for (uint32_t k = 0; k < s->graph->parameterCount; ++k)
        {
            maniGraphJsonPutText(w, k > 0 ? ", " : "");
            maniGraphJsonPutParameterName(w, s->graph, k);
            maniGraphJsonPutText(w, ": ");
            maniGraphJsonPutParameterName(w, source, s->parameters[k]);
        }
        maniGraphJsonPutText(w, "}");
    }
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "graph");
    PutGraph(w, s->graph, depth, false);
}

// A node's own fields, by kind, after its kind and inputs.
// A blend's weights and direct flag, or an additive's weights.
static void PutWeights(Writer* w, const maniGraphSource* source, const maniGraphNodeSource* n)
{
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "weights");
    if (n->kind == maniGraphNodeAdditive)
    {
        // A base and at least one layer, as the build requires.
        MANI_ASSERT(n->inputCount >= 2);
        maniGraphJsonPutScalars(w, source, n->additive.weights, n->inputCount - 1);
        return;
    }
    maniGraphJsonPutScalars(w, source, n->blend.weights, n->inputCount);
    if (n->blend.direct != 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "direct");
        maniGraphJsonPutBool(w, true);
    }
}

// An IK node's members after its inputs, by its kind.
static void PutIkNode(Writer* w, const maniGraphSource* source, const maniGraphNodeSource* n)
{
    if (n->kind == maniGraphNodeCcd || n->kind == maniGraphNodeFabrik)
    {
        maniGraphJsonPutChain(w, source, n);
    }
    else if (n->kind == maniGraphNodeBodyXpbd || n->kind == maniGraphNodeBodySdls)
    {
        maniGraphJsonPutBody(w, source, n);
    }
    else
    {
        maniGraphJsonPutIk(w, source, n);
    }
}

// A blend space's position, points and its kind's own member.
static void PutSpace(Writer* w, const maniGraphSource* source, const maniGraphNodeSource* n)
{
    if (n->kind == maniGraphNodeBlendSpace1D)
    {
        PutPosition(w, source, &n->blendSpace1D.position, false);
        PutPoints(w, n->blendSpace1D.points, n->inputCount, false);
        maniGraphJsonPutNumberOr(w, "period", n->blendSpace1D.period, 0.0f);
        return;
    }
    if (n->kind == maniGraphNodeBlendSpaceTriangles)
    {
        PutPosition(w, source, &n->triangulated.position, true);
        PutPoints(w, n->triangulated.points, n->inputCount, true);
        PutTriangles(w, &n->triangulated);
        return;
    }
    PutPosition(w, source, &n->bands.position, true);
    PutPoints(w, n->bands.points, n->inputCount, true);
    if (n->bands.polar != 0)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "polar");
        maniGraphJsonPutBool(w, true);
    }
}

static void PutFields(Writer* w, const maniGraphSource* source, const maniGraphNodeSource* n,
                      uint32_t depth)
{
    switch (n->kind)
    {
    case maniGraphNodeClip:
        PutClipNode(w, source, &n->clip);
        return;
    case maniGraphNodeBlend:
    case maniGraphNodeAdditive:
        PutWeights(w, source, n);
        return;
    case maniGraphNodeMask:
        PutMaskNode(w, &n->mask, ", ");
        return;
    case maniGraphNodeOneShot:
        PutShot(w, source, &n->oneShot);
        return;
    case maniGraphNodeInertialize:
        PutInertialize(w, source, &n->inertialize);
        return;
    case maniGraphNodeMatch:
        maniGraphJsonPutMatch(w, source, &n->match);
        return;
    case maniGraphNodeLearned:
        maniGraphJsonPutLearned(w, source, &n->learned);
        return;
    case maniGraphNodeSpring:
        PutSpring(w, source, &n->spring);
        return;
    case maniGraphNodeTwoBone:
    case maniGraphNodeAim:
    case maniGraphNodeCcd:
    case maniGraphNodeFabrik:
    case maniGraphNodeBodyXpbd:
    case maniGraphNodeBodySdls:
    case maniGraphNodeFeet:
        PutIkNode(w, source, n);
        return;
    case maniGraphNodeModify:
        maniGraphJsonPutModify(w, source, &n->modify);
        return;
    case maniGraphNodeFootLock:
        maniGraphJsonPutFootLock(w, source, &n->footLock);
        return;
    case maniGraphNodeSelect:
    case maniGraphNodePose:
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "parameter");
        maniGraphJsonPutParameterName(
            w, source, n->kind == maniGraphNodePose ? n->pose.parameter : n->select.parameter);
        return;
    case maniGraphNodeTimeScale:
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "scale");
        maniGraphJsonPutScalar(w, source, n->timeScale.scale);
        return;
    case maniGraphNodeBlendSpace1D:
    case maniGraphNodeBlendSpaceTriangles:
    case maniGraphNodeBlendSpaceBands:
        PutSpace(w, source, n);
        return;
    case maniGraphNodeMachine:
        PutMachine(w, source, &n->machine);
        return;
    case maniGraphNodeMirror:
        return;
    case maniGraphNodeTurnLimit:
        PutTurn(w, source, &n->turnLimit);
        return;
    case maniGraphNodeSeek:
        PutSeek(w, source, &n->seek);
        return;
    default:
        PutSubgraphNode(w, source, &n->subgraph, depth);
        return;
    }
}

static const char* KindName(maniGraphNodeKind kind)
{
    static const char* const kKinds[] = {"clip",
                                         "blend",
                                         "mask",
                                         "additive",
                                         "select",
                                         "timeScale",
                                         "seek",
                                         "blendSpace1D",
                                         "blendSpaceTriangles",
                                         "blendSpaceBands",
                                         "machine",
                                         "oneShot",
                                         "inertialize",
                                         "match",
                                         "learned",
                                         "spring",
                                         "pose",
                                         "twoBone",
                                         "aim",
                                         "ccd",
                                         "fabrik",
                                         "bodyXpbd",
                                         "bodySdls",
                                         "mirror",
                                         "turnLimit",
                                         "footPlacement",
                                         "modify",
                                         "footLock"};
    // The build refused any other kind.
    MANI_ASSERT(kind == maniGraphNodeSubgraph ||
                (uint32_t)(kind - maniGraphNodeClip) < sizeof kKinds / sizeof kKinds[0]);
    return kind == maniGraphNodeSubgraph ? "subgraph" : kKinds[kind - maniGraphNodeClip];
}

static void PutNode(Writer* w, const maniGraphSource* source, const maniGraphNodeSource* n,
                    uint32_t depth)
{
    maniGraphJsonPutText(w, "{");
    maniGraphJsonPutKey(w, "kind");
    maniGraphJsonPutText(w, "\"");
    maniGraphJsonPutText(w, KindName(n->kind));
    maniGraphJsonPutText(w, "\"");
    if (n->kind != maniGraphNodeClip && n->kind != maniGraphNodeMatch &&
        n->kind != maniGraphNodeLearned && n->kind != maniGraphNodePose &&
        n->kind != maniGraphNodeSubgraph)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "inputs");
        maniGraphJsonPutText(w, "[");
        for (uint32_t k = 0; k < n->inputCount; ++k)
        {
            maniGraphJsonPutText(w, k > 0 ? ", " : "");
            maniGraphJsonPutUnsigned(w, n->inputs[k]);
        }
        maniGraphJsonPutText(w, "]");
    }
    PutFields(w, source, n, depth);
    maniGraphJsonPutText(w, "}");
}

// The name of a clip (list 1), database (4), model (5) or spring set (6)
// slot.
static void PutSlotName(Writer* w, const maniGraphSource* source, uint32_t list, uint32_t i)
{
    if (list == 1)
    {
        maniGraphJsonPutString(w, source->clips[i].name, source->clips[i].nameLength);
    }
    else if (list == 4)
    {
        maniGraphJsonPutString(w, source->databases[i].name, source->databases[i].nameLength);
    }
    else if (list == 5)
    {
        maniGraphJsonPutString(w, source->models[i].name, source->models[i].nameLength);
    }
    else
    {
        maniGraphJsonPutString(w, source->springSets[i].name, source->springSets[i].nameLength);
    }
}

// A list's opening, its items each on a line, and its closing; only a
// list with items is written.
static void PutList(Writer* w, const maniGraphSource* source, const char* key, uint32_t list,
                    uint32_t depth)
{
    uint32_t counts[] = {source->parameterCount, source->clipCount,     source->syncGroupCount,
                         source->nodeCount,      source->databaseCount, source->modelCount,
                         source->springSetCount};
    maniGraphJsonLine(w, depth);
    maniGraphJsonPutKey(w, key);
    maniGraphJsonPutText(w, "[");
    for (uint32_t i = 0; i < counts[list]; ++i)
    {
        maniGraphJsonPutText(w, i > 0 ? "," : "");
        maniGraphJsonLine(w, depth + 1);
        if (list == 0)
        {
            PutParameter(w, &source->parameters[i]);
        }
        else if (list == 1 || list >= 4)
        {
            PutSlotName(w, source, list, i);
        }
        else if (list == 2)
        {
            const maniGraphSyncGroupSource* g = &source->syncGroups[i];
            maniGraphJsonPutText(w, "{");
            maniGraphJsonPutKey(w, "name");
            maniGraphJsonPutString(w, g->name, g->nameLength);
            if ((g->flags & maniGraphSyncAllEvents) != 0)
            {
                maniGraphJsonPutText(w, ", ");
                maniGraphJsonPutKey(w, "allEvents");
                maniGraphJsonPutBool(w, true);
            }
            maniGraphJsonPutText(w, "}");
        }
        else
        {
            PutNode(w, source, &source->nodes[i], depth + 1);
        }
    }
    // The graph's lists are left out when empty, and its nodes are never.
    MANI_ASSERT(counts[list] > 0);
    maniGraphJsonLine(w, depth);
    maniGraphJsonPutText(w, "],");
}

static void PutGraph(Writer* w, const maniGraphSource* source, uint32_t depth, bool top)
{
    maniGraphJsonPutText(w, "{");
    if (top)
    {
        maniGraphJsonLine(w, depth + 1);
        maniGraphJsonPutKey(w, "format");
        maniGraphJsonPutText(w, "\"maul-anim graph\",");
        maniGraphJsonLine(w, depth + 1);
        maniGraphJsonPutKey(w, "version");
        maniGraphJsonPutText(w, "1,");
    }
    // Lists left out when empty, but the nodes, which a graph needs.
    if (source->parameterCount > 0)
    {
        PutList(w, source, "parameters", 0, depth + 1);
    }
    if (source->clipCount > 0)
    {
        PutList(w, source, "clips", 1, depth + 1);
    }
    if (source->syncGroupCount > 0)
    {
        PutList(w, source, "syncGroups", 2, depth + 1);
    }
    if (source->databaseCount > 0)
    {
        PutList(w, source, "databases", 4, depth + 1);
    }
    if (source->modelCount > 0)
    {
        PutList(w, source, "models", 5, depth + 1);
    }
    if (source->springSetCount > 0)
    {
        PutList(w, source, "springSets", 6, depth + 1);
    }
    PutList(w, source, "nodes", 3, depth + 1);
    maniGraphJsonLine(w, depth + 1);
    maniGraphJsonPutKey(w, "output");
    maniGraphJsonPutUnsigned(w, source->output);
    maniGraphJsonLine(w, depth);
    maniGraphJsonPutText(w, "}");
}

static MANI_NOINLINE maniBuildResult WriteGraphJsonWork(maniBuilder* builder,
                                                        const maniGraphSource* source)
{
    if (maniBuilderCalledBack(builder))
    {
        return maniBuildCalledBack();
    }
    maniBuildResult r = maniBuildGraph(builder, source);
    if (r.result != mani_success)
    {
        return r;
    }
    Writer w = {NULL, 0, source->skeleton};
    PutGraph(&w, source, 0, true);
    maniGraphJsonPutText(&w, "\n");
    size_t size = w.at;
    // Kept as files are, 8-byte aligned.
    char* text = maniAllocate(&builder->allocator, size, 1, 8);
    if (text == NULL)
    {
        maniBuilderClear(builder);
        return (maniBuildResult){mani_errorCapacity, maniBuildReasonNone, 0, 0};
    }
    w = (Writer){text, 0, source->skeleton};
    PutGraph(&w, source, 0, true);
    maniGraphJsonPutText(&w, "\n");
    // The text written is the text counted.
    MANI_ASSERT(w.at == size);
    maniBuilderKeep(builder, MANI_BUILT_TEXT, (uint8_t*)text, size, NULL, 0);
    return r;
}

maniBuildResult maniWriteGraphJson(maniBuilder* builder, const maniGraphSource* source)
{
    uint64_t env = maniFloatEnvEnter();
    maniBuildResult result = WriteGraphJsonWork(builder, source);
    maniFloatEnvLeave(env);
    return result;
}
