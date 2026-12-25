// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "rigid_pair.h"

#include "appearance.h"
#include "direction.h"
#include "neighbor.h"
#include "rigid_colour.h"
#include "rigid_contact.h"
#include "rigid_sleep.h"

#include <math.h>
#include <string.h>

static float Dot(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// Body i's shape and pose.
static mvfxBodyShape ShapeAt(const mvfxRigidSolve* s, int32_t i, mvfxBodyPose* pose)
{
    float size[3];
    mvfxBodyMass mass;
    mvfxSizeOf(s->instance, s->emitter, i, size);
    for (int32_t k = 0; k < 3; ++k)
    {
        pose->x[k] = s->x[k][i];
    }
    for (int32_t k = 0; k < 4; ++k)
    {
        pose->q[k] = s->q[k][i];
    }
    return mvfxBodyShapeOf(s->rigid, s->hull, size, &mass);
}

// Bodies i and j as a pair's solve takes them: in the lighter's mass
// unit, each in its own length unit. Each one's inverse mass and inertia
// are its own times a power of two of at most 1, so neither leaves
// binary32's range, and one past 2^150 times the other's mass moves no
// more than the world.
static void PairBodies(const mvfxRigidSolve* s, int32_t i, int32_t j, mvfxBody* a, mvfxBody* b)
{
    *a = mvfxLoadBody(s, i);
    *b = mvfxLoadBody(s, j);
    int32_t unit = a->massUnit < b->massUnit ? a->massUnit : b->massUnit;
    mvfxBodyToUnits(a, unit, a->lengthUnit);
    mvfxBodyToUnits(b, unit, b->lengthUnit);
}

// A contact's offsets from both bodies' centers and its depth, at the
// bodies' poses or at their start poses.
static float PairDepth(const mvfxPairContact* c, const mvfxBody* a, const mvfxBody* b, bool start,
                       float ra[3], float rb[3])
{
    mvfxRotate(start ? a->q0 : a->q, c->onA, ra);
    mvfxRotate(start ? b->q0 : b->q, c->onB, rb);
    const float* xa = start ? a->x0 : a->x;
    const float* xb = start ? b->x0 : b->x;
    const float gap[3] = {xa[0] + ra[0] - xb[0] - rb[0], xa[1] + ra[1] - xb[1] - rb[1],
                          xa[2] + ra[2] - xb[2] - rb[2]};
    return Dot(gap, c->normal);
}

// The speed along the normal of a's point from b's.
static float PairSpeed(const mvfxPairContact* c, const mvfxBody* a, const mvfxBody* b,
                       const float ra[3], const float rb[3])
{
    float va[3];
    float vb[3];
    mvfxBodyPointVelocity(a, ra, va);
    mvfxBodyPointVelocity(b, rb, vb);
    const float v[3] = {va[0] - vb[0], va[1] - vb[1], va[2] - vb[2]};
    return Dot(v, c->normal);
}

// Adds a's contacts with b to the pool, as far as it holds them.
static void AddPair(const mvfxRigidSolve* s, int32_t a, int32_t b, const mvfxBodyContacts* list)
{
    mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    int64_t room = (int64_t)s->rigid->maxBodyContacts * state->count;
    // Touched whatever the pool then holds of them, as on the GPU, whose
    // bodies cannot tell which contacts are dropped before all are counted.
    s->flags[a] |= list->count > 0 ? MVFX_RIGID_TOUCHED : 0;
    s->flags[b] |= list->count > 0 ? MVFX_RIGID_TOUCHED : 0;
    mvfxBody bodyA = mvfxLoadBody(s, a);
    mvfxBody bodyB = mvfxLoadBody(s, b);
    for (int32_t i = 0; i < list->count; ++i)
    {
        if (state->rigidPairCount >= room)
        {
            state->rigidContactsDropped += (uint64_t)(list->count - i);
            return;
        }
        const mvfxBodyContact* from = &list->items[i];
        mvfxPairContact* c = &state->rigidPairs[state->rigidPairCount++];
        *c = (mvfxPairContact){.a = a, .b = b};
        const float offset[3] = {from->surface[0] - bodyB.x[0], from->surface[1] - bodyB.x[1],
                                 from->surface[2] - bodyB.x[2]};
        const float inverse[4] = {-bodyB.q[0], -bodyB.q[1], -bodyB.q[2], bodyB.q[3]};
        mvfxRotate(inverse, offset, c->onB);
        for (int32_t k = 0; k < 3; ++k)
        {
            c->onA[k] = from->body[k];
            c->normal[k] = from->normal[k];
        }
        float ra[3];
        float rb[3];
        (void)PairDepth(c, &bodyA, &bodyB, false, ra, rb);
        c->speed = PairSpeed(c, &bodyA, &bodyB, ra, rb);
    }
}

// The most levels of the pair grid: bodies' reaches from the smallest to
// 2^23 times it each have their own.
#define MOST_LEVELS 24

// Body i's reach.
static float ReachOf(const mvfxRigidSolve* s, int32_t i)
{
    return s->mass[MVFX_RIGID_REACH * s->stride + (size_t)i];
}

// The level of a reach: the least L with reach at most base 2^L, its cells
// 2 base 2^L wide (so two bodies of it or below that meet are in
// neighboring cells).
static int32_t LevelOf(float reach, float base)
{
    int32_t level = 0;
    float bound = base;
    while (reach > bound && level < MOST_LEVELS - 1)
    {
        bound *= 2.0f;
        level += 1;
    }
    return level;
}

// Moves v[root] down the heap of v[0, end) to its place.
static void SiftDown(int32_t* v, int32_t root, int32_t end)
{
    for (int32_t child = 2 * root + 1; child < end; child = 2 * root + 1)
    {
        child += child + 1 < end && v[child + 1] > v[child] ? 1 : 0;
        if (v[root] >= v[child])
        {
            return;
        }
        int32_t swap = v[root];
        v[root] = v[child];
        v[child] = swap;
        root = child;
    }
}

// Sorts n indexes ascending by heapsort.
static void SortIndexes(int32_t* v, int32_t n)
{
    for (int32_t start = n / 2 - 1; start >= 0; --start)
    {
        SiftDown(v, start, n);
    }
    for (int32_t end = n - 1; end > 0; --end)
    {
        int32_t top = v[0];
        v[0] = v[end];
        v[end] = top;
        SiftDown(v, 0, end);
    }
}

// A level's cell width: twice the base times 2^level.
static float CellOf(float base, int32_t level)
{
    return (float)ldexp(2.0 * (double)base, level);
}

// The pair grid: its smallest reach and its levels with bodies.
typedef struct Levels
{
    float base;
    uint32_t present;
} Levels;

// Whether a pair is wanted: not two sleeping bodies, which stay as they
// lie; waking, only an awake body with a sleeping one.
MVFX_NODISCARD static bool Wanted(const mvfxRigidSolve* s, int32_t a, int32_t b, bool waking)
{
    bool asleep = mvfxBodyAsleep(s, a);
    return waking ? asleep != mvfxBodyAsleep(s, b) : !asleep || !mvfxBodyAsleep(s, b);
}

// The first of a grid's entries from `from` to `end` (ascending bodies)
// whose body is above a.
static int32_t FirstAbove(const mvfxNeighborGrid* grid, int32_t from, int32_t end, int32_t a)
{
    while (from < end)
    {
        int32_t mid = from + (end - from) / 2;
        if (grid->index[mid] <= a)
        {
            from = mid + 1;
        }
        else
        {
            end = mid;
        }
    }
    return from;
}

// Body a's candidates at one level of the grid: its bodies within reach
// whose pair with a is a's to find (those of a's level after it, all of
// a higher one), at most MVFX_MAX_BODY_CANDIDATES + 1 from each cell's
// slot, appended from at. A slot holds its bodies in ascending order, so
// those are its least.
static int32_t CandidatesAt(const mvfxRigidSolve* s, int32_t a, int32_t level, const Levels* levels,
                            int32_t at)
{
    mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    const mvfxNeighborGrid* grid = &state->rigidGrid;
    float inverseCell = 1.0f / CellOf(levels->base, level);
    int32_t own = LevelOf(ReachOf(s, a), levels->base);
    int32_t cell[3];
    for (int32_t k = 0; k < 3; ++k)
    {
        cell[k] = mvfxGridCell(s->x[k][a], inverseCell);
    }
    uint32_t visited[27];
    int32_t visits = 0;
    for (int32_t n = 0; n < 27; ++n)
    {
        int32_t around[3] = {cell[0] + n % 3 - 1, cell[1] + n / 3 % 3 - 1, cell[2] + n / 9 - 1};
        uint32_t key = mvfxLevelKey(around, level, grid->mask);
        bool seen = false;
        for (int32_t v = 0; v < visits; ++v)
        {
            seen = seen || visited[v] == key;
        }
        visited[visits] = key;
        visits += seen ? 0 : 1;
        int32_t end = grid->table[key + 1u];
        int32_t e = seen ? end : grid->table[key];
        // Of a's level only those after a are a's.
        e = level == own ? FirstAbove(grid, e, end, a) : e;
        for (int32_t taken = 0; e < end && taken <= MVFX_MAX_BODY_CANDIDATES; ++e)
        {
            int32_t b = grid->index[e];
            state->rigidExamined += 1u;
            float reach = ReachOf(s, a) + ReachOf(s, b);
            float square = 0.0f;
            for (int32_t k = 0; k < 3; ++k)
            {
                float d = s->x[k][a] - s->x[k][b];
                square += d * d;
            }
            // Of this level (keys of others may share the slot).
            if (LevelOf(ReachOf(s, b), levels->base) == level && square < reach * reach)
            {
                state->rigidCandidates[at++] = b;
                taken += 1;
            }
        }
    }
    return at;
}

// Body a's candidates, ascending: the least MVFX_MAX_BODY_CANDIDATES of
// the bodies within reach whose pair is a's to find at every level from
// its own, then those of them wanted; capped when there were more.
static int32_t CandidatesOf(const mvfxRigidSolve* s, int32_t a, const Levels* levels, bool waking,
                            bool* capped)
{
    mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    int32_t* found = state->rigidCandidates;
    int32_t count = 0;
    for (int32_t level = LevelOf(ReachOf(s, a), levels->base); level < MOST_LEVELS; ++level)
    {
        if ((levels->present >> level & 1u) != 0u)
        {
            count = CandidatesAt(s, a, level, levels, count);
        }
    }
    SortIndexes(found, count);
    *capped = count > MVFX_MAX_BODY_CANDIDATES;
    count = *capped ? MVFX_MAX_BODY_CANDIDATES : count;
    int32_t wanted = 0;
    for (int32_t c = 0; c < count; ++c)
    {
        found[wanted] = found[c];
        wanted += Wanted(s, a, found[c], waking) ? 1 : 0;
    }
    return wanted;
}

// Body a's pairs to find, met in the order of the other body's index
// (whatever the grid's layout), each as its lower index against its
// higher.
static void PairsOf(const mvfxRigidSolve* s, int32_t a, const Levels* levels)
{
    mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    bool capped = false;
    int32_t count = CandidatesOf(s, a, levels, false, &capped);
    state->rigidCandidateCappedBodyCount += capped ? 1u : 0u;
    for (int32_t c = 0; c < count; ++c)
    {
        int32_t b = state->rigidCandidates[c];
        int32_t low = a < b ? a : b;
        int32_t high = a < b ? b : a;
        mvfxBodyPose poseLow;
        mvfxBodyPose poseHigh;
        mvfxBodyShape shapeLow = ShapeAt(s, low, &poseLow);
        mvfxBodyShape shapeHigh = ShapeAt(s, high, &poseHigh);
        mvfxBodyContacts list = {.count = 0};
        mvfxGatherPairContacts(&poseLow, &shapeLow, &poseHigh, &shapeHigh, &list);
        state->rigidContactsDropped += (uint64_t)list.capped;
        state->rigidSearchStopCount += (uint64_t)list.searchesCapped;
        AddPair(s, low, high, &list);
    }
}

// The pair grid of the first count bodies at their poses: a hierarchical
// grid (Mirtich 1996), each body in the cells of its reach's level, so
// one large body does not make every cell large.
static Levels BuildLevels(const mvfxRigidSolve* s, int32_t count)
{
    mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    Levels levels = {.base = INFINITY};
    float widest = 0.0f;
    for (int32_t i = 0; i < count; ++i)
    {
        levels.base = fminf(levels.base, ReachOf(s, i));
        widest = fmaxf(widest, ReachOf(s, i));
    }
    levels.base = fmaxf(levels.base, fmaxf((float)ldexp((double)widest, 1 - MOST_LEVELS), 1e-6f));
    mvfxNeighborGrid* grid = &state->rigidGrid;
    for (int32_t i = 0; i < count; ++i)
    {
        int32_t level = LevelOf(ReachOf(s, i), levels.base);
        float inverseCell = 1.0f / CellOf(levels.base, level);
        int32_t cell[3];
        for (int32_t k = 0; k < 3; ++k)
        {
            cell[k] = mvfxGridCell(s->x[k][i], inverseCell);
        }
        grid->keys[i] = mvfxLevelKey(cell, level, grid->mask);
        levels.present |= 1u << level;
    }
    mvfxBuildKeyedGrid(grid, count);
    return levels;
}

void mvfxFindBodyPairs(const mvfxRigidSolve* s, int32_t count)
{
    mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    state->rigidPairCount = 0;
    if (s->rigid->maxBodyContacts == 0 || count < 2)
    {
        return;
    }
    Levels levels = BuildLevels(s, count);
    for (int32_t a = 0; a < count; ++a)
    {
        PairsOf(s, a, &levels);
    }
    mvfxColourBodyPairs(state, count);
}

bool mvfxWakeTouching(const mvfxRigidSolve* s, int32_t count)
{
    int32_t asleep = 0;
    for (int32_t i = 0; i < count; ++i)
    {
        asleep += mvfxBodyAsleep(s, i) ? 1 : 0;
    }
    if (s->rigid->maxBodyContacts == 0 || asleep == 0 || asleep == count)
    {
        return false;
    }
    mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    Levels levels = BuildLevels(s, count);
    // Sweeps until one wakes none: a body woken in a sweep wakes the
    // sleepers it meets later in it and in the next, so a whole pile
    // wakes whatever its bodies' order.
    bool woke = false;
    for (bool sweep = true; sweep;)
    {
        sweep = false;
        for (int32_t a = 0; a < count; ++a)
        {
            bool capped = false;
            int32_t found = CandidatesOf(s, a, &levels, true, &capped);
            for (int32_t c = 0; c < found; ++c)
            {
                int32_t b = state->rigidCandidates[c];
                int32_t sleeper = mvfxBodyAsleep(s, a) ? a : b;
                // A sleeper met by a body woken earlier in this sweep is
                // no longer one.
                if (mvfxBodyAsleep(s, sleeper))
                {
                    s->sleep[sleeper] = 0.0f;
                    s->flags[sleeper] |= MVFX_RIGID_WOKEN;
                    sweep = true;
                }
            }
        }
        woke = woke || sweep;
    }
    return woke;
}

// A pair's patch of contacts from first to end: their centers on each
// body (in its frame, and as offsets from them at their poses and start
// poses) and normal
// weighted by their normal multipliers, the multipliers' sum and their
// normal impulses' over the substep; false when none pushed.
typedef struct PairPatch
{
    float onA[3];
    float onB[3];
    float ra[3];
    float rb[3];
    float ra0[3];
    float rb0[3];
    float n[3];
    float load;
    float pressed;
    float radius;
    mvfxPatchSpread spreadA;
    mvfxPatchSpread spreadB;
} PairPatch;

MVFX_NODISCARD static bool PatchOf(const mvfxRigidSolve* s, const mvfxBody* a, const mvfxBody* b,
                                   int32_t first, int32_t end, PairPatch* out)
{
    const mvfxPairContact* pairs = s->instance->emitters[s->emitter].rigidPairs;
    mvfxPairContact patch = {.a = 0};
    *out = (PairPatch){.load = 0.0f};
    for (int32_t i = first; i < end; ++i)
    {
        float lambda = fmaxf(pairs[i].lambda, 0.0f);
        out->load += lambda;
        out->pressed += lambda > 0.0f ? lambda / s->h + pairs[i].applied : 0.0f;
        for (int32_t k = 0; k < 3; ++k)
        {
            patch.onA[k] += lambda * pairs[i].onA[k];
            patch.onB[k] += lambda * pairs[i].onB[k];
            patch.normal[k] += lambda * pairs[i].normal[k];
        }
    }
    if (!(out->load > 0.0f) || !mvfxNormalize(patch.normal))
    {
        return false;
    }
    for (int32_t k = 0; k < 3; ++k)
    {
        patch.onA[k] /= out->load;
        patch.onB[k] /= out->load;
        out->onA[k] = patch.onA[k];
        out->onB[k] = patch.onB[k];
        out->n[k] = patch.normal[k];
    }
    (void)PairDepth(&patch, a, b, true, out->ra0, out->rb0);
    (void)PairDepth(&patch, a, b, false, out->ra, out->rb);
    // The radius on a, its normal in a's frame.
    float n[3];
    const float inverse[4] = {-a->q[0], -a->q[1], -a->q[2], a->q[3]};
    mvfxRotate(inverse, patch.normal, n);
    for (int32_t i = first; i < end; ++i)
    {
        float lambda = fmaxf(pairs[i].lambda, 0.0f);
        float d[3] = {pairs[i].onA[0] - patch.onA[0], pairs[i].onA[1] - patch.onA[1],
                      pairs[i].onA[2] - patch.onA[2]};
        out->radius += lambda * mvfxBodyAcross(a, d, n);
        if (out->spreadA.count < MVFX_MAX_RIGID_CONTACTS)
        {
            mvfxRotate(a->q, pairs[i].onA, out->spreadA.offsets[out->spreadA.count++]);
            mvfxRotate(b->q, pairs[i].onB, out->spreadB.offsets[out->spreadB.count++]);
        }
    }
    out->radius /= out->load;
    return true;
}

// The start-pose places of a pair's contacts' mean point on each body,
// a's less b's.
static void StartApart(const mvfxBody* a, const mvfxBody* b, const float onA[3], const float onB[3],
                       float out[3])
{
    float ra[3];
    float rb[3];
    mvfxRotate(a->q0, onA, ra);
    mvfxRotate(b->q0, onB, rb);
    for (int32_t k = 0; k < 3; ++k)
    {
        out[k] = a->x0[k] + ra[k] - b->x0[k] - rb[k];
    }
}

// Holds a pair's contacts from first to end where post-stabilization
// found them, apart before by `before` (StartApart): its pushes out of
// the start's depth turn the bodies about their centers, which slid the
// contacts across each other at the start pose unseen by friction (the
// pose moved alike), and a box held on another walked down a slope and
// was turned back each time it began to tip. The slide across the mean
// normal is pushed back at the contacts' mean point, start pose and pose
// alike.
static void HoldStabilized(mvfxBody* a, mvfxBody* b, const mvfxPairContact* pairs, int32_t first,
                           int32_t end, const float onA[3], const float onB[3],
                           const float before[3])
{
    float after[3];
    StartApart(a, b, onA, onB, after);
    float n[3] = {0.0f, 0.0f, 0.0f};
    for (int32_t i = first; i < end; ++i)
    {
        for (int32_t k = 0; k < 3; ++k)
        {
            n[k] += pairs[i].normal[k];
        }
    }
    if (!mvfxNormalize(n))
    {
        return;
    }
    float slide[3] = {after[0] - before[0], after[1] - before[1], after[2] - before[2]};
    float along = Dot(slide, n);
    for (int32_t k = 0; k < 3; ++k)
    {
        slide[k] -= along * n[k];
    }
    float slid = mvfxBodyLength(a, slide);
    if (!(slid > 0.0f))
    {
        return;
    }
    const float u[3] = {slide[0] / slid, slide[1] / slid, slide[2] / slid};
    float lambda = slid / (mvfxBodyWeight(a, a->q0, onA, u) + mvfxBodyWeight(b, b->q0, onB, u));
    const float p[3] = {-lambda * u[0], -lambda * u[1], -lambda * u[2]};
    const float back[3] = {-p[0], -p[1], -p[2]};
    mvfxBodyPush(a, a->q0, onA, p, true);
    mvfxBodyPush(b, b->q0, onB, back, true);
}

// A contact's depth at the bodies' start poses, 0 where they are apart.
static float StartDepth(const mvfxPairContact* c, const mvfxBody* a, const mvfxBody* b)
{
    float ra[3];
    float rb[3];
    return fminf(PairDepth(c, a, b, true, ra, rb), 0.0f);
}

// A pass over a pair's contacts from first to end: their start poses
// pushed out of the depth there with their poses (post-stabilization, as
// the world's contacts) in the stage for it, else their poses pushed apart,
// then with friction their static friction. A pair without a colour (left)
// is pushed apart only out of the depth its start pose does not have: its
// shares take more passes to end a depth than there are, and what they
// left there, pushed out here, became speed. Hundreds of boxes born at one
// place had fifteen times the energy they have with colours.
static void SolvePair(const mvfxRigidSolve* s, mvfxBody* a, mvfxBody* b, int32_t first, int32_t end,
                      mvfxContactStage stage, bool backward, bool left)
{
    bool start = stage == mvfx_stageStabilize;
    mvfxPairContact* pairs = s->instance->emitters[s->emitter].rigidPairs;
    float onA[3] = {0.0f, 0.0f, 0.0f};
    float onB[3] = {0.0f, 0.0f, 0.0f};
    for (int32_t i = first; i < end; ++i)
    {
        for (int32_t k = 0; k < 3; ++k)
        {
            onA[k] += pairs[i].onA[k] / (float)(end - first);
            onB[k] += pairs[i].onB[k] / (float)(end - first);
        }
    }
    float before[3];
    StartApart(a, b, onA, onB, before);
    for (int32_t step = first; step < end; ++step)
    {
        mvfxPairContact* c = &pairs[mvfxPassIndex(first, end, step, backward)];
        float ra[3];
        float rb[3];
        float depth = PairDepth(c, a, b, start, ra, rb);
        depth -= left && !start ? StartDepth(c, a, b) : 0.0f;
        if (!(depth < 0.0f))
        {
            continue;
        }
        const float* qa = start ? a->q0 : a->q;
        const float* qb = start ? b->q0 : b->q;
        float lambda = -depth / (mvfxBodyWeight(a, qa, c->onA, c->normal) +
                                 mvfxBodyWeight(b, qb, c->onB, c->normal));
        c->lambda += start ? 0.0f : lambda;
        const float p[3] = {lambda * c->normal[0], lambda * c->normal[1], lambda * c->normal[2]};
        const float back[3] = {-p[0], -p[1], -p[2]};
        mvfxBodyPush(a, qa, c->onA, p, start);
        mvfxBodyPush(b, qb, c->onB, back, start);
    }
    if (start)
    {
        HoldStabilized(a, b, pairs, first, end, onA, onB, before);
    }
    PairPatch patch;
    if (stage == mvfx_stagePush && PatchOf(s, a, b, first, end, &patch))
    {
        mvfxRubPatch(s, a, patch.onA, patch.ra, patch.ra0, b, patch.onB, patch.rb, patch.rb0,
                     patch.n, patch.load, &patch.spreadA, &patch.spreadB, &pairs[first].rubbed);
        mvfxTwistPatch(s, a, b, patch.n, mvfxTurnLimit(a, b, patch.load, patch.radius),
                       &pairs[first].twisted);
    }
}

// A pass of restitution over a pair's contacts from first to end, then
// its patch's dynamic friction, as a body's with the world.
static void BouncePair(const mvfxRigidSolve* s, mvfxBody* a, mvfxBody* b, int32_t first,
                       int32_t end, bool backward)
{
    mvfxPairContact* pairs = s->instance->emitters[s->emitter].rigidPairs;
    for (int32_t step = first; step < end; ++step)
    {
        mvfxPairContact* c = &pairs[mvfxPassIndex(first, end, step, backward)];
        if (!(c->lambda > 0.0f))
        {
            continue;
        }
        float ra[3];
        float rb[3];
        (void)PairDepth(c, a, b, false, ra, rb);
        float normal = PairSpeed(c, a, b, ra, rb);
        float weight =
            mvfxBodyWeight(a, a->q, c->onA, c->normal) + mvfxBodyWeight(b, b->q, c->onB, c->normal);
        float total = fmaxf(c->applied + (mvfxBounceTarget(s, c->speed) - normal) / weight,
                            -c->lambda / s->h);
        float j = total - c->applied;
        c->applied = total;
        const float impulse[3] = {j * c->normal[0], j * c->normal[1], j * c->normal[2]};
        const float back[3] = {-impulse[0], -impulse[1], -impulse[2]};
        mvfxBodyKick(a, c->onA, impulse);
        mvfxBodyKick(b, c->onB, back);
    }
    PairPatch patch;
    if (PatchOf(s, a, b, first, end, &patch))
    {
        mvfxSlowPatch(a, patch.onA, patch.ra, b, patch.onB, patch.rb, patch.n, patch.pressed,
                      &patch.spreadA, &patch.spreadB, s->rigid->dynamicFriction,
                      &pairs[first].slowed);
        mvfxUnspinPatch(
            a, b, patch.n,
            mvfxTurnLimit(a, b, s->rigid->dynamicFriction * patch.pressed, patch.radius),
            &pairs[first].spun);
    }
}

// Run r's bodies a and b through its contacts in a pass.
static void PassPair(const mvfxRigidSolve* s, int32_t r, mvfxBody* a, mvfxBody* b,
                     mvfxContactStage stage, bool backward)
{
    const mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    int32_t first = state->rigidRunStart[r];
    bool left = state->rigidRunColours[r] == MVFX_PAIR_COLOURS;
    int32_t end =
        r + 1 < state->rigidRunCount ? state->rigidRunStart[r + 1] : state->rigidPairCount;
    if (stage == mvfx_stageBounce)
    {
        BouncePair(s, a, b, first, end, backward);
        return;
    }
    SolvePair(s, a, b, first, end, stage, backward, left);
}

// A body's state in a pass, in mvfxPairTurn's order of moves.
static void StateOf(const mvfxBody* b, double out[MVFX_PAIR_MOVES])
{
    for (int32_t k = 0; k < 3; ++k)
    {
        out[k] = (double)b->x[k];
        out[3 + k] = (double)b->v[k];
        out[6 + k] = (double)b->w[k];
        out[9 + k] = (double)b->x0[k];
    }
    for (int32_t k = 0; k < 4; ++k)
    {
        out[12 + k] = (double)b->q[k];
        out[16 + k] = (double)b->q0[k];
    }
}

// Adds to a body's moves those from `before` to the body.
static void AddMoves(mvfxPairTurn* turn, const double before[MVFX_PAIR_MOVES], const mvfxBody* b)
{
    double after[MVFX_PAIR_MOVES];
    StateOf(b, after);
    for (int32_t k = 0; k < MVFX_PAIR_MOVES; ++k)
    {
        turn->moves[k] += after[k] - before[k];
    }
}

// The body with a share of its mass, a part in n.
static void ShareMass(mvfxBody* b, int32_t n)
{
    b->inverseMass *= (float)n;
    for (int32_t k = 0; k < 6; ++k)
    {
        b->inverseInertia[k] *= (float)n;
    }
}

// Moves body i by the mean of its moves.
static void MoveByMean(const mvfxRigidSolve* s, int32_t i, const mvfxPairTurn* turn)
{
    mvfxBody b = mvfxLoadBody(s, i);
    double at[MVFX_PAIR_MOVES];
    StateOf(&b, at);
    for (int32_t k = 0; k < MVFX_PAIR_MOVES; ++k)
    {
        at[k] += turn->moves[k] / (double)turn->left;
    }
    double q = sqrt(at[12] * at[12] + at[13] * at[13] + at[14] * at[14] + at[15] * at[15]);
    double q0 = sqrt(at[16] * at[16] + at[17] * at[17] + at[18] * at[18] + at[19] * at[19]);
    for (int32_t k = 0; k < 3; ++k)
    {
        b.x[k] = (float)at[k];
        b.v[k] = (float)at[3 + k];
        b.w[k] = (float)at[6 + k];
        b.x0[k] = (float)at[9 + k];
    }
    for (int32_t k = 0; k < 4 && turn->left > 1; ++k)
    {
        b.q[k] = (float)(at[12 + k] / q);
        b.q0[k] = (float)(at[16 + k] / q0);
    }
    for (int32_t k = 0; k < 4 && turn->left == 1; ++k)
    {
        b.q[k] = (float)at[12 + k];
        b.q0[k] = (float)at[16 + k];
    }
    mvfxStoreBody(s, i, &b);
}

// A pass over the runs without a colour, all from the bodies as they are:
// each body's mass is split evenly among its runs of these, each solved
// with its share, and the body moved by the mean of what they gave it, so
// that the impulses are what its whole mass takes (Tonge's mass
// splitting). It cannot add energy as solving them at once with whole
// masses does, and it converges more slowly than the colours.
static void PassLeft(const mvfxRigidSolve* s, mvfxContactStage stage, bool backward)
{
    const mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    for (int32_t k = state->rigidColouredCount; k < state->rigidRunCount; ++k)
    {
        const mvfxPairContact* c =
            &state->rigidPairs[state->rigidRunStart[state->rigidRunOrder[k]]];
        memset(state->rigidPairTurns[c->a].moves, 0, sizeof state->rigidPairTurns[c->a].moves);
        memset(state->rigidPairTurns[c->b].moves, 0, sizeof state->rigidPairTurns[c->b].moves);
    }
    for (int32_t k = state->rigidColouredCount; k < state->rigidRunCount; ++k)
    {
        int32_t r = state->rigidRunOrder[k];
        const mvfxPairContact* c = &state->rigidPairs[state->rigidRunStart[r]];
        mvfxPairTurn* turnA = &state->rigidPairTurns[c->a];
        mvfxPairTurn* turnB = &state->rigidPairTurns[c->b];
        mvfxBody a;
        mvfxBody b;
        PairBodies(s, c->a, c->b, &a, &b);
        double beforeA[MVFX_PAIR_MOVES];
        double beforeB[MVFX_PAIR_MOVES];
        StateOf(&a, beforeA);
        StateOf(&b, beforeB);
        ShareMass(&a, turnA->left);
        ShareMass(&b, turnB->left);
        PassPair(s, r, &a, &b, stage, backward);
        AddMoves(turnA, beforeA, &a);
        AddMoves(turnB, beforeB, &b);
    }
    for (int32_t i = 0; i < s->instance->emitters[s->emitter].rigidTurnCount; ++i)
    {
        if (state->rigidPairTurns[i].left > 0 && s->mass[i] > 0.0f)
        {
            MoveByMean(s, i, &state->rigidPairTurns[i]);
        }
    }
}

void mvfxPairPass(const mvfxRigidSolve* s, mvfxContactStage stage, bool backward)
{
    const mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    if (state->rigidPairCount == 0)
    {
        return;
    }
    // Each pair's contacts are a run, the runs in their colours' order
    // (rigid_colour.h): forward from the first, backward from the last, those
    // without a colour behind all others.
    int32_t coloured = state->rigidColouredCount;
    bool left = coloured < state->rigidRunCount;
    if (left && backward)
    {
        PassLeft(s, stage, true);
    }
    for (int32_t k = 0; k < coloured; ++k)
    {
        int32_t r = state->rigidRunOrder[backward ? coloured - 1 - k : k];
        const mvfxPairContact* c = &state->rigidPairs[state->rigidRunStart[r]];
        mvfxBody a;
        mvfxBody b;
        PairBodies(s, c->a, c->b, &a, &b);
        PassPair(s, r, &a, &b, stage, backward);
        mvfxStoreBody(s, c->a, &a);
        mvfxStoreBody(s, c->b, &b);
    }
    if (left && !backward)
    {
        PassLeft(s, stage, false);
    }
}

void mvfxStrikePairs(const mvfxRigidSolve* s)
{
    const mvfxEmitterState* state = &s->instance->emitters[s->emitter];
    for (int32_t i = 0; i < state->rigidPairCount; ++i)
    {
        const mvfxPairContact* c = &state->rigidPairs[i];
        if (!(c->lambda > 0.0f) || !(c->speed < -s->still))
        {
            continue;
        }
        mvfxBody b = mvfxLoadBody(s, c->b);
        float rb[3];
        float point[3];
        mvfxRotate(b.q, c->onB, rb);
        for (int32_t k = 0; k < 3; ++k)
        {
            point[k] = b.x[k] + rb[k];
        }
        const float back[3] = {-c->normal[0], -c->normal[1], -c->normal[2]};
        mvfxStrikeBody(s, c->a, point, c->normal);
        mvfxStrikeBody(s, c->b, point, back);
    }
}
