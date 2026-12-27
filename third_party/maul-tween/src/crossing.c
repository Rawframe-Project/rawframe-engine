// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Crossings. A level's path: its iterations from the
// first its rate reaches to the last, each from its start to its end;
// iteration j at progress q has the child time ChildAt(j, q). Iterations
// are offsets from the first, floor(iterationStart): a position is that
// start's fraction plus the scaled time over the duration, never added to
// the index, so its rounding is the time's and every index is exact up to
// 2^53 offsets, however large the start. A local time
// reaches part of the path: none, all, or every iteration before k and
// iteration k up to q, q itself in or out. Where two positions share a
// local time (an iteration's end and the next one's start with no repeat
// delay between) both are reached together. The count below a local time
// is constants for the whole iterations reached plus the iteration
// reached partly, whose moving end is counted at the level below: one
// walk down the chain.

#include "crossing.h"

#include "fpenv.h"
#include "invariant.h"
#include "timing_internal.h"
#include "work.h"

#include "maul-tween/easing.h"

#include <math.h>
#include <string.h>

// What a local time reaches of a level's path.
typedef enum ReachKind
{
    s_none,
    s_all,
    s_part,
} ReachKind;

typedef struct Reach
{
    ReachKind kind;
    bool inclusive;
    double iteration;
    double progress;
} Reach;

// A path's shape: its first iteration, its last as an offset from it, the
// traversal's direction, and whether it is a single point or runs forever
// on one iteration.
typedef struct Shape
{
    double active;
    double first;
    double firstProgress;
    double last;
    double lastProgress;
    bool forwardRate;
    bool point;
    bool unbounded;
} Shape;

// The sum of two doubles and its rounding error (TwoSum, exact without
// contraction): a + b is the sum plus the error exactly. No error where
// the sum is infinite.
static double SumOf(double a, double b, double* errorOut)
{
    double sum = a + b;
    double bPart = sum - a;
    double aPart = sum - bPart;
    *errorOut = isfinite(sum) ? (a - aPart) + (b - bPart) : 0.0;
    return sum;
}

// The count of a double: exact.
static mtwnCount CountOf(double x)
{
    return (mtwnCount){x, 0.0};
}

// A count from a double and a smaller one: their sum, rounded, and what
// the rounding left out.
static mtwnCount Normal(double hi, double lo)
{
    double error = 0.0;
    double sum = SumOf(hi, lo, &error);
    return (mtwnCount){sum, error};
}

// The sum of two counts. Below 2^100 each low part is an integer below
// 2^47, and so are their sum and the high parts' rounding error with it,
// so the sum is exact.
MTWN_NOINLINE static mtwnCount PlusWide(mtwnCount a, mtwnCount b)
{
    double error = 0.0;
    double sum = SumOf(a.hi, b.hi, &error);
    return isfinite(sum) ? Normal(sum, error + (a.lo + b.lo)) : CountOf(sum);
}

// The same, for most counts at once: two integers of no low part whose sum
// rounds below 2^53 sum exactly, as the exact sum is below it too.
static mtwnCount Plus(mtwnCount a, mtwnCount b)
{
    double sum = a.hi + b.hi;
    bool small = a.lo == 0.0 && b.lo == 0.0 && fabs(sum) < 0x1p53;
    return small ? CountOf(sum) : PlusWide(a, b);
}

// A double's halves of 26 bits or fewer each: Veltkamp's split at
// 2^27 + 1, exact without contraction below 2^995.
static void Halves(double a, double* hiOut, double* loOut)
{
    double c = 134217729.0 * a;
    double hi = c - (c - a);
    *hiOut = hi;
    *loOut = a - hi;
}

// A count times a whole number of iterations: the high part's product and
// its rounding error, exact by Dekker's product, with the low part's,
// exact below 2^100 as the sum's parts are. Far past the counts kept exact,
// where the halves would overflow, the product alone.
MTWN_NOINLINE static mtwnCount TimesCount(mtwnCount x, double n)
{
    double product = x.hi * n;
    if (!isfinite(product) || fabs(x.hi) > 0x1p995 || fabs(n) > 0x1p995)
    {
        return CountOf(product);
    }
    double xh = 0.0;
    double xl = 0.0;
    double nh = 0.0;
    double nl = 0.0;
    Halves(x.hi, &xh, &xl);
    Halves(n, &nh, &nl);
    double error = (((xh * nh - product) + xh * nl) + xl * nh) + xl * nl;
    return Normal(product, error + x.lo * n);
}

