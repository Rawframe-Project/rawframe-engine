// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A node reached with a weight moves forward by the magnitude of its time
// factor times the update's delta, through its entry (one unweighed, as
// under a state or select not chosen, stays and does not search; a seek
// above clears it even so): a looping one wraps from its end
// to its start (events of each stretch listed, the root's move composed
// across), a clamped one stops at its end. A seek above it clears it.
// Then it searches when it has no entry, its clamped entry reached its
// end, its trigger is set (consumed) or its period passed since the last
// search. The query's bone channels are the continuing frame's features
// as the database keeps them (normalized; 0, their mean, with no entry),
// interpolated to the playhead toward the entry's next frame;
// its trajectory and float channels its parameters, normalized as the
// database's. The continuing frame is scored as at the playhead too, its
// features interpolated the same way, so playing on costs no bone
// difference. At a clamped end the continuing frame is not a candidate
// (Holden's controller searches from none there), so the end exclusion
// keeps it from picking frames it cannot play. A pick other than the
// continuing frame is jumped to, kept in the history, and, when the node
// had an entry, requests inertialization of the nearest node above for
// the node's duration. A query that does not stay finite once normalized
// searches nothing. The bytes stay in the caller's hands after the open:
// a node whose block does not fit, or in a graph without databases, does
// not move; an entry whose clip is past its database's clip run plays
// nothing; a query parameter past the count leaves the continuing frame's
// feature, a tag parameter past it gives the literal, and the history
// keeps at most MANI_MAX_MATCH_HISTORY picks.

#include "graph_match_step.h"

