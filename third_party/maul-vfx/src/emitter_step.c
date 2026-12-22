// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Removing ended particles in place, and the births spawn.h gives in
// tick order, their values from birth.h.

#include "emitter_step.h"

#include "attach.h"
#include "beam.h"
#include "birth.h"
#include "bounds.h"
#include "contact.h"
#include "death_heap.h"
#include "event.h"
#include "event_spawn.h"
#include "host_module.h"
#include "integrate.h"
#include "invariant.h"
#include "liquid.h"
#include "neighbor.h"
#include "plexus.h"
#include "rigid.h"
#include "scene_query.h"
#include "spawn.h"
#include "steer.h"
#include "unit.h"

#include <math.h>
#include <string.h>

// The seconds in a tick, exact.
#define SECONDS_PER_TICK 0x1p-20

// A particle's age in seconds from its birth tick.
static float AgeAt(int64_t clock, int64_t birth)
{
    return (float)((double)(clock - birth) * SECONDS_PER_TICK);
}

// Whether unit u (particle u for an emitter of particles) has ended: by
// its first point's life, as all of a unit's points die together (a
// contact's life loss can shorten a later point's alone).
MVFX_NODISCARD static bool UnitEnded(const mvfxInstance* instance, int32_t emitter, int32_t points,
                                     int32_t u)
{
    const uint32_t* birthLow = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthLow);
    const uint32_t* birthHigh = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthHigh);
    const float* inverseLife = mvfxAttributeArray(instance, emitter, mvfx_attributeInverseLife);
    int32_t i = u * points;
    int64_t birth = (int64_t)(((uint64_t)birthHigh[i] << 32u) | birthLow[i]);
    return AgeAt(instance->clock, birth) * inverseLife[i] >= 1.0f;
}

// Records the deaths of unit u's points at its first point's death tick,
// their places their last, from the step's start.
static void RecordEnded(mvfxInstance* instance, int32_t emitter, int32_t points, int32_t u)
{
    const uint32_t* birthLow = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthLow);
    const uint32_t* birthHigh = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthHigh);
    const float* inverseLife = mvfxAttributeArray(instance, emitter, mvfx_attributeInverseLife);
    int32_t first = u * points;
    int64_t birth = (int64_t)(((uint64_t)birthHigh[first] << 32u) | birthLow[first]);
    int64_t tick = mvfxDeathTick(birth, inverseLife[first]);
    for (int32_t i = first; i < first + points; ++i)
    {
        mvfxRecordEvent(instance, emitter,
                        &(mvfxEventFact){.kind = mvfx_eventDeath,
                                         .particle = i,
                                         .tick = tick,
                                         .placeTick = instance->stepStart});
    }
}

// Removes the units (particles) whose life has ended, moving the rest down
// in order.
static void RemoveEnded(mvfxInstance* instance, int32_t emitter)
{
    mvfxEmitterState* state = &instance->emitters[emitter];
    int32_t points = instance->effect->emitters[emitter].unitPoints;
    int32_t units = state->count / points;
    int32_t kept = 0;
    // The first ended unit: before it nothing moves.
    while (kept < units && !UnitEnded(instance, emitter, points, kept))
    {
        ++kept;
    }
    // The arrays the emitter has, and the runs of the living after it moved
    // down whole, each run's in one move an array.
    const mvfxAttributePlan* plan = &instance->effect->emitters[emitter].plan;
    uint32_t* arrays[MVFX_ATTRIBUTE_COUNT];
    int32_t arrayCount = 0;
    for (int32_t a = 0; a < MVFX_ATTRIBUTE_COUNT; ++a)
    {
        if (mvfxHasAttribute(plan, a))
        {
            arrays[arrayCount++] = mvfxAttributeArray(instance, emitter, a);
        }
    }
    int32_t u = kept;
    while (u < units)
    {
        for (; u < units && UnitEnded(instance, emitter, points, u); ++u)
        {
            RecordEnded(instance, emitter, points, u);
        }
        int32_t start = u;
        while (u < units && !UnitEnded(instance, emitter, points, u))
        {
            ++u;
        }
        // Moves down only: what it overwrites is behind the scan.
        size_t run = (size_t)(u - start) * (size_t)points;
        for (int32_t a = 0; a < arrayCount && u > start; ++a)
        {
            memmove(arrays[a] + (size_t)kept * (size_t)points,
                    arrays[a] + (size_t)start * (size_t)points, run * sizeof(uint32_t));
        }
        kept += u - start;
    }
    state->count = kept * points;
}