static Shape ShapeOf(const mtwnTiming* timing, double active)
{
    Shape shape = {0};
    double d = timing->duration;
    double n = timing->iterations;
    double s = timing->iterationStart;
    shape.active = active;
    shape.forwardRate = timing->playbackRate > 0.0;
    shape.point = d == 0.0 || n == 0.0;
    shape.unbounded = isinf(d) && !shape.point;
    shape.first = floor(s);
    shape.firstProgress = s - shape.first;
    if (isinf(n) || isinf(s + n))
    {
        // Endless, or ending past the doubles, where the timing model holds
        // the node at the end of its infinite iteration.
        shape.last = HUGE_VAL;
        shape.lastProgress = 1.0;
    }
    else
    {
        // The end from the fraction, as the timing model counts the repeat
        // delays its active duration holds: never rounded at the
        // magnitude of the start.
        double end = shape.firstProgress + n;
        shape.last = ceil(end) - 1.0;
        shape.lastProgress = end - shape.last;
    }
    MTWN_ASSERT((shape.last > 0.0) == mtwnStartsAfterFirst(timing));
    return shape;
}

static double ActiveOf(const mtwnTiming* timing)
{
    mtwnTimingResult result;
    mtwnComputeTimingWork(timing, 0.0, false, &result);
    return result.activeDuration;
}

// A child time on an iteration running forwards or not, at a progress.
static double ChildAt(const mtwnTiming* timing, bool forwards, double q)
{
    double eased = 0.0;
    if (!forwards && timing->alternateEasing == mtwn_alternateRepeatsShape)
    {
        eased = 1.0 - mtwnSampleTimelineEasingWork(&timing->easing, q, false, NULL);
    }
    else
    {
        eased = mtwnSampleTimelineEasingWork(&timing->easing, forwards ? q : 1.0 - q, false, NULL);
    }
    return eased * timing->duration;
}

// Whether an iteration, a finite offset from the first, is odd: the
// first's parity and the offset's, each exact (halving is, and every
// double past 2^53 is even).
MTWN_NODISCARD static bool Odd(const Shape* shape, double k)
{
    return (floor(shape->first * 0.5) * 2.0 != shape->first) != (floor(k * 0.5) * 2.0 != k);
}

// Whether an iteration, an offset from the first, runs forwards; an
// infinite one as the timing model takes it.
MTWN_NODISCARD static bool Forwards(const mtwnTiming* timing, const Shape* shape, double k)
{
    double parity = isinf(k) ? k : (Odd(shape, k) ? 1.0 : 0.0);
    return mtwnIterationForwards(timing->direction, parity);
}

// The progress an iteration's traversal starts and ends at.
static double StartProgress(const Shape* shape, double j)
{
    if (shape->forwardRate)
    {
        return j == 0.0 ? shape->firstProgress : 0.0;
    }
    return j == shape->last ? shape->lastProgress : 1.0;
}

static double EndProgress(const Shape* shape, double j)
{
    if (shape->forwardRate)
    {
        return j == shape->last ? shape->lastProgress : 1.0;
    }
    return j == 0.0 ? shape->firstProgress : 0.0;
}

static Reach Part(double j, double q, bool inclusive)
{
    return (Reach){s_part, inclusive, j, q};
}

// The position a scaled time is at: its iteration and progress, and
// whether it lies in a repeat delay (at the iteration's end).
static Reach Position(const mtwnTiming* timing, const Shape* shape, double scaled, bool* inDelay)
{
    double d = timing->duration;
    double f = shape->firstProgress;
    double j = 0.0;
    double q = 0.0;
    *inDelay = false;
    if (!mtwnHasRepeatDelay(timing))
    {
        // The offset is the exact floor of the fraction and the quotient's
        // sum, whose rounding cannot carry it onto the next integer.
        double error = 0.0;
        double overall = SumOf(scaled / d, f, &error);
        j = floor(overall);
        j -= overall == j && error < 0.0 ? 1.0 : 0.0;
        q = (overall - j) + error;
    }
    else
    {
        double cycle = d + timing->repeatDelay;
        double within = 0.0;
        j = mtwnCycleOf(scaled, f, d, cycle, &within);
        // As the timing model forms them from the fraction: a time below
        // 0 within j is in the delay before j, and a progress rounded to
        // the end has reached the delay.
        if (within < 0.0)
        {
            j -= 1.0;
            within += cycle;
        }
        double overall = within < d ? j + within / d : j + 1.0;
        *inDelay = within >= d || overall - j >= 1.0;
        q = *inDelay ? 1.0 : overall - j;
        if (*inDelay && within <= d && shape->forwardRate)
        {
            // At the delay's start, going forwards: the end is reached
            // now.
            *inDelay = false;
        }
    }
    // Past the doubles, where only an endless node's iteration goes (the
    // first iteration and the offset passing them), the timing model holds
    // it at the start's fraction, 1 for none: the end of its infinite
    // iteration, where q would be infinity less infinity.
    j = isinf(shape->first + j) ? HUGE_VAL : j;
    if (isinf(j))
    {
        q = f > 0.0 ? f : 1.0;
        *inDelay = false;
    }
    // Rounding at the ends stays on the path.
    if (j < 0.0 || (j == 0.0 && q < f))
    {
        j = 0.0;
        q = f;
    }
    if (j > shape->last || (j == shape->last && q > shape->lastProgress))
    {
        j = shape->last;
        q = shape->lastProgress;
        *inDelay = false;
    }
    return Part(j, q, true);
}

