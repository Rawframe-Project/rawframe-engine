// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "graph_json_modify.h"

#include "arena.h"
#include "graph_json_ik.h"
#include "graph_json_read.h"
#include "graph_json_write.h"
#include "json.h"

#include "maul-anim/base.h"
#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"
#include "maul-anim/ik.h"
#include "maul-anim/modify.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define ABSENT MANI_JSON_NONE

// A modifier's keys, and the ones each kind takes and needs, by bit.
enum
{
    kModifier,
    kWeight,
    kSource,
    kTarget,
    kChannels,
    kModel,
    kTranslation,
    kRotation,
    kScale,
    kAxis,
    kBones,
    kShares,
    kBone,
    kLimit,
    kLow,
    kHigh,
    kKeyCount,
};

static const char* const kKeys[kKeyCount] = {
    "modifier", "weight", "source", "target", "channels", "model", "translation", "rotation",
    "scale",    "axis",   "bones",  "shares", "bone",     "limit", "low",         "high"};

static const char* const kKinds[3] = {"copy", "twist", "limit"};
static const char* const kChannelNames[3] = {"rotation", "translation", "scale"};

static const uint32_t kTakes[3] = {0x01FFu, 0x0E07u, 0xF203u};
static const uint32_t kNeeds[3] = {0x001Du, 0x0E05u, 0x1001u};

// A copy's channels: a list of their names, each once, at least one.
MANI_NODISCARD static bool Channels(maniGraphReader* r, uint32_t value, uint32_t* out)
{
    uint32_t count = 0;
    if (!maniGraphJsonArray(r, value, &count))
    {
        return false;
    }
    *out = 0;
    uint32_t e = value;
    for (uint32_t k = 0; k < count; ++k)
    {
        e = maniGraphJsonNext(r->json, e, k == 0);
        uint32_t c = maniGraphJsonWord(r, e, kChannelNames, 3);
        if (c == 3 || (*out & 1u << c) != 0)
        {
            return maniGraphJsonFault(r, e, maniGraphFormValue);
        }
        *out |= 1u << c;
    }
    return count > 0 || maniGraphJsonFault(r, value, maniGraphFormValue);
}

MANI_NODISCARD static bool Copy(maniGraphReader* r, const uint32_t* f, maniCopyModifier* c)
{
    float rotation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    c->offset.scale = (maniVec3){1.0f, 1.0f, 1.0f};
    bool ok = maniGraphJsonBone(r, f[kSource], &c->source) &&
              maniGraphJsonBone(r, f[kTarget], &c->target) &&
              Channels(r, f[kChannels], &c->channels) &&
              (f[kModel] == ABSENT || maniGraphJsonBool(r, f[kModel], &c->model)) &&
              maniGraphJsonVector(r, f[kTranslation], &c->offset.translation) &&
              (f[kRotation] == ABSENT || maniGraphJsonFloats(r, f[kRotation], rotation, 4)) &&
              maniGraphJsonVector(r, f[kScale], &c->offset.scale);
    c->offset.rotation = (maniQuat){rotation[0], rotation[1], rotation[2], rotation[3]};
    return ok;
}

MANI_NODISCARD static bool Twist(maniGraphReader* r, const uint32_t* f, maniGraphTwistSource* t)
{
    uint32_t shares = 0;
    if (!maniGraphJsonBone(r, f[kSource], &t->source) ||
        !maniGraphJsonVector(r, f[kAxis], &t->axis) ||
        !maniGraphJsonArray(r, f[kBones], &t->count) || !maniGraphJsonArray(r, f[kShares], &shares))
    {
        return false;
    }
    if (t->count == 0 || t->count > MANI_MAX_TWIST_BONES)
    {
        return maniGraphJsonFault(r, f[kBones], maniGraphFormValue);
    }
    if (shares != t->count)
    {
        return maniGraphJsonFault(r, f[kShares], maniGraphFormValue);
    }
    uint32_t e = f[kBones];
    for (uint32_t k = 0; k < t->count; ++k)
    {
        e = maniGraphJsonNext(r->json, e, k == 0);
        if (!maniGraphJsonBone(r, e, &t->bones[k]))
        {
            return false;
        }
    }
    return maniGraphJsonFloats(r, f[kShares], t->shares, t->count);
}