int64_t mvfxDeathTick(int64_t birth, float inverseLife)
{
    double life = 1.0 / (double)inverseLife;
    int64_t span = (int64_t)ceil(life * (double)MVFX_TICKS_PER_SECOND);
    int64_t tick = birth + (span > 1 ? span : 1);
    while (tick > birth + 1 && AgeAt(tick - 1, birth) * inverseLife >= 1.0f)
    {
        --tick;
    }
    while (AgeAt(tick, birth) * inverseLife < 1.0f)
    {
        ++tick;
    }
    return tick;
}

// The units an emitter holds at most, and those alive: its particles for
// an emitter of particles.
static int64_t UnitCapacity(const mvfxInstance* instance, int32_t emitter)
{
    return instance->emitters[emitter].capacity / instance->effect->emitters[emitter].unitPoints;
}

static int64_t LiveUnits(const mvfxInstance* instance, int32_t emitter)
{
    return instance->emitters[emitter].count / instance->effect->emitters[emitter].unitPoints;
}

// Moves the particles alive at the step's start: as units by XPBD, as
// rigid bodies, as a liquid, or each as a particle.
static void MoveLive(mvfxInstance* instance, int32_t emitter)
{
    if (instance->effect->emitters[emitter].unitPoints > 1)
    {
        mvfxStepUnits(instance, emitter);
        return;
    }
    if (instance->effect->emitters[emitter].rigid.enable)
    {
        mvfxStepRigid(instance, emitter);
        return;
    }
    const mvfxLiquidDef* liquid = &instance->effect->emitters[emitter].liquid;
    if (liquid->enable && liquid->solver == mvfx_liquidGrid)
    {
        mvfxMoveGridLiquid(instance, emitter);
        return;
    }
    if (liquid->enable)
    {
        mvfxStepLiquid(instance, emitter);
        return;
    }
    mvfxIntegrateEmitter(instance, emitter);
}

// Whether the step's births fit beside the live units: they are counted
// on a copy of the cursors, up to the room there is.
MVFX_NODISCARD static bool BirthsFit(const mvfxInstance* instance, int32_t emitter)
{
    int64_t room = UnitCapacity(instance, emitter) - LiveUnits(instance, emitter);
    mvfxBirths births;
    mvfxOpenBirths(instance, emitter, &births);
    int64_t tick = 0;
    int64_t count =
        instance->emitters[emitter].hostCount + instance->emitters[emitter].eventQueueCount;
    while (count <= room)
    {
        int64_t next = mvfxNextBirths(&births, instance->clock, &tick);
        if (next == 0)
        {
            return true;
        }
        count += next;
    }
    return false;
}

// Appends the event births of the queue from next up to a tick, with room
// for all: those that live past the step.
static void AppendEventBirthsBy(mvfxInstance* instance, int32_t emitter, int64_t limit,
                                int32_t* next)
{
    mvfxEmitterState* state = &instance->emitters[emitter];
    for (; *next < state->eventQueueCount && state->eventQueue[*next].tick <= limit; ++*next)
    {
        uint64_t k = state->owed;
        state->owed = mvfxSaturatingAdd(state->owed, 1);
        int64_t tick = state->eventQueue[*next].tick;
        float inverseLife =
            mvfxInverseLifeOf(instance, emitter, state->eventQueue[*next].key, tick);
        if (AgeAt(instance->clock, tick) * inverseLife < 1.0f)
        {
            mvfxBirth birth = {k, tick, 0, 1, -1, *next + 1};
            mvfxAppendBirth(instance, emitter, &birth, inverseLife);
        }
    }
}