// What a local time reaches at an iteration's start: going forwards the
// previous end shares the time without a delay; going backwards it is
// reached as the start is left, whatever lies between. Past 2^53 an index
// less 1 is no double, and the end before a start cannot be told from it,
// as the timing model cannot: the start is what is reached.
static Reach AtStart(const mtwnTiming* timing, const Shape* shape, double j, bool strict)
{
    if (j > 0x1p53)
    {
        return Part(j, 0.0, !strict);
    }
    if (shape->forwardRate)
    {
        if (!strict)
        {
            return Part(j, 0.0, true);
        }
        return mtwnHasRepeatDelay(timing) ? Part(j, 0.0, false) : Part(j - 1.0, 1.0, false);
    }
    return strict ? Part(j, 0.0, false) : Part(j - 1.0, 1.0, true);
}

// What a local time reaches of a level's path with finite iterations of
// positive duration; strict leaves out positions at the time itself.
static Reach Locate(const mtwnTiming* timing, const Shape* shape, double local, bool strict)
{
    double a = local - timing->delay;
    if (a < 0.0 || (a == 0.0 && strict))
    {
        return (Reach){s_none, false, 0.0, 0.0};
    }
    double startJ = shape->forwardRate ? 0.0 : shape->last;
    if (a == 0.0)
    {
        return Part(startJ, StartProgress(shape, startJ), true);
    }
    if (a > shape->active)
    {
        return (Reach){s_all, true, 0.0, 0.0};
    }
    if (a == shape->active)
    {
        double endJ = shape->forwardRate ? shape->last : 0.0;
        return strict ? Part(endJ, EndProgress(shape, endJ), false)
                      : (Reach){s_all, true, 0.0, 0.0};
    }
    double rate = fabs(timing->playbackRate);
    double scaled = shape->forwardRate ? a * rate : (shape->active - a) * rate;
    bool inDelay = false;
    Reach at = Position(timing, shape, scaled, &inDelay);
    double j = at.iteration;
    if (inDelay)
    {
        // Going forwards the iteration's end was reached at the delay's
        // start; backwards the next start's time is its time too.
        return Part(j, 1.0, true);
    }
    if (at.progress == 0.0 && j > 0.0)
    {
        return AtStart(timing, shape, j, strict);
    }
    return Part(j, at.progress, !strict);
}

// Adds a pair, swapped or not.
static void Add(mtwnCounts* sum, bool swap, mtwnCounts pair)
{
    sum->same = Plus(sum->same, swap ? pair.opposite : pair.same);
    sum->opposite = Plus(sum->opposite, swap ? pair.same : pair.opposite);
}

// A pair times a count of iterations; none for none either way, so a
// constant left unwalked (0) or endless (a count may be infinite) never
// meets 0 * c. Kept out of line, as Less is: each is called in several
// places.
static mtwnCount Times(mtwnCount x, double times)
{
    if (x.hi == 0.0 || times == 0.0)
    {
        return CountOf(0.0);
    }
    // Two integers whose product rounds below 2^53: exact, as a sum is.
    double product = x.hi * times;
    return x.lo == 0.0 && fabs(product) < 0x1p53 ? CountOf(product) : TimesCount(x, times);
}

MTWN_NOINLINE static mtwnCounts Scaled(mtwnCounts pair, double times)
{
    return (mtwnCounts){Times(pair.same, times), Times(pair.opposite, times)};
}

// What a later reach adds to an earlier one, each way. Where both are
// infinite, the node is past the doubles at both times, held at the end
// of its infinite iteration as the timing model holds it: nothing lies
// between, where the difference would be infinity less infinity.
static mtwnCount Minus(mtwnCount later, mtwnCount earlier)
{
    bool same = later.hi == earlier.hi && later.lo == earlier.lo;
    return same ? CountOf(0.0) : Plus(later, (mtwnCount){-earlier.hi, -earlier.lo});
}

MTWN_NOINLINE static mtwnCounts Less(mtwnCounts later, mtwnCounts earlier)
{
    return (mtwnCounts){Minus(later.same, earlier.same), Minus(later.opposite, earlier.opposite)};
}