#include "bytes.h"
#include "clip_view.h"
#include "graph_emit.h"
#include "graph_file.h"
#include "graph_instance.h"
#include "graph_lasting.h"
#include "graph_match.h"
#include "match_file.h"
#include "match_move.h"
#include "match_search.h"
#include "match_view.h"
#include "root_motion.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/match.h"
#include "maul-anim/mirror.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static float FloatOf(uint32_t bits)
{
    float value = 0.0f;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static uint32_t BitsOf(float value)
{
    uint32_t bits = 0;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

// The node being moved: its words, block, state and database.
typedef struct Match
{
    maniGraphUpdate* u;
    maniGraphNodeState* s;
    uint32_t* block;
    const maniMotionDatabase* d;
    uint32_t p;
    uint32_t data;
} Match;

static uint32_t Word(const Match* m, uint32_t k)
{
    return maniGraphUpdateWord(m->u, m->data + k);
}

// The database's clip: its slot into *slot, clamped (maniGraphBoundSlot),
// and its clip; the database record as maniGraphBoundDatabase clamps the
// node's slot. NULL for a clip past the record's clip run.
static const maniClip* ClipOf(const Match* m, uint32_t clip, uint32_t* slot)
{
    const maniGraph* g = m->u->graph;
    uint32_t database = maniGraphBoundSlot(Word(m, maniGraphMatchDatabase), g->databaseCount);
    const uint8_t* e = g->databases + (size_t)database * MANI_GRAPH_DATABASE_SIZE;
    uint32_t run = maniLoadU32(e + 24);
    if (run >= g->databaseClipCount || clip >= g->databaseClipCount - run)
    {
        return NULL;
    }
    uint32_t at = maniLoadU32(g->databaseClips + 4 * (size_t)(run + clip));
    *slot = maniGraphBoundSlot(at, g->clipCount);
    return maniGraphBoundClip(m->u->binding, at);
}

// The events of a move from t0 by step through a span, across wraps.
static void Stretches(const Match* m, uint32_t slot, const maniClip* clip, const maniMatchEntry* e,
                      const maniMatchPlace* at)
{
    double t0 = m->s->from;
    if (at->wraps == 0.0)
    {
        maniGraphEmit(m->u, m->p, slot, clip, t0, (double)at->time);
        return;
    }
    maniGraphEmit(m->u, m->p, slot, clip, t0, (double)e->end);
    maniGraphEmitLoops(m->u, m->p, slot, clip, (double)e->start, (double)e->end, at->wraps - 1.0);
    maniGraphEmit(m->u, m->p, slot, clip, (double)e->start, (double)at->time);
}

// The events listed; a mirrored entry's renamed through the map (again
// over the node's own renaming, which the map undoes).
static void Events(const Match* m, uint32_t slot, const maniClip* clip, const maniMatchEntry* e,
                   const maniMatchPlace* at)
{
    maniGraphUpdate* u = m->u;
    uint64_t first = u->count;
    Stretches(m, slot, clip, e, at);
    for (uint64_t i = first;
         (e->flags & maniMatchEntryMirrored) != 0 && i < u->count && i < u->capacity; ++i)
    {
        u->events[i].nameHash =
            maniMirrorMap_MirrorNameHash(u->binding->mirrorMap, u->events[i].nameHash);
    }
}

// The entry playing; false with none, and for one whose start and end no
// longer make a span (the database's bytes changed since the open).
MANI_NODISCARD static bool EntryOf(const Match* m, maniMatchEntry* e)
{
    if (maniMotionDatabase_GetEntry(m->d, m->block[maniGraphMatchEntry], e) != mani_success)
    {
        return false;
    }
    bool loop = (e->flags & maniMatchEntryLoop) != 0;
    return e->start >= 0.0f && e->end < HUGE_VALF &&
           (loop ? e->end > e->start : e->end >= e->start);
}

// Where the playhead stands in the entry's clip, put into *clip; false
// with no entry. A looping entry's clip repeats, so that an event past the
// clip's end goes on from its beginning.
MANI_NODISCARD static bool SpotOf(const Match* m, maniClip* clip, maniGraphSpot* out)
{
    maniMatchEntry e;
    uint32_t slot = 0;
    const maniClip* bound = EntryOf(m, &e) ? ClipOf(m, e.clip, &slot) : NULL;
    if (bound == NULL)
    {
        return false;
    }
    *clip = *bound;
    clip->loop = (e.flags & maniMatchEntryLoop) != 0 ? maniLoopRepeat : maniLoopClamp;
    *out = (maniGraphSpot){clip, slot, (e.flags & maniMatchEntryMirrored) != 0, m->s->time};
    return true;
}

// The events of a clip of which some last on the way through an
// entry; a node that listed none before begins those it stands in.
static void Last(const Match* m, const maniMatchEntry* e, const maniMatchPlace* at)
{
    maniClip clip;
    maniGraphSpot spot;
    if (!SpotOf(m, &clip, &spot) || !maniGraphLasting(&clip))
    {
        return;
    }
    if (m->s->word == 0)
    {
        maniGraphLastingJump(m->u, m->p, NULL, &spot);
    }
    maniGraphLastingTurns(m->u, m->p, &spot, (double)e->end, (double)e->start, at->wraps,
                          (double)at->time);
}

// The playhead moved through its entry; whether a clamped entry reached
// its end.
MANI_NODISCARD static bool Play(const Match* m, double step)
{
    maniGraphNodeState* s = m->s;
    s->from = s->time;
    s->step = 0.0;
    maniMatchEntry e;
    if (!EntryOf(m, &e))
    {
        return false;
    }
    uint32_t slot = 0;
    const maniClip* bound = ClipOf(m, e.clip, &slot);
    if (bound == NULL)
    {
        return false;
    }
    maniClip clip = *bound;
    clip.loop = maniLoopClamp;
    bool loop = (e.flags & maniMatchEntryLoop) != 0;
    maniMatchPlace at =
        maniMatchLocate(&clip, (maniMatchSpan){e.start, e.end, loop}, (float)s->time, step);
    if (s->weight > MANI_GRAPH_EVENT_THRESHOLD)
    {
        s->flags |= MANI_GRAPH_LISTED;
        // One that has events that last lists all of them below.
        if (maniClipValid(&clip) && !maniGraphLasting(&clip))
        {
            Events(m, slot, &clip, &e, &at);
        }
        Last(m, &e, &at);
        s->word = 1;
    }
    if (s->rootWeight > 0.0f)
    {
        // A mirrored entry's move reflected, then the node's.
        maniRootMove move = (e.flags & maniMatchEntryMirrored) != 0
                                ? maniMirrorMap_MirrorRootMotion(m->u->binding->mirrorMap, at.move)
                                : at.move;
        move = maniGraphNodeMove(m->u, m->p, move);
        maniRootMotionSumAdd(&m->u->root, &move, (double)s->rootWeight);
    }
    s->step = step;
    s->time = (double)at.time;
    return !loop && !(at.time < e.end);
}

// The frame of the entry playing: the last whose time is at most the
// playhead (MANI_MATCH_NO_FRAME with no entry); the frame after it (a
// looping entry's first after its last, at the entry's end; a clamped
// entry's last itself) and the playhead's place between their times.
typedef struct Continuing
{
    uint32_t frame;
    uint32_t next;
    float weight;
} Continuing;

static Continuing ContinuingOf(const Match* m)
{
    Continuing c = {MANI_MATCH_NO_FRAME, MANI_MATCH_NO_FRAME, 0.0f};
    maniMatchEntry e;
    if (!EntryOf(m, &e))
    {
        return c;
    }
    float rate = m->d->sampleRate;
    double t = m->s->time;
    double k = floor((t - (double)e.start) * (double)rate);
    uint32_t last = e.frameCount - 1;
    uint32_t n = k <= 0.0 ? 0u : (k >= (double)last ? last : (uint32_t)k);
    // The guess settled by the frames' binary32 times: one step either
    // way at most.
    double from = (double)maniMatchFrameTime(e.start, n, rate);
    double to = n < last ? (double)maniMatchFrameTime(e.start, n + 1, rate) : (double)e.end;
    if (n < last && to <= t)
    {
        n += 1;
        from = to;
        to = n < last ? (double)maniMatchFrameTime(e.start, n + 1, rate) : (double)e.end;
    }
    else if (n > 0 && from > t)
    {
        n -= 1;
        to = from;
        from = (double)maniMatchFrameTime(e.start, n, rate);
    }
    bool loop = (e.flags & maniMatchEntryLoop) != 0;
    c.frame = e.firstFrame + n;
    c.next = n < last ? c.frame + 1 : (loop ? e.firstFrame : c.frame);
    // Within 0 and 1: the frame is the last at or before the playhead and
    // its next the first after it.
    c.weight = (float)(to > from && c.next != c.frame ? (t - from) / (to - from) : 0.0);
    return c;
}

static float LoadF32(const uint8_t* p)
{
    float v = 0.0f;
    memcpy(&v, p, sizeof v);
    return v;
}

// The continuing frame's features interpolated to the playhead
// into here; the query into out: their bone channels, the
// parameters' trajectory and float channels, normalized.
static void Query(const Match* m, Continuing at, float* here, float* out)
{
    const maniMotionDatabase* d = m->d;
    uint32_t n = d->featureCount;
    float next[MANI_MAX_MATCH_FEATURES];
    if (maniMotionDatabase_GetFeatures(d, at.frame, here, d->featureCount, NULL) != mani_success)
    {
        memset(here, 0, (size_t)n * sizeof(float));
    }
    else if (at.weight > 0.0f && maniMotionDatabase_GetFeatures(d, at.next, next, d->featureCount,
                                                                NULL) == mani_success)
    {
        maniGraphMatchBlend(d, here, next, at.weight);
    }
    memcpy(out, here, (size_t)n * sizeof(float));
    uint32_t q = 0;
    for (uint32_t c = 0; c < d->channelCount; ++c)
    {
        maniMatchChannel ch;
        (void)maniMotionDatabase_GetChannel(d, c, &ch);
        uint32_t width = maniMatchChannelWidth(ch.kind);
        bool vector =
            ch.kind == maniMatchTrajectoryPosition || ch.kind == maniMatchTrajectoryFacing;
        for (uint32_t t = 0; t < (vector || ch.kind == maniMatchFloatTrack ? ch.timeCount : 0u);
             ++t, ++q)
        {
            const maniGraphValue* v = maniGraphParameterValue(m->u->graph, m->u->instance->cells,
                                                              Word(m, maniGraphMatchQuery + q));
            for (uint32_t i = 0; i < width && v != NULL; ++i)
            {
                uint32_t j = ch.firstFeature + t * width + i;
                const uint8_t* normalization = maniMatchSection(d, maniMatchNormalization);
                float offset = LoadF32(normalization + 4 * (size_t)j);
                float scale = LoadF32(normalization + 4 * (size_t)(n + j));
                out[j] = (v->f[i] - offset) / scale;
            }
        }
    }
}

// Tags: an int parameter's bits, or the literal (also for a parameter
// past the count).
static uint32_t Tags(const Match* m, uint32_t k)
{
    const maniGraphValue* v =
        maniGraphParameterValue(m->u->graph, m->u->instance->cells, Word(m, k));
    return v == NULL ? Word(m, k + 1) : (uint32_t)v->i;
}

// The pick jumped to and kept; inertialization requested when the node
// had an entry.
static void Jump(const Match* m, uint32_t frame)
{
    uint32_t entry = 0;
    float time = 0.0f;
    (void)maniMotionDatabase_GetFrame(m->d, frame, &entry, &time);
    if (!isfinite(time))
    {
        // An entry's start changed since the open: no place to jump to.
        return;
    }
    bool had = m->block[maniGraphMatchEntry] != MANI_GRAPH_MATCH_NO_ENTRY;
    maniClip clips[2];
    maniGraphSpot spots[2];
    bool left = m->s->word != 0 && SpotOf(m, &clips[0], &spots[0]);
    m->block[maniGraphMatchEntry] = entry;
    m->s->time = (double)time;
    m->s->word = m->s->weight > MANI_GRAPH_EVENT_THRESHOLD ? 1u : 0u;
    bool entered = m->s->word != 0 && SpotOf(m, &clips[1], &spots[1]);
    maniGraphLastingJump(m->u, m->p, left ? &spots[0] : NULL, entered ? &spots[1] : NULL);
    uint32_t history = Word(m, maniGraphMatchHistoryCount);
    history = history < MANI_MAX_MATCH_HISTORY ? history : MANI_MAX_MATCH_HISTORY;
    if (history > 0)
    {
        uint32_t next = m->block[maniGraphMatchNext];
        next = next < history ? next : 0u;
        m->block[maniGraphMatchHistory + next] = frame;
        m->block[maniGraphMatchNext] = next + 1 < history ? next + 1 : 0u;
        uint32_t picks = m->block[maniGraphMatchPicks];
        m->block[maniGraphMatchPicks] = picks < history ? picks + 1 : picks;
    }
    if (had)
    {
        maniGraphRequest(m->u, m->s->inertia,
                         maniGraphUpdateScalar(m->u, m->data + maniGraphMatchDurationScalar));
    }
}

static void Search(const Match* m, bool ended)
{
    float features[MANI_MAX_MATCH_FEATURES];
    float here[MANI_MAX_MATCH_FEATURES];
    Continuing c = ContinuingOf(m);
    uint32_t current = c.frame;
    Query(m, c, here, features);
    maniMatchQuery q = {
        .features = features,
        .current = ended ? MANI_MATCH_NO_FRAME : current,
        .requiredTags = Tags(m, maniGraphMatchRequiredTags),
        .excludedTags = Tags(m, maniGraphMatchExcludedTags),
        .historyCount = m->block[maniGraphMatchPicks] < MANI_MAX_MATCH_HISTORY
                            ? m->block[maniGraphMatchPicks]
                            : MANI_MAX_MATCH_HISTORY,
        .continuingBias = FloatOf(Word(m, maniGraphMatchContinuingBias)),
        .transitionCost = FloatOf(Word(m, maniGraphMatchTransitionCost)),
        .jumpThreshold = FloatOf(Word(m, maniGraphMatchJumpThreshold)),
        .endExclusion = FloatOf(Word(m, maniGraphMatchEndExclusion)),
        .historyTime = FloatOf(Word(m, maniGraphMatchHistoryTime)),
    };
    memcpy(q.history, m->block + maniGraphMatchHistory, sizeof q.history);
    maniMatchResult r;
    if (maniMatchSearchFrom(m->d, &q, true, here, &r) == mani_success &&
        r.frame != MANI_MATCH_NO_FRAME && r.frame != current)
    {
        Jump(m, r.frame);
    }
}

bool maniGraphMatchSpot(const maniGraphUpdate* u, uint32_t p, maniClip* clip, maniGraphSpot* out)
{
    maniGraphNodeState* s = maniGraphUpdateNode(u, p);
    uint32_t data = maniLoadU32(u->graph->nodes + (size_t)p * MANI_GRAPH_NODE_SIZE + 12);
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    const maniMotionDatabase* d = maniGraphBoundDatabase(u->binding, maniGraphUpdateWord(u, data));
    if (s->word == 0 || block == NULL || d == NULL)
    {
        return false;
    }
    Match m = {(maniGraphUpdate*)u, s, block, d, p, data};
    return SpotOf(&m, clip, out);
}

// A node that lists no events this update, or starts over, ends those
// that last.
static void Leave(maniGraphUpdate* u, uint32_t p)
{
    maniClip clip;
    maniGraphSpot spot;
    if (maniGraphMatchSpot(u, p, &clip, &spot))
    {
        maniGraphLastingJump(u, p, &spot, NULL);
    }
    maniGraphUpdateNode(u, p)->word = 0;
}

void maniGraphAdvanceMatch(maniGraphUpdate* u, uint32_t p)
{
    maniGraphNodeState* s = maniGraphUpdateNode(u, p);
    if ((s->flags & MANI_GRAPH_REACHED) == 0 || (s->flags & MANI_GRAPH_SEEKING) != 0 ||
        !(s->weight > MANI_GRAPH_EVENT_THRESHOLD))
    {
        Leave(u, p);
    }
    if ((s->flags & MANI_GRAPH_REACHED) == 0)
    {
        s->from = s->time;
        s->step = 0.0;
        return;
    }
    uint32_t data = maniLoadU32(u->graph->nodes + (size_t)p * MANI_GRAPH_NODE_SIZE + 12);
    uint32_t* block = maniGraphNodeBlock(u->instance, p);
    const maniMotionDatabase* d = maniGraphBoundDatabase(u->binding, maniGraphUpdateWord(u, data));
    if (block == NULL || d == NULL)
    {
        s->from = s->time;
        s->step = 0.0;
        return;
    }
    Match m = {u, s, block, d, p, data};
    if ((s->flags & MANI_GRAPH_SEEKING) != 0)
    {
        maniGraphResetMatch(block);
    }
    if (!(s->weight > 0.0f))
    {
        s->from = s->time;
        s->step = 0.0;
        return;
    }
    double step = fabs(u->delta * (double)s->factor);
    bool ended = Play(&m, step);
    double clock = (double)FloatOf(block[maniGraphMatchClock]) + step;
    bool triggered =
        maniGraphTakeTrigger(u->graph, u->instance->cells, Word(&m, maniGraphMatchTrigger));
    bool due = block[maniGraphMatchEntry] == MANI_GRAPH_MATCH_NO_ENTRY || ended || triggered ||
               clock >= (double)FloatOf(Word(&m, maniGraphMatchPeriod));
    block[maniGraphMatchClock] = BitsOf(due ? 0.0f : maniGraphSeconds(clock));
    if (due)
    {
        Search(&m, ended);
    }
}