// The most strikes of a beam a step works through: past them the beam is
// struck at the step's end, so a lifetime of a tick costs no more than
// this in a step of any length.
#define MAX_STRIKES_A_STEP 64

bool mvfxNextStrike(mvfxInstance* instance, int32_t emitter, mvfxStrike* strike)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    mvfxEmitterState* state = &instance->emitters[emitter];
    if (!compiled->beam.enable)
    {
        return false;
    }
    int32_t points = compiled->beam.segments + 1;
    for (int32_t strikes = 0;
         state->beamStrike <= instance->clock && state->beamStrike < instance->stopTick; ++strikes)
    {
        if (strikes == MAX_STRIKES_A_STEP)
        {
            state->beamStrike = instance->clock;
        }
        int64_t tick = state->beamStrike;
        uint64_t first = state->owed;
        float inverseLife = mvfxInverseLifeOf(instance, emitter, first, tick);
        int64_t death = mvfxDeathTick(tick, inverseLife);
        state->beamStrike = death;
        state->owed = mvfxSaturatingAdd(state->owed, (uint64_t)points);
        if (death > instance->clock)
        {
            *strike = (mvfxStrike){first, tick, inverseLife, points};
            return true;
        }
    }
    return false;
}

// A beam's strike by the step's end, when the emitter holds no particle:
// its points born in order. When a strike's tick has come the last one's
// points have ended (their death is that tick), so the emitter's count is
// 0 then whatever else took them.
static void StrikeBeam(mvfxInstance* instance, int32_t emitter)
{
    mvfxStrike strike;
    if (instance->emitters[emitter].count != 0 || !mvfxNextStrike(instance, emitter, &strike))
    {
        return;
    }
    for (int32_t i = 0; i < strike.points; ++i)
    {
        mvfxBirth birth = {
            mvfxSaturatingAdd(strike.first, (uint64_t)i), strike.tick, i, strike.points, -1, 0};
        mvfxAppendBirth(instance, emitter, &birth, strike.inverseLife);
    }
}

// The first particle the step killed, from particle from; count when none
// is. Eight marks at a time, as most steps kill none.
static int32_t FirstKilled(const uint8_t* killed, int32_t from, int32_t count)
{
    int32_t i = from;
    for (; i + 8 <= count; i += 8)
    {
        uint64_t marks = 0;
        memcpy(&marks, killed + i, sizeof marks);
        if (marks != 0)
        {
            break;
        }
    }
    while (i < count && killed[i] == 0)
    {
        ++i;
    }
    return i;
}