// The iterations strictly between two that run forwards, and those that
// run backwards, from the indices' difference d, exact below 2^53: d - 1,
// the even ones by the lower's parity. Up to an endless node's last, past
// the doubles, infinitely many of each parity.
static void Between(const mtwnTiming* timing, const Shape* shape, double a, double b,
                    double* forwardsOut, double* backwardsOut)
{
    double lo = a < b ? a : b;
    double hi = a < b ? b : a;
    double d = hi > lo ? hi - lo : 1.0;
    double all = d - 1.0;
    // From an even index the first between is odd: halving is exact.
    bool fromEven = isinf(lo) || !Odd(shape, lo);
    double even = isinf(d) ? d : floor((fromEven ? all : d) * 0.5);
    double odd = isinf(d) ? d : all - even;
    switch (timing->direction)
    {
    case mtwn_directionNormal:
        *forwardsOut = all;
        *backwardsOut = 0.0;
        break;
    case mtwn_directionReverse:
        *forwardsOut = 0.0;
        *backwardsOut = all;
        break;
    case mtwn_directionAlternate:
        *forwardsOut = even;
        *backwardsOut = odd;
        break;
    default:
        *forwardsOut = odd;
        *backwardsOut = even;
        break;
    }
}

// The iteration starts of a node a local time has reached.
static double IterationsReached(const mtwnLeaf* leaf, double local, bool strict)
{
    const mtwnTiming* timing = &leaf->timing;
    Shape shape = ShapeOf(timing, leaf->activeKnown ? leaf->activeDuration : ActiveOf(timing));
    if (shape.point || shape.unbounded)
    {
        return 0.0;
    }
    Reach reach = Locate(timing, &shape, local, strict);
    if (reach.kind == s_none)
    {
        return 0.0;
    }
    if (reach.kind == s_all)
    {
        return shape.last;
    }
    double k = reach.iteration;
    bool start = reach.progress == 0.0 && k > 0.0;
    if (shape.forwardRate)
    {
        return k > 0.0 ? k - (start && !reach.inclusive ? 1.0 : 0.0) : 0.0;
    }
    // Backwards a start reached is always followed by the end before it.
    return shape.last - k;
}

static mtwnCounts LeafBelow(const mtwnLeaf* leaf, double y, bool strict)
{
    if (leaf->kind == mtwn_leafIterations)
    {
        return (mtwnCounts){CountOf(IterationsReached(leaf, y - leaf->at, strict)), CountOf(0.0)};
    }
    bool reached = strict ? leaf->at < y : leaf->at <= y;
    return (mtwnCounts){CountOf(reached ? 1.0 : 0.0), CountOf(0.0)};
}

static double NextStart(const mtwnLevel* levels, uint32_t count, uint32_t i)
{
    return i + 1 < count ? levels[i + 1].start : 0.0;
}

// The whole reach of a prepared level, relative to its local time.
static mtwnCounts All(const mtwnLevel* level, const Shape* shape)
{
    mtwnCounts sum = level->cover[0];
    double firstJ = shape->forwardRate ? 0.0 : shape->last;
    double lastJ = shape->forwardRate ? shape->last : 0.0;
    if (firstJ != lastJ)
    {
        double forwards = 0.0;
        double backwards = 0.0;
        Between(&level->timing, shape, firstJ, lastJ, &forwards, &backwards);
        Add(&sum, false, Scaled(level->cover[1], forwards));
        Add(&sum, false, Scaled(level->cover[2], backwards));
        Add(&sum, false, level->cover[3]);
    }
    return sum;
}

// The whole iterations a reach of iteration k covers before k.
static mtwnCounts Prefix(const mtwnLevel* level, const Shape* shape, double k)
{
    mtwnCounts sum = {0};
    double firstJ = shape->forwardRate ? 0.0 : shape->last;
    if (k == firstJ)
    {
        return sum;
    }
    sum = level->cover[0];
    double forwards = 0.0;
    double backwards = 0.0;
    Between(&level->timing, shape, firstJ, k, &forwards, &backwards);
    Add(&sum, false, Scaled(level->cover[1], forwards));
    Add(&sum, false, Scaled(level->cover[2], backwards));
    return sum;
}

// Where a level's reach leaves its moving part to the level below: the
// iteration reached partly, the child times it runs between and ends at,
// whether it runs down the local time, whether its end is in, and the
// constants kept for its start and its end.
typedef struct Partial
{
    double iteration;
    double from;
    double to;
    double end;
    bool down;
    bool inclusive;
    uint32_t start;
    uint32_t finish;
} Partial;

// A prepared level's shape, as its preparation kept it.
static Shape LevelShape(const mtwnLevel* level)
{
    Shape shape = {level->activeDuration, level->firstIteration, level->firstProgress,
                   level->lastOffset,     level->lastProgress,   level->forwardRate,
                   level->point,          level->unbounded};
    return shape;
}