MANI_NODISCARD static bool Limit(maniGraphReader* r, const uint32_t* f, maniLimitModifier* l)
{
    if ((f[kLow] == ABSENT) != (f[kHigh] == ABSENT))
    {
        return maniGraphJsonFault(r, f[kLow] == ABSENT ? f[kHigh] : f[kLow], maniGraphFormValue);
    }
    l->box = f[kLow] != ABSENT;
    return maniGraphJsonBone(r, f[kBone], &l->bone) && maniGraphJsonVector(r, f[kAxis], &l->axis) &&
           (f[kLimit] == ABSENT || maniGraphJsonLimit(r, f[kLimit], &l->rotation)) &&
           maniGraphJsonVector(r, f[kLow], &l->low) && maniGraphJsonVector(r, f[kHigh], &l->high);
}

MANI_NODISCARD static bool Modifier(maniGraphReader* r, const maniGraphScope* scope,
                                    uint32_t object, maniGraphModifierSource* m)
{
    uint32_t f[kKeyCount];
    if (!maniGraphJsonMembers(r, object, kKeys, kKeyCount, 1u, f))
    {
        return false;
    }
    uint32_t kind = maniGraphJsonWord(r, f[kModifier], kKinds, 3);
    if (kind == 3)
    {
        return maniGraphJsonFault(r, f[kModifier], maniGraphFormValue);
    }
    for (uint32_t k = 1; k < kKeyCount; ++k)
    {
        if (f[k] != ABSENT && (kTakes[kind] >> k & 1u) == 0)
        {
            return maniGraphJsonFault(r, f[k] - 1, maniGraphFormMember);
        }
        if (f[k] == ABSENT && (kNeeds[kind] >> k & 1u) != 0)
        {
            return maniGraphJsonFault(r, object, maniGraphFormMissing);
        }
    }
    memset(m, 0, sizeof *m);
    m->kind = (maniModifierKind)kind;
    m->weight = (maniGraphScalar){MANI_NO_PARAMETER, 1.0f};
    if (f[kWeight] != ABSENT && !maniGraphJsonScalar(r, scope, f[kWeight], &m->weight))
    {
        return false;
    }
    return kind == maniModifierCopy    ? Copy(r, f, &m->copy)
           : kind == maniModifierTwist ? Twist(r, f, &m->twist)
                                       : Limit(r, f, &m->limit);
}

bool maniGraphJsonModify(maniGraphReader* r, const maniGraphScope* scope, const uint32_t* members,
                         maniGraphModifyNodeSource* s)
{
    uint32_t list = members[2];
    *s = (maniGraphModifyNodeSource){NULL, 0};
    if (!maniGraphJsonArray(r, list, &s->count))
    {
        return false;
    }
    if (s->count == 0 || s->count > MANI_MAX_GRAPH_MODIFIERS)
    {
        return maniGraphJsonFault(r, list, maniGraphFormValue);
    }
    maniGraphModifierSource* modifiers =
        maniArenaTake(&r->arena, s->count, sizeof(maniGraphModifierSource));
    if (modifiers == NULL)
    {
        return maniGraphJsonNoMemory(r);
    }
    uint32_t e = list;
    for (uint32_t k = 0; k < s->count; ++k)
    {
        e = maniGraphJsonNext(r->json, e, k == 0);
        if (!Modifier(r, scope, e, &modifiers[k]))
        {
            return false;
        }
    }
    s->modifiers = modifiers;
    return true;
}

static void PutKeyBone(maniGraphWriter* w, const char* key, uint32_t bone)
{
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, key);
    maniGraphJsonPutBone(w, bone);
}