// Takes out the particles the step killed, keeping the others' order,
// and counts them.
static void RemoveKilled(mvfxInstance* instance, int32_t emitter)
{
    mvfxEmitterState* state = &instance->emitters[emitter];
    uint8_t* killed = instance->killScratch;
    // A unit dies whole: a kill of any of its points kills it.
    int32_t points = instance->effect->emitters[emitter].unitPoints;
    for (int32_t u = 0; points > 1 && u < state->count / points; ++u)
    {
        uint8_t any = 0;
        for (int32_t j = 0; j < points; ++j)
        {
            any |= killed[u * points + j];
        }
        for (int32_t j = 0; j < points; ++j)
        {
            killed[u * points + j] = any;
        }
    }
    const mvfxAttributePlan* plan = &instance->effect->emitters[emitter].plan;
    // Before the first killed nothing moves.
    int32_t kept = FirstKilled(killed, 0, state->count);
    for (int32_t i = kept; i < state->count; ++i)
    {
        if (killed[i] != 0)
        {
            mvfxRecordEvent(instance, emitter,
                            &(mvfxEventFact){.kind = mvfx_eventDeath,
                                             .killed = true,
                                             .particle = i,
                                             .tick = instance->clock,
                                             .placeTick = instance->clock});
            continue;
        }
        for (int32_t a = 0; kept != i && a < MVFX_ATTRIBUTE_COUNT; ++a)
        {
            if (mvfxHasAttribute(plan, a))
            {
                uint32_t* array = mvfxAttributeArray(instance, emitter, a);
                array[kept] = array[i];
            }
        }
        ++kept;
    }
    // Those a host module's values killed apart (mvfxRunHostModules).
    int32_t gone = state->count - kept;
    int32_t values = state->valuesMarked < gone ? state->valuesMarked : gone;
    state->valueKillCount = mvfxSaturatingAdd(state->valueKillCount, (uint64_t)values);
    state->killCount = mvfxSaturatingAdd(state->killCount, (uint64_t)(gone - values));
    state->valuesMarked = 0;
    state->count = kept;
}

// Runs the host modules before motion; a particle one left with a value
// past its limit is taken out at once, so the step never moves it.
static void RunModulesBeforeMotion(mvfxInstance* instance, int32_t emitter)
{
    mvfxRunHostModules(instance, emitter, mvfx_stageBeforeMotion);
    mvfxEmitterState* state = &instance->emitters[emitter];
    if (state->valuesMarked > 0)
    {
        RemoveKilled(instance, emitter);
        memset(instance->killScratch, 0, (size_t)state->capacity);
    }
}

// The birth the h-th particle of the host's queue is, at the step's start:
// one of the emitter's own where the host gave it no place.
static mvfxBirth QueuedBirth(const mvfxInstance* instance, const mvfxEmitterState* state, int32_t h,
                             uint64_t serial)
{
    const mvfxHostBirth* host = &state->hostQueue[h];
    if (host->batchCount > 0)
    {
        return (mvfxBirth){serial, instance->stepStart, host->batchIndex, host->batchCount, -1, 0};
    }
    return (mvfxBirth){serial, instance->stepStart, h, state->hostCount, h, 0};
}

// The births of a step whose emitter cannot fill: none is dropped, so the
// ones that live past the step are appended in order.
static void BirthsWithRoom(mvfxInstance* instance, int32_t emitter)
{
    mvfxEmitterState* state = &instance->emitters[emitter];
    for (int32_t h = 0; h < state->hostCount; ++h)
    {
        uint64_t k = state->owed;
        state->owed = mvfxSaturatingAdd(state->owed, 1);
        int64_t start = instance->stepStart;
        float inverseLife = mvfxInverseLifeOf(instance, emitter, k, start);
        if (AgeAt(instance->clock, start) * inverseLife < 1.0f)
        {
            mvfxBirth birth = QueuedBirth(instance, state, h, k);
            mvfxAppendBirth(instance, emitter, &birth, inverseLife);
        }
    }
    mvfxBirths births;
    mvfxOpenBirths(instance, emitter, &births);
    int64_t tick = 0;
    int64_t count = 0;
    int32_t next = 0;
    while ((count = mvfxNextBirths(&births, instance->clock, &tick)) > 0)
    {
        // Events' births at a tick come before the emitter's own.
        AppendEventBirthsBy(instance, emitter, tick, &next);
        for (int64_t i = 0; i < count; ++i)
        {
            uint64_t k = state->owed;
            state->owed = mvfxSaturatingAdd(state->owed, 1);
            float inverseLife = mvfxInverseLifeOf(instance, emitter, k, tick);
            if (AgeAt(instance->clock, tick) * inverseLife < 1.0f)
            {
                mvfxBirth birth = {k, tick, i, count, -1, 0};
                mvfxAppendBirth(instance, emitter, &birth, inverseLife);
            }
        }
    }
    AppendEventBirthsBy(instance, emitter, instance->clock, &next);
    mvfxSaveBirths(instance, &births);
}