// The level's own count at a local time into sum: whole, or the whole
// iterations before the one reached partly, which partial then holds.
MTWN_NODISCARD static bool Reaching(const mtwnLevel* level, double x, bool strict, mtwnCounts* sum,
                                    Partial* partial)
{
    const mtwnTiming* timing = &level->timing;
    Shape shape = LevelShape(level);
    double a = x - timing->delay;
    if (a < 0.0 || (a == 0.0 && strict))
    {
        return false;
    }
    if (shape.point)
    {
        *sum = level->pointBelow;
        return false;
    }
    if (shape.unbounded)
    {
        // One forward iteration from 0, at the rate; reversed, at infinity.
        *partial = (Partial){0.0, 0.0, a * timing->playbackRate, HUGE_VAL, false, !strict, 1, 0};
        return Forwards(timing, &shape, 0.0);
    }
    Reach reach = Locate(timing, &shape, x, strict);
    if (reach.kind == s_all)
    {
        *sum = All(level, &shape);
        return false;
    }
    double k = reach.iteration;
    *sum = Prefix(level, &shape, k);
    bool forwards = Forwards(timing, &shape, k);
    partial->iteration = k;
    partial->from = ChildAt(timing, forwards, StartProgress(&shape, k));
    partial->to = ChildAt(timing, forwards, reach.progress);
    partial->end = ChildAt(timing, forwards, EndProgress(&shape, k));
    partial->down = shape.forwardRate != forwards;
    partial->inclusive = reach.inclusive;
    double firstJ = shape.forwardRate ? 0.0 : shape.last;
    double lastJ = shape.forwardRate ? shape.last : 0.0;
    partial->start = k == firstJ ? 0u : (forwards ? 1u : 2u);
    partial->finish = k == lastJ ? 2u : (forwards ? 0u : 1u);
    return true;
}

static mtwnCounts Below(const mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf, uint32_t i,
                        double x, bool strict);
static mtwnCounts Gained(const mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf, uint32_t i,
                         double xa, bool sa, double xb, bool sb, bool split);

// What the level below reaches of a partly reached iteration, from its
// start to the reach's child time, swapped where the iteration runs down:
// counted between the two (walk), or as the reach there less the constant
// kept for the start. It, ToEnd, BelowAt and the count are kept out of
// line, each called from several places.
MTWN_NOINLINE static mtwnCounts FromStart(const mtwnLevel* levels, uint32_t count,
                                          const mtwnLeaf* leaf, uint32_t i, const Partial* partial,
                                          bool walk, bool split)
{
    double next = NextStart(levels, count, i);
    double at = partial->to - next;
    double from = partial->from - next;
    const mtwnCounts* start = levels[i].startBelow[partial->start];
    mtwnCounts part = {0};
    if (partial->from <= partial->to)
    {
        // Points in [from, to] or [from, to).
        part = walk ? Gained(levels, count, leaf, i + 1, from, true, at, !partial->inclusive, split)
                    : Less(Below(levels, count, leaf, i + 1, at, !partial->inclusive), start[1]);
    }
    else
    {
        // Points in [to, from] or (to, from].
        part = walk ? Gained(levels, count, leaf, i + 1, at, partial->inclusive, from, false, split)
                    : Less(start[0], Below(levels, count, leaf, i + 1, at, partial->inclusive));
    }
    mtwnCounts sum = {0};
    Add(&sum, partial->down, part);
    return sum;
}

// What the level below reaches of a partly reached iteration beyond the
// reach, to the iteration's end, as FromStart: with it, the iteration's
// coverage.
MTWN_NOINLINE static mtwnCounts ToEnd(const mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf,
                                      uint32_t i, const Partial* partial, bool walk, bool split)
{
    double next = NextStart(levels, count, i);
    double at = partial->to - next;
    double to = partial->end - next;
    const mtwnCounts* end = levels[i].endBelow[partial->finish];
    mtwnCounts part = {0};
    // Which way the iteration runs: at its start the reach's child time is
    // its start's, whichever way.
    if (partial->from <= partial->end)
    {
        // Points in (to, end] or [to, end].
        part = walk ? Gained(levels, count, leaf, i + 1, at, !partial->inclusive, to, false, split)
                    : Less(end[0], Below(levels, count, leaf, i + 1, at, !partial->inclusive));
    }
    else
    {
        // Points in [end, to) or [end, to].
        part = walk ? Gained(levels, count, leaf, i + 1, to, true, at, partial->inclusive, split)
                    : Less(Below(levels, count, leaf, i + 1, at, partial->inclusive), end[1]);
    }
    mtwnCounts sum = {0};
    Add(&sum, partial->down, part);
    return sum;
}

