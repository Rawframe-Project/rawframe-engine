// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// An event lasts at a playhead past its start and at most at its end,
// whichever way the clip plays, so what lasts depends on the playhead
// alone and every begin has its end. In a clip that repeats, an event past
// the clip's end lasts on from its beginning; one that ends where the clip
// does is over there, so none of it lasts at the beginning. In a clip
// played once an event ends at the latest where the clip does.
//
// A walk goes from place to place, the times something starts, ends or
// happens at, found in the events' two orders (clip_file.h), and lists
// what is there: begins, then moments, then ends. An event as long as its
// clip, which begins where it ended, ends first. Played backward an event
// begins at its end, and the rest is the mirror. A jump lists the
// difference between two playheads.

#include "graph_lasting.h"

#include "bytes.h"
#include "clip_file.h"
#include "clip_view.h"
#include "graph_file.h"
#include "graph_instance.h"

#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/mirror.h"

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// The most whole turns a walk lists or counts, as moves bound them.
#define MAX_TURNS 4294967296.0

// An event that lasts, placed in its clip: past start, at most at end;
// both in the clip, end before start (or at it) for one that goes on from
// the clip's beginning.
typedef struct Span
{
    double start;
    double end;
    bool wrapped;
} Span;

static float LoadF32(const uint8_t* p)
{
    uint32_t bits = maniLoadU32(p);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

static const uint8_t* Entry(const maniClip* clip, uint32_t i)
{
    return maniClipSection(clip, maniClipTagEvents) + (size_t)i * MANI_CLIP_EVENT_SIZE;
}

MANI_NODISCARD static bool Repeats(const maniClip* clip)
{
    return clip->loop == maniLoopRepeat && clip->duration > 0.0f;
}

// Where an end past the clip's lies: in the next loop, or at the clip's.
static double Wrap(const maniClip* clip, double end)
{
    double d = (double)clip->duration;
    return end > d ? (Repeats(clip) ? end - d : d) : end;
}

// Event i's span; false for one of a moment, and for one that starts where
// a clip that does not repeat ends.
MANI_NODISCARD static bool SpanOf(const maniClip* clip, uint32_t i, Span* out)
{
    const uint8_t* entry = Entry(clip, i);
    float lasts = LoadF32(entry + 24);
    if (!(lasts > 0.0f))
    {
        return false;
    }
    double d = (double)clip->duration;
    double start = (double)LoadF32(entry);
    double end = start + (double)lasts;
    bool late = !(start < d);
    *out = (Span){late ? 0.0 : start, Wrap(clip, end), end > d && !late && Repeats(clip)};
    return !late || Repeats(clip);
}

// The events to look through: none of a view that fails its check.
static uint32_t EventsOf(const maniClip* clip)
{
    return clip->eventCount > 0 && maniClipValid(clip) ? clip->eventCount : 0u;
}

bool maniGraphLasting(const maniClip* clip)
{
    // Those that last come first in the order by ends.
    if (EventsOf(clip) == 0)
    {
        return false;
    }
    uint32_t first = maniLoadU32(Entry(clip, 0) + 28);
    return first < clip->eventCount && LoadF32(Entry(clip, first) + 24) > 0.0f;
}

MANI_NODISCARD static bool Lasts(const maniClip* clip, const Span* e, double at)
{
    if (e->wrapped)
    {
        return at > e->start || at <= e->end;
    }
    return at > e->start && at <= e->end && at < (double)clip->duration;
}

static void List(maniGraphUpdate* u, uint32_t node, const maniGraphSpot* spot, uint32_t i,
                 maniGraphEventKind kind, double time, int32_t direction)
{
    if (u->count < u->capacity)
    {
        maniClipEvent e = maniClip_GetEvent(spot->clip, i);
        maniGraphEvent* out = &u->events[u->count];
        memset(out, 0, sizeof *out);
        out->node = node;
        out->clip = spot->slot;
        out->event = i;
        out->payload = e.payload;
        out->nameHash = maniGraphNodeName(u, node, e.nameHash);
        if (spot->mirrored)
        {
            out->nameHash = maniMirrorMap_MirrorNameHash(u->binding->mirrorMap, out->nameHash);
        }
        out->weight = maniGraphUpdateNode(u, node)->weight;
        out->time = (float)time;
        out->direction = direction;
        out->kind = kind;
    }
    u->count += u->count < UINT32_MAX ? 1u : 0u;
}

// Lists the events that last at a spot and not at another of the same
// clip, or at NULL.
static void Difference(maniGraphUpdate* u, uint32_t node, const maniGraphSpot* spot,
                       const maniGraphSpot* other, maniGraphEventKind kind)
{
    uint32_t count = EventsOf(spot->clip);
    for (uint32_t i = 0; i < count; ++i)
    {
        Span e;
        if (SpanOf(spot->clip, i, &e) && Lasts(spot->clip, &e, spot->at) &&
            !(other != NULL && Lasts(other->clip, &e, other->at)))
        {
            List(u, node, spot, i, kind, spot->at, 0);
        }
    }
}

void maniGraphLastingJump(maniGraphUpdate* u, uint32_t node, const maniGraphSpot* from,
                          const maniGraphSpot* to)
{
    bool same = from != NULL && to != NULL && from->slot == to->slot &&
                from->mirrored == to->mirrored && from->clip->loop == to->clip->loop;
    if (same && from->at == to->at)
    {
        return;
    }
    if (from != NULL)
    {
        Difference(u, node, from, same ? to : NULL, maniGraphEventEnd);
    }
    if (to != NULL)
    {
        Difference(u, node, to, same ? from : NULL, maniGraphEventBegin);
    }
}

void maniGraphLastingNow(maniGraphUpdate* u, uint32_t node, const maniGraphSpot* spot)
{
    Difference(u, node, spot, NULL, maniGraphEventBegin);
}

// The lists of places in a clip: starts and moments by time; those at a
// repeating clip's end, whose spans start at its beginning; ends within
// the clip; ends past it, in the next loop.
typedef enum Order
{
    Starts,
    Late,
    Ends,
    Over,
} Order;

// A walk under way: from low to high or back, now at a place.
typedef struct Walk
{
    maniGraphUpdate* u;
    const maniGraphSpot* spot;
    uint32_t node;
    uint32_t count;
    // The first end past the clip's in the order by ends, and the end of
    // those that last.
    uint32_t over;
    uint32_t lasting;
    bool forward;
    double low;
    double high;
    double at;
} Walk;

// The event at a place of a list; an index past the events (the bytes
// changed since the open) as the first.
static uint32_t EventAt(const Walk* w, Order order, uint32_t k)
{
    if (order == Starts || order == Late)
    {
        return k;
    }
    uint32_t i = maniLoadU32(Entry(w->spot->clip, k) + 28);
    return i < w->count ? i : 0u;
}

static double PlaceAt(const Walk* w, Order order, uint32_t k)
{
    const maniClip* clip = w->spot->clip;
    const uint8_t* entry = Entry(clip, EventAt(w, order, k));
    float time = LoadF32(entry);
    if (order == Starts || order == Late)
    {
        return (double)time;
    }
    double end = maniClipEventEnd(time, LoadF32(entry + 24));
    return order == Over ? Wrap(clip, end) : end;
}

// The first of a list's places from first to end past a time, or at it
// when inclusive.
static uint32_t Find(const Walk* w, Order order, uint32_t first, uint32_t end, double at,
                     bool inclusive)
{
    while (first < end)
    {
        uint32_t middle = first + (end - first) / 2;
        double place = PlaceAt(w, order, middle);
        if (place > at || (inclusive && place == at))
        {
            end = middle;
        }
        else
        {
            first = middle + 1;
        }
    }
    return first;
}

// A list's range of the events' order.
static uint32_t FirstOf(const Walk* w, Order order)
{
    return order == Over ? w->over : 0u;
}

static uint32_t EndOf(const Walk* w, Order order)
{
    return order == Starts ? w->count : (order == Ends ? w->over : w->lasting);
}

// The next place of a list past the walk's, or beyond the clip.
static double NextOf(const Walk* w, Order order)
{
    uint32_t first = FirstOf(w, order);
    uint32_t end = EndOf(w, order);
    uint32_t k = Find(w, order, first, end, w->at, !w->forward);
    if (w->forward)
    {
        double place = k < end ? PlaceAt(w, order, k) : HUGE_VAL;
        return place > w->at ? place : HUGE_VAL;
    }
    double place = k > first ? PlaceAt(w, order, k - 1u) : -HUGE_VAL;
    return place < w->at ? place : -HUGE_VAL;
}

// The next place on the way: the beginning last on the way back, for the
// spans of the late events.
static double Next(const Walk* w)
{
    double next = w->forward ? HUGE_VAL : (w->at > 0.0 ? 0.0 : -HUGE_VAL);
    const Order orders[3] = {Starts, Ends, Over};
    for (uint32_t k = 0; k < 3; ++k)
    {
        double place = NextOf(w, orders[k]);
        bool sooner = w->forward ? place < next : place > next;
        next = sooner ? place : next;
    }
    return next;
}

// Which begins or ends of a place's: all, or those of events as long as
// their clips, or the others.
typedef enum Which
{
    All,
    Whole,
    Rest,
} Which;

// The begins or ends a list has at the walk's place.
static void Tell(const Walk* w, Order order, Which which)
{
    const maniClip* clip = w->spot->clip;
    bool ends = order == Ends || order == Over;
    // An end where the clip ends is passed as the playhead reaches it.
    if (!(w->at < w->high || (ends && w->at >= (double)clip->duration)) ||
        (order == Late && w->at != 0.0))
    {
        return;
    }
    Order places = order == Late ? Starts : order;
    double at = order == Late ? (double)clip->duration : w->at;
    uint32_t last = EndOf(w, places);
    uint32_t first = Find(w, places, FirstOf(w, places), last, at, true);
    last = Find(w, places, first, last, at, false);
    for (uint32_t k = first; k < last; ++k)
    {
        uint32_t i = EventAt(w, order, w->forward ? k : first + (last - 1u - k));
        Span e;
        if (!SpanOf(clip, i, &e) || (ends ? e.end : e.start) != w->at)
        {
            continue;
        }
        bool whole = e.wrapped && e.start == e.end;
        if (which == All || (which == Whole) == whole)
        {
            List(w->u, w->node, w->spot, i,
                 ends != w->forward ? maniGraphEventBegin : maniGraphEventEnd, w->at,
                 w->forward ? 1 : -1);
        }
    }
}

// The moments at the walk's place: forward those before its end, backward
// those past it, as maniClip_GetEventRange has them.
static void Moments(const Walk* w)
{
    if (w->forward ? !(w->at < w->high) : !(w->at > w->low))
    {
        return;
    }
    uint32_t first = Find(w, Starts, 0, w->count, w->at, true);
    uint32_t last = Find(w, Starts, first, w->count, w->at, false);
    for (uint32_t k = first; k < last; ++k)
    {
        uint32_t i = w->forward ? k : first + (last - 1u - k);
        if (!(LoadF32(Entry(w->spot->clip, i) + 24) > 0.0f))
        {
            List(w->u, w->node, w->spot, i, maniGraphEventPassed, w->at, w->forward ? 1 : -1);
        }
    }
}

// The first in the order by ends whose end is past a time.
static uint32_t PastEnd(const Walk* w, double at)
{
    return Find(w, Ends, 0, w->count, at, false);
}

void maniGraphLastingWalk(maniGraphUpdate* u, uint32_t node, maniGraphSpot* spot, double to)
{
    double from = spot->at;
    uint32_t count = from != to ? EventsOf(spot->clip) : 0u;
    if (count > 0)
    {
        bool forward = from < to;
        Walk w = {.u = u,
                  .spot = spot,
                  .node = node,
                  .count = count,
                  .forward = forward,
                  .low = forward ? from : to,
                  .high = forward ? to : from,
                  .at = from};
        w.over = PastEnd(&w, (double)spot->clip->duration);
        w.lasting = PastEnd(&w, DBL_MAX);
        const Order closing[2] = {forward ? Ends : Late, forward ? Over : Starts};
        const Order opening[2] = {forward ? Late : Ends, forward ? Starts : Over};
        for (; w.low <= w.at && w.at <= w.high; w.at = Next(&w))
        {
            Tell(&w, closing[1], Whole);
            Tell(&w, opening[0], All);
            Tell(&w, opening[1], All);
            Moments(&w);
            Tell(&w, closing[0], Rest);
            Tell(&w, closing[1], Rest);
        }
    }
    spot->at = to;
}

// The jump from the end of a span back to its other end, and the walk
// from there.
static void Turn(maniGraphUpdate* u, uint32_t node, maniGraphSpot* spot, double back, double to)
{
    maniGraphSpot there = *spot;
    there.at = back;
    // Round the whole clip nothing is left out: what goes on goes on.
    double d = (double)spot->clip->duration;
    if (!((spot->at == d && back == 0.0) || (spot->at == 0.0 && back == d)))
    {
        maniGraphLastingJump(u, node, spot, &there);
    }
    *spot = there;
    maniGraphLastingWalk(u, node, spot, to);
}

void maniGraphLastingTurns(maniGraphUpdate* u, uint32_t node, maniGraphSpot* spot, double end,
                           double back, double turns, double to)
{
    if (!(turns >= 1.0) || EventsOf(spot->clip) == 0)
    {
        maniGraphLastingWalk(u, node, spot, to);
        return;
    }
    maniGraphLastingWalk(u, node, spot, end);
    uint64_t whole = (uint64_t)(turns < MAX_TURNS ? turns : MAX_TURNS) - 1u;
    for (uint64_t k = 0; k < whole; ++k)
    {
        uint64_t before = u->count;
        Turn(u, node, spot, back, end);
        uint64_t each = u->count - before;
        if (u->count >= u->capacity || each == 0)
        {
            // Every turn lists the same: the rest are counted.
            uint64_t rest = whole - k - 1u;
            uint64_t room = UINT32_MAX - u->count;
            u->count = each > 0 && rest > room / each ? UINT32_MAX : u->count + rest * each;
            break;
        }
    }
    Turn(u, node, spot, back, to);
}