// Replays the event births of the queue from next up to a tick in a full
// emitter: each tick's deaths first, dropped when it is full.
static void AcceptEventBirthsBy(mvfxInstance* instance, int32_t emitter, mvfxDeathHeap* heap,
                                int64_t limit, int32_t* next, int32_t* accepted)
{
    mvfxEmitterState* state = &instance->emitters[emitter];
    for (; *next < state->eventQueueCount && state->eventQueue[*next].tick <= limit; ++*next)
    {
        int64_t tick = state->eventQueue[*next].tick;
        (void)mvfxPopDeathsBy(heap, tick);
        uint64_t k = state->owed;
        state->owed = mvfxSaturatingAdd(state->owed, 1);
        if (heap->count >= UnitCapacity(instance, emitter))
        {
            state->birthsDropped = mvfxSaturatingAdd(state->birthsDropped, 1);
            continue;
        }
        int64_t death = mvfxDeathTick(
            tick, mvfxInverseLifeOf(instance, emitter, state->eventQueue[*next].key, tick));
        mvfxPushDeath(heap, death);
        if (death > instance->clock)
        {
            instance->acceptedScratch[(*accepted)++] = (mvfxBirth){k, tick, 0, 1, -1, *next + 1};
        }
    }
}

// The births of a step whose emitter may fill, replayed in tick order as
// if it were stepped one tick at a time (each tick's deaths before its
// births): births that find the emitter full are dropped, the last of a
// burst's first. The particles alive at the step's start are those before
// it, and stay until their death ticks.
static void BirthsInTickOrder(mvfxInstance* instance, int32_t emitter)
{
    mvfxEmitterState* state = &instance->emitters[emitter];
    const uint32_t* birthLow = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthLow);
    const uint32_t* birthHigh = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthHigh);
    const float* inverseLife = mvfxAttributeArray(instance, emitter, mvfx_attributeInverseLife);
    // A unit's death, its first point's (all of its points die together).
    int32_t points = instance->effect->emitters[emitter].unitPoints;
    mvfxDeathHeap heap = {instance->deathScratch, (int32_t)LiveUnits(instance, emitter),
                          (int32_t)UnitCapacity(instance, emitter)};
    for (int32_t u = 0; u < heap.count; ++u)
    {
        int32_t i = u * points;
        int64_t birth = (int64_t)(((uint64_t)birthHigh[i] << 32u) | birthLow[i]);
        heap.ticks[u] = mvfxDeathTick(birth, inverseLife[i]);
    }
    mvfxBuildDeathHeap(&heap);
    int32_t accepted = 0;
    // The host's particles first, at the step's start, where nothing has
    // yet died.
    int64_t start = instance->stepStart;
    for (int32_t h = 0; h < state->hostCount; ++h)
    {
        uint64_t k = state->owed;
        state->owed = mvfxSaturatingAdd(state->owed, 1);
        if (heap.count >= UnitCapacity(instance, emitter))
        {
            state->birthsDropped = mvfxSaturatingAdd(state->birthsDropped, 1);
            continue;
        }
        int64_t death = mvfxDeathTick(start, mvfxInverseLifeOf(instance, emitter, k, start));
        mvfxPushDeath(&heap, death);
        if (death > instance->clock)
        {
            instance->acceptedScratch[accepted++] = QueuedBirth(instance, state, h, k);
        }
    }
    mvfxBirths births;
    mvfxOpenBirths(instance, emitter, &births);
    int64_t tick = 0;
    int64_t count = 0;
    int32_t next = 0;
    while ((count = mvfxNextBirths(&births, instance->clock, &tick)) > 0)
    {
        AcceptEventBirthsBy(instance, emitter, &heap, tick, &next, &accepted);
        (void)mvfxPopDeathsBy(&heap, tick);
        int64_t room = UnitCapacity(instance, emitter) - heap.count;
        int64_t taken = count < room ? count : room;
        for (int64_t i = 0; i < taken; ++i)
        {
            uint64_t k = state->owed + (uint64_t)i;
            int64_t death = mvfxDeathTick(tick, mvfxInverseLifeOf(instance, emitter, k, tick));
            mvfxPushDeath(&heap, death);
            if (death > instance->clock)
            {
                instance->acceptedScratch[accepted] = (mvfxBirth){k, tick, i, count, -1, 0};
                ++accepted;
            }
        }
        state->owed = mvfxSaturatingAdd(state->owed, (uint64_t)count);
        state->birthsDropped = mvfxSaturatingAdd(state->birthsDropped, (uint64_t)(count - taken));
    }
    AcceptEventBirthsBy(instance, emitter, &heap, instance->clock, &next, &accepted);
    // Every accepted birth outlives the step, so it is still in the heap.
    MVFX_ASSERT(accepted <= heap.count);
    mvfxSaveBirths(instance, &births);
    RemoveEnded(instance, emitter);
    mvfxFindNeighbors(instance, emitter);
    mvfxSteerEmitter(instance, emitter);
    RunModulesBeforeMotion(instance, emitter);
    MoveLive(instance, emitter);
    for (int32_t i = 0; i < accepted; ++i)
    {
        const mvfxBirth* birth = &instance->acceptedScratch[i];
        mvfxAppendBirth(instance, emitter, birth,
                        mvfxInverseLifeOf(instance, emitter, mvfxDrawKey(instance, emitter, birth),
                                          birth->tick));
    }
}