// What a local time of level i (or the leaf, at the bottom) reaches: one
// walk down the chain, at most MTWN_MAX_CLIP_DEPTH + 2 levels deep.
static mtwnCounts Below(const mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf, uint32_t i,
                        double x, bool strict)
{
    if (i == count)
    {
        return LeafBelow(leaf, x, strict);
    }
    mtwnCounts sum = {0};
    Partial partial;
    if (Reaching(&levels[i], x, strict, &sum, &partial))
    {
        Add(&sum, false, FromStart(levels, count, leaf, i, &partial, false, false));
    }
    return sum;
}

// The coverage of the whole iterations strictly between two.
static mtwnCounts Among(const mtwnLevel* level, double a, double b)
{
    double forwards = 0.0;
    double backwards = 0.0;
    Shape shape = LevelShape(level);
    Between(&level->timing, &shape, a, b, &forwards, &backwards);
    mtwnCounts sum = Scaled(level->cover[1], forwards);
    Add(&sum, false, Scaled(level->cover[2], backwards));
    return sum;
}

// The crossings at points a local time xb of level i (or the leaf, at the
// bottom) reaches beyond those an earlier xa reaches, each strictly or not:
// a walk down the chain with both, at most MTWN_MAX_CLIP_DEPTH + 2 levels
// deep. Where both lie in one iteration, what came before it is the same
// and the level below counts between their child times. Where they part
// in two iterations, a's from a on, the whole ones between and b's up to
// b: each end's part is walked on below with its iteration's start or
// end. What either end reaches from the level's start is not added up, so
// a difference far smaller than that stays exact; where both reaches are
// past the doubles (Less), the node is held and nothing lies between. A
// walk that split so once (split) takes a second split's parts as the
// reaches there less the constants kept for the iterations' starts and
// ends, so a count costs two walks and four reaches at most, not a walk
// that doubles at every level.
static mtwnCounts Gained(const mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf, uint32_t i,
                         double xa, bool sa, double xb, bool sb, bool split)
{
    if (i == count)
    {
        return Less(LeafBelow(leaf, xb, sb), LeafBelow(leaf, xa, sa));
    }
    const mtwnLevel* level = &levels[i];
    mtwnCounts a = {0};
    mtwnCounts b = {0};
    Partial pa;
    Partial pb;
    bool partA = Reaching(level, xa, sa, &a, &pa);
    bool partB = Reaching(level, xb, sb, &b, &pb);
    if (partB && !partA)
    {
        // Nothing reached at a.
        Add(&b, false, FromStart(levels, count, leaf, i, &pb, true, split));
        return b;
    }
    if (!partA || (!partB && !isfinite(pa.iteration)))
    {
        // Each whole, none or a point's; or a held past the doubles.
        if (partA)
        {
            Add(&a, false, FromStart(levels, count, leaf, i, &pa, true, split));
        }
        return Less(b, a);
    }
    bool up = pa.from <= pa.to;
    if (partB && pa.iteration == pb.iteration && up == (pb.from <= pb.to))
    {
        double next = NextStart(levels, count, i);
        mtwnCounts part = up ? Gained(levels, count, leaf, i + 1, pa.to - next, !pa.inclusive,
                                      pb.to - next, !pb.inclusive, split)
                             : Gained(levels, count, leaf, i + 1, pb.to - next, pb.inclusive,
                                      pa.to - next, pa.inclusive, split);
        mtwnCounts sum = {0};
        Add(&sum, pa.down, part);
        return sum;
    }
    if (partB && pa.iteration == pb.iteration)
    {
        return Less(FromStart(levels, count, leaf, i, &pb, !split, true),
                    FromStart(levels, count, leaf, i, &pa, !split, true));
    }
    Shape shape = LevelShape(level);
    double lastJ = shape.forwardRate ? shape.last : 0.0;
    if (!partB)
    {
        // b whole: a's iteration from a on, and every one after it.
        mtwnCounts sum = ToEnd(levels, count, leaf, i, &pa, true, split);
        if (pa.iteration != lastJ)
        {
            Add(&sum, false, Among(level, pa.iteration, lastJ));
            Add(&sum, false, level->cover[3]);
        }
        return sum;
    }
    mtwnCounts sum = ToEnd(levels, count, leaf, i, &pa, !split, true);
    Add(&sum, false, Among(level, pa.iteration, pb.iteration));
    Add(&sum, false, FromStart(levels, count, leaf, i, &pb, !split, true));
    return sum;
}