static void PutCopy(maniGraphWriter* w, const maniCopyModifier* c)
{
    PutKeyBone(w, "source", c->source);
    PutKeyBone(w, "target", c->target);
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "channels");
    const char* separator = "[";
    for (uint32_t k = 0; k < 3; ++k)
    {
        if ((c->channels >> k & 1u) != 0)
        {
            maniGraphJsonPutText(w, separator);
            maniGraphJsonPutString(w, kChannelNames[k], strlen(kChannelNames[k]));
            separator = ", ";
        }
    }
    maniGraphJsonPutText(w, "]");
    if (c->model)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "model");
        maniGraphJsonPutBool(w, true);
    }
    maniGraphJsonPutVectorOr(w, "translation", c->offset.translation);
    const maniQuat q = c->offset.rotation;
    if (!maniGraphJsonIsDefault(q.x, 0.0f) || !maniGraphJsonIsDefault(q.y, 0.0f) ||
        !maniGraphJsonIsDefault(q.z, 0.0f) || !maniGraphJsonIsDefault(q.w, 1.0f))
    {
        const float f[4] = {q.x, q.y, q.z, q.w};
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "rotation");
        for (uint32_t k = 0; k < 4; ++k)
        {
            maniGraphJsonPutText(w, k == 0 ? "[" : ", ");
            maniGraphJsonPutFloat(w, f[k]);
        }
        maniGraphJsonPutText(w, "]");
    }
    const maniVec3 s = c->offset.scale;
    if (!maniGraphJsonIsDefault(s.x, 1.0f) || !maniGraphJsonIsDefault(s.y, 1.0f) ||
        !maniGraphJsonIsDefault(s.z, 1.0f))
    {
        maniGraphJsonPutVector(w, "scale", s);
    }
}

static void PutTwist(maniGraphWriter* w, const maniGraphTwistSource* t)
{
    PutKeyBone(w, "source", t->source);
    maniGraphJsonPutVector(w, "axis", t->axis);
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "bones");
    for (uint32_t k = 0; k < t->count; ++k)
    {
        maniGraphJsonPutText(w, k == 0 ? "[" : ", ");
        maniGraphJsonPutBone(w, t->bones[k]);
    }
    maniGraphJsonPutText(w, "], ");
    maniGraphJsonPutKey(w, "shares");
    for (uint32_t k = 0; k < t->count; ++k)
    {
        maniGraphJsonPutText(w, k == 0 ? "[" : ", ");
        maniGraphJsonPutFloat(w, t->shares[k]);
    }
    maniGraphJsonPutText(w, "]");
}

static void PutLimitModifier(maniGraphWriter* w, const maniLimitModifier* l)
{
    PutKeyBone(w, "bone", l->bone);
    maniGraphJsonPutVectorOr(w, "axis", l->axis);
    if (l->rotation.kind != maniJointLimitNone)
    {
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "limit");
        maniGraphJsonPutLimit(w, &l->rotation);
    }
    if (l->box)
    {
        maniGraphJsonPutVector(w, "low", l->low);
        maniGraphJsonPutVector(w, "high", l->high);
    }
}

void maniGraphJsonPutModify(maniGraphWriter* w, const maniGraphSource* source,
                            const maniGraphModifyNodeSource* s)
{
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "modifiers");
    for (uint32_t k = 0; k < s->count; ++k)
    {
        const maniGraphModifierSource* m = &s->modifiers[k];
        maniGraphJsonPutText(w, k == 0 ? "[" : ", ");
        maniGraphJsonPutText(w, "{");
        maniGraphJsonPutKey(w, "modifier");
        maniGraphJsonPutString(w, kKinds[m->kind], strlen(kKinds[m->kind]));
        maniGraphJsonPutScalarOr(w, source, "weight", m->weight, 1.0f);
        if (m->kind == maniModifierCopy)
        {
            PutCopy(w, &m->copy);
        }
        else if (m->kind == maniModifierTwist)
        {
            PutTwist(w, &m->twist);
        }
        else
        {
            PutLimitModifier(w, &m->limit);
        }
        maniGraphJsonPutText(w, "}");
    }
    maniGraphJsonPutText(w, "]");
}

MANI_NODISCARD static bool LockedFoot(maniGraphReader* r, const maniGraphScope* scope,
                                      uint32_t object, maniGraphLockedFootSource* f)
{
    static const char* const kFootKeys[] = {"hip", "knee", "ankle", "planted", "pole", "hinge"};
    uint32_t m[6];
    if (!maniGraphJsonMembers(r, object, kFootKeys, 6, 15u, m))
    {
        return false;
    }
    *f = (maniGraphLockedFootSource){.pole = MANI_NO_PARAMETER};
    const maniNameTable* parameters = &scope->parameters;
    return maniGraphJsonBone(r, m[0], &f->hip) && maniGraphJsonBone(r, m[1], &f->knee) &&
           maniGraphJsonBone(r, m[2], &f->ankle) &&
           maniGraphJsonRefer(r, parameters, m[3], &f->planted) &&
           (m[4] == ABSENT || maniGraphJsonRefer(r, parameters, m[4], &f->pole)) &&
           maniGraphJsonVector(r, m[5], &f->hinge);
}