void mvfxStepEmitter(mvfxInstance* instance, int32_t emitter)
{
    mvfxEmitterState* state = &instance->emitters[emitter];
    if (state->capacity == 0)
    {
        // Left out at the instance's quality level: the host's spawns are
        // dropped, nothing else happens.
        state->birthsDropped = mvfxSaturatingAdd(state->birthsDropped, (uint64_t)state->hostCount);
        state->hostCount = 0;
        return;
    }
    // No kill or crossing yet: the integrator and the host modules mark
    // them.
    memset(instance->killScratch, 0, (size_t)state->capacity);
    if (instance->effect->emitters[emitter].water.enable)
    {
        memset(instance->crossScratch, 0, (size_t)state->capacity);
    }
    mvfxBeginEvents(instance, emitter);
    mvfxScaleRate(instance, emitter);
    mvfxPlanDistance(instance, emitter);
    mvfxResolveEmitter(instance, emitter);
    mvfxBuildEventBirths(instance, emitter);
    // The particles alive at the step's start move once the ended ones are
    // gone and before the births, which move from their ticks as they are
    // appended; the killed are taken out after all of them.
    if (BirthsFit(instance, emitter))
    {
        RemoveEnded(instance, emitter);
        mvfxFindNeighbors(instance, emitter);
        mvfxSteerEmitter(instance, emitter);
        RunModulesBeforeMotion(instance, emitter);
        MoveLive(instance, emitter);
        BirthsWithRoom(instance, emitter);
    }
    else
    {
        BirthsInTickOrder(instance, emitter);
    }
    mvfxAttachNewUnits(instance, emitter);
    mvfxSolveContacts(instance, emitter);
    mvfxRunHostModules(instance, emitter, mvfx_stageAfterMotion);
    RemoveKilled(instance, emitter);
    StrikeBeam(instance, emitter);
    mvfxPlaceBeam(instance, emitter);
    mvfxFindLinks(instance, emitter);
    mvfxWriteSceneQueries(instance, emitter);
    mvfxMeasureBounds(instance, emitter);
    mvfxEndDistance(instance, emitter);
    instance->emitters[emitter].hostCount = 0;
}