// The points of one traversal of an iteration, from a progress to
// another, relative to the level's local time.
static mtwnCounts Cover(const mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf, uint32_t i,
                        bool forwards, double from, double to)
{
    const mtwnLevel* level = &levels[i];
    double next = NextStart(levels, count, i);
    double childFrom = ChildAt(&level->timing, forwards, from);
    double childTo = ChildAt(&level->timing, forwards, to);
    double lo = childFrom < childTo ? childFrom : childTo;
    double hi = childFrom < childTo ? childTo : childFrom;
    mtwnCounts later = Below(levels, count, leaf, i + 1, hi - next, false);
    mtwnCounts sum = Less(later, Below(levels, count, leaf, i + 1, lo - next, true));
    bool down = (level->timing.playbackRate > 0.0 ? 1 : -1) * (forwards ? 1 : -1) < 0;
    return down ? (mtwnCounts){sum.opposite, sum.same} : sum;
}

MTWN_NODISCARD static bool SameBits(double a, double b)
{
    uint64_t x = 0;
    uint64_t y = 0;
    memcpy(&x, &a, sizeof x);
    memcpy(&y, &b, sizeof y);
    return x == y;
}

// Below at child times, closed and strict, each worked out once: one of
// the same child time as one before is the same bits, so it is copied.
MTWN_NOINLINE static void BelowAt(mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf,
                                  uint32_t i, const double* times, const bool* runs,
                                  mtwnCounts (*out)[2])
{
    double next = NextStart(levels, count, i);
    for (int k = 0; k < 3; ++k)
    {
        int same = -1;
        for (int m = 0; m < k; ++m)
        {
            same = runs[m] && SameBits(times[m], times[k]) ? m : same;
        }
        for (int strict = 0; strict < 2 && runs[k]; ++strict)
        {
            out[k][strict] = same >= 0
                                 ? out[same][strict]
                                 : Below(levels, count, leaf, i + 1, times[k] - next, strict != 0);
        }
    }
}

// The constants of a level of iterations of positive, finite duration:
// below at its iteration starts and ends, and its iterations' coverage.
static void PrepareIterations(mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf, uint32_t i,
                              const Shape* shape)
{
    mtwnLevel* level = &levels[i];
    const mtwnTiming* timing = &level->timing;
    double firstJ = shape->forwardRate ? 0.0 : shape->last;
    double lastJ = shape->forwardRate ? shape->last : 0.0;
    // A whole iteration the direction never runs one way is never read
    // that way (no start or end of it is reached, and Between counts none
    // of it), so its counts stay 0. A count of the same inputs as one
    // worked out is the same bits: it is copied.
    bool runs[3] = {true, level->timing.direction != mtwn_directionReverse,
                    level->timing.direction != mtwn_directionNormal};
    bool firstForwards = Forwards(timing, shape, firstJ);
    double firstFrom = StartProgress(shape, firstJ);
    double firstTo = EndProgress(shape, firstJ);
    double full0 = shape->forwardRate ? 0.0 : 1.0;
    double starts[3] = {ChildAt(timing, firstForwards, firstFrom), ChildAt(timing, true, full0),
                        ChildAt(timing, false, full0)};
    BelowAt(levels, count, leaf, i, starts, runs, level->startBelow);
    // The ends of full forward and reversed iterations, and the last's.
    bool ends[3] = {runs[1], runs[2], isfinite(lastJ)};
    double finishes[3] = {
        ChildAt(timing, true, 1.0 - full0), ChildAt(timing, false, 1.0 - full0),
        ends[2] ? ChildAt(timing, Forwards(timing, shape, lastJ), EndProgress(shape, lastJ)) : 0.0};
    BelowAt(levels, count, leaf, i, finishes, ends, level->endBelow);
    level->cover[0] = Cover(levels, count, leaf, i, firstForwards, firstFrom, firstTo);
    for (int way = 1; way < 3; ++way)
    {
        bool forwards = way == 1;
        bool asFirst = forwards == firstForwards && SameBits(firstFrom, full0) &&
                       SameBits(firstTo, 1.0 - full0);
        if (runs[way])
        {
            level->cover[way] = asFirst
                                    ? level->cover[0]
                                    : Cover(levels, count, leaf, i, forwards, full0, 1.0 - full0);
        }
    }
    if (isfinite(lastJ))
    {
        level->cover[3] = Cover(levels, count, leaf, i, Forwards(timing, shape, lastJ),
                                StartProgress(shape, lastJ), EndProgress(shape, lastJ));
    }
}