bool maniGraphJsonFootLock(maniGraphReader* r, const maniGraphScope* scope, const uint32_t* members,
                           maniGraphFootLockNodeSource* s)
{
    const uint32_t* f = members;
    *s = (maniGraphFootLockNodeSource){.release = {MANI_NO_PARAMETER, 0.2f},
                                       .reset = MANI_NO_PARAMETER,
                                       .position = MANI_NO_PARAMETER,
                                       .rotation = MANI_NO_PARAMETER};
    if (!maniGraphJsonArray(r, f[2], &s->count))
    {
        return false;
    }
    if (s->count == 0 || s->count > MANI_MAX_FEET)
    {
        return maniGraphJsonFault(r, f[2], maniGraphFormValue);
    }
    maniGraphLockedFootSource* feet =
        maniArenaTake(&r->arena, s->count, sizeof(maniGraphLockedFootSource));
    if (feet == NULL)
    {
        return maniGraphJsonNoMemory(r);
    }
    uint32_t e = f[2];
    for (uint32_t k = 0; k < s->count; ++k)
    {
        e = maniGraphJsonNext(r->json, e, k == 0);
        if (!LockedFoot(r, scope, e, &feet[k]))
        {
            return false;
        }
    }
    s->feet = feet;
    uint32_t* parameters[3] = {&s->reset, &s->position, &s->rotation};
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (f[4 + k] != ABSENT &&
            !maniGraphJsonRefer(r, &scope->parameters, f[4 + k], parameters[k]))
        {
            return false;
        }
    }
    return f[3] == ABSENT || maniGraphJsonScalar(r, scope, f[3], &s->release);
}

void maniGraphJsonPutFootLock(maniGraphWriter* w, const maniGraphSource* source,
                              const maniGraphFootLockNodeSource* s)
{
    static const char* const kLegBones[3] = {"hip", "knee", "ankle"};
    static const char* const kOutputKeys[3] = {"reset", "position", "rotation"};
    maniGraphJsonPutText(w, ", ");
    maniGraphJsonPutKey(w, "feet");
    for (uint32_t k = 0; k < s->count; ++k)
    {
        const maniGraphLockedFootSource* f = &s->feet[k];
        const uint32_t bones[3] = {f->hip, f->knee, f->ankle};
        maniGraphJsonPutText(w, k == 0 ? "[" : ", ");
        maniGraphJsonPutText(w, "{");
        for (uint32_t b = 0; b < 3; ++b)
        {
            maniGraphJsonPutText(w, b == 0 ? "" : ", ");
            maniGraphJsonPutKey(w, kLegBones[b]);
            maniGraphJsonPutBone(w, bones[b]);
        }
        maniGraphJsonPutText(w, ", ");
        maniGraphJsonPutKey(w, "planted");
        maniGraphJsonPutParameterName(w, source, f->planted);
        if (f->pole != MANI_NO_PARAMETER)
        {
            maniGraphJsonPutText(w, ", ");
            maniGraphJsonPutKey(w, "pole");
            maniGraphJsonPutParameterName(w, source, f->pole);
        }
        maniGraphJsonPutVectorOr(w, "hinge", f->hinge);
        maniGraphJsonPutText(w, "}");
    }
    maniGraphJsonPutText(w, "]");
    maniGraphJsonPutScalarOr(w, source, "release", s->release, 0.2f);
    const uint32_t parameters[3] = {s->reset, s->position, s->rotation};
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (parameters[k] != MANI_NO_PARAMETER)
        {
            maniGraphJsonPutText(w, ", ");
            maniGraphJsonPutKey(w, kOutputKeys[k]);
            maniGraphJsonPutParameterName(w, source, parameters[k]);
        }
    }
}