static void PrepareLevel(mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf, uint32_t i)
{
    mtwnLevel* level = &levels[i];
    const mtwnTiming* timing = &level->timing;
    if (!level->activeKnown)
    {
        level->activeDuration = ActiveOf(timing);
    }
    Shape shape = ShapeOf(timing, level->activeDuration);
    level->firstIteration = shape.first;
    level->firstProgress = shape.firstProgress;
    level->lastOffset = shape.last;
    level->lastProgress = shape.lastProgress;
    level->forwardRate = shape.forwardRate;
    level->point = shape.point;
    level->unbounded = shape.unbounded;
    // Every count below a count can read is written, those this shape
    // leaves unread as 0, so the level needs no clearing first.
    memset(level->cover, 0, sizeof level->cover);
    memset(level->startBelow, 0, sizeof level->startBelow);
    memset(level->endBelow, 0, sizeof level->endBelow);
    level->pointBelow = (mtwnCounts){0};
    double next = NextStart(levels, count, i);
    if (shape.point)
    {
        // An endless one of no iterations gives its children what the
        // values do: its active time, 0, going forwards, infinity reversed.
        bool forwards = Forwards(timing, &shape, 0.0);
        double at = timing->duration == 0.0   ? 0.0
                    : isinf(timing->duration) ? (forwards ? 0.0 : HUGE_VAL)
                                              : ChildAt(timing, forwards, shape.firstProgress);
        mtwnCounts later = Below(levels, count, leaf, i + 1, at - next, false);
        level->pointBelow = Less(later, Below(levels, count, leaf, i + 1, at - next, true));
        return;
    }
    if (shape.unbounded)
    {
        for (int strict = 0; strict < 2; ++strict)
        {
            level->startBelow[1][strict] = Below(levels, count, leaf, i + 1, -next, strict != 0);
        }
        return;
    }
    PrepareIterations(levels, count, leaf, i, &shape);
}

bool mtwnCountPosition(const mtwnTiming* timing, double active, double local, double* iterationOut,
                       double* childOut)
{
    Shape shape = ShapeOf(timing, active);
    if (shape.point || shape.unbounded)
    {
        return false;
    }
    Reach reach = Locate(timing, &shape, local, false);
    if (reach.kind != s_part)
    {
        return false;
    }
    *iterationOut = reach.iteration;
    *childOut = ChildAt(timing, Forwards(timing, &shape, reach.iteration), reach.progress);
    return true;
}

uint32_t mtwnPassedLevels(const mtwnLevel* levels, uint32_t count)
{
    const mtwnLevel* top = &levels[0];
    const mtwnCounts none = top->startBelow[1][1];
    bool passes = count >= 1 && top->unbounded && top->start == 0.0 && top->timing.delay == 0.0 &&
                  top->timing.playbackRate == 1.0 &&
                  mtwnIterationForwards(top->timing.direction, top->firstIteration);
    return passes && none.same.hi == 0.0 && none.opposite.hi == 0.0 ? 1u : 0u;
}

void mtwnPrepareLevels(mtwnLevel* levels, uint32_t count, const mtwnLeaf* leaf)
{
    for (uint32_t i = count; i > 0; --i)
    {
        PrepareLevel(levels, count, leaf, i - 1);
    }
}

MTWN_NOINLINE mtwnCrossings mtwnCountCrossings(const mtwnLevel* levels, uint32_t count,
                                               const mtwnLeaf* leaf, double from, double to,
                                               bool fromClosed)
{
    double start = count > 0 ? levels[0].start : 0.0;
    if (to >= from)
    {
        if (to == from && !fromClosed)
        {
            return (mtwnCrossings){0.0, 0.0};
        }
        mtwnCounts sum =
            Gained(levels, count, leaf, 0, from - start, fromClosed, to - start, false, false);
        // What is reached by a later time includes what is reached by an
        // earlier one, so no count is negative. Each is its nearest double.
        MTWN_ASSERT(!(sum.same.hi < 0.0) && !(sum.opposite.hi < 0.0));
        return (mtwnCrossings){sum.same.hi, sum.opposite.hi};
    }
    mtwnCounts sum =
        Gained(levels, count, leaf, 0, to - start, true, from - start, !fromClosed, false);
    MTWN_ASSERT(!(sum.same.hi < 0.0) && !(sum.opposite.hi < 0.0));
    // The sweep runs against the coordinate: the leaf moves the other way.
    return (mtwnCrossings){sum.opposite.hi, sum.same.hi};
}

double mtwnIterationAt(const mtwnLevel* levels, uint32_t count, double t, bool* activeOut)
{
    double x = t - levels[0].start;
    double iteration = 0.0;
    bool active = true;
    for (uint32_t i = 0; i < count; ++i)
    {
        mtwnTiming timing = levels[i].timing;
        timing.fill = mtwn_fillBoth;
        mtwnTimingResult result;
        mtwnComputeTimelineTimingWork(&timing, x, false, &result);
        iteration = result.iteration;
        active &= result.phase == mtwn_phaseActive;
        double child = 0.0;
        if (isinf(timing.duration))
        {
            child = result.forwards ? result.activeTime * timing.playbackRate : HUGE_VAL;
        }
        else
        {
            child = result.transformedProgress * timing.duration;
        }
        x = child - NextStart(levels, count, i);
    }
    *activeOut = active;
    return iteration;
}
