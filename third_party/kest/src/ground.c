#include "ground.h"

// For `KEST_CHECKED`, which is the one thing this file wants from the module
// above it: whether this build is the one that checks its own work. Asking the
// compiler again here would be two readings of one question that agree until
// one of them moves.
#include "mem.h"

#include <stdlib.h>
#include <string.h>

// A place is one allocation as far as the host is concerned only when it is
// the whole of a plot, so reading one element past the end of something in a
// plot is memory this file owns and nothing anywhere says a word about it. The
// sanitised build is told instead: a plot is poisoned when it is taken, a
// place is opened to what was asked for and no further, and a place given back
// is closed again. Off the end of a thing is the read this project has got
// wrong before, and this is what makes it visible, as the arena beside this
// one does.
//
// Opened to what was asked for and not a byte further, which is what makes a
// read one element past the end of a value visible: a place is wider than the
// value in it, and every byte of the difference is closed. The sanitiser keeps
// one shadow byte for every eight, so a value that ends in the middle of one
// leaves that step half open and a read running off it is reported as a crash
// of no particular kind rather than by name -- which is still a crash, and
// still the read this is here to find.
#if KEST_CHECKED
#include <sanitizer/asan_interface.h>
#define POISON(at, bytes) __asan_poison_memory_region((at), (bytes))
#define OPEN(at, bytes) __asan_unpoison_memory_region((at), (bytes))
#else
#define POISON(at, bytes) ((void)(at), (void)(bytes))
#define OPEN(at, bytes) ((void)(at), (void)(bytes))
#endif

// The sanitised build says when this stops agreeing with itself, and no other
// build does: what it says it is holding against what its plots have given
// away. They are the same number and nothing separates them -- a place is
// handed out whole or not at all, so what is standing on the ground is the
// width of every place in use and nothing besides. A ceiling is refused
// against that number, so a number that has drifted is a program stopped early
// or let past what a host allowed it, and nothing about the program's
// behaviour would say so. It is a walk of the plots, which is what everything
// here is written to avoid.
#if KEST_CHECKED
#include <stdio.h>
#endif

// The one place in this tree that asks the host for aligned memory. An address
// says which place it is in by being masked, so the places have to sit at a
// known boundary -- and the two compilers do not spell that the same. ISO C has
// `aligned_alloc` and the older of the two Windows libraries has never had it.
#if defined(_WIN32)
#include <malloc.h>
#define GROUND_ALLOC(align, bytes) _aligned_malloc((bytes), (align))
#define GROUND_FREE(at) _aligned_free(at)
#else
#define GROUND_ALLOC(align, bytes) aligned_alloc((align), (bytes))
#define GROUND_FREE(at) free(at)
#endif

// How far apart two places sit, which is what an address is masked to. Big
// enough that the shape costs a small part of what it holds, and small enough
// that a program which makes one piece of text and one run of numbers does not
// reserve a plot of sixty-four kilobytes for each: every width this hands out
// has a plot of its own, so the floor is paid once a width rather than once,
// and a program that makes four kinds of thing pays it four times.
#define PLOT 16384u
#define PLOT_MASK (~(uintptr_t)(PLOT - 1))

// The most places one plot can hold, which is what the bitmaps are sized for:
// sixteen bytes is the narrowest a place is, because a machine asks for
// alignment of sixteen and a place that could not answer that would be a place
// nothing could use.
#define NARROWEST 16u
#define MOST_PLACES (PLOT / NARROWEST)
#define BITMAP_WORDS (MOST_PLACES / 64u)

// What this hands out, in bytes. Everything wider than the last of them gets a
// plot to itself. The steps are close together where the values are -- a piece
// of text is tens of bytes and a run of numbers is hundreds -- and double after
// that, because a program that asks for four kilobytes is not a program whose
// memory is decided by the difference between four and six.
static const uint32_t WIDTHS[] = {
    16,    32,    48,    64,    96,    128,   192,   256,   384,
    512,   768,   1024,  1536,  2048,  3072,  4096,  6144,  8192,
    12288, 16384, 24576, 32768, 49152, 65536, 98304, 131072};
#define WIDTH_COUNT (sizeof(WIDTHS) / sizeof(WIDTHS[0]))
#define WIDEST 131072u

// Which of the widths a value of up to a kilobyte gets, by how many sixteens
// it is: the values a program makes most are small, and walking the widths
// from the narrowest was a loop at every one of them.
#define SMALL_WIDEST 1024u
static const uint8_t SMALL_WIDTH[SMALL_WIDEST / 16 + 1] = {
    0,  0,  1,  2,  3,  4,  4,  5,  5,  6,  6,  6,  6,  7,  7,  7,  7,
    8,  8,  8,  8,  8,  8,  8,  8,  9,  9,  9,  9,  9,  9,  9,  9,  10,
    10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 11, 11,
    11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11};
_Static_assert(sizeof(SMALL_WIDTH) == SMALL_WIDEST / 16 + 1,
               "a width for every sixteen bytes up to a kilobyte");

// Which of the widths `bytes` gets, for one no wider than the widest of them.
static size_t width_index(size_t bytes) {
    if (bytes <= SMALL_WIDEST) {
        return SMALL_WIDTH[(bytes + 15) / 16];
    }
    size_t which = 0;
    while (WIDTHS[which] < bytes) {
        which++;
    }
    return which;
}

// How many of one width a plot holds. A plot of one would be an allocation to
// the host for every value, which is what the widths are here to avoid; a plot
// of very many would make the first program to ask for one wide thing pay for
// eight. Eight is where the shape costs under a fifth of a per cent of what it
// holds and a plot is never more than a megabyte.
#define PER_PLOT 8

// And the most a plot is, so that one program asking for one wide value does
// not take a megabyte to hold it.
#define PLOT_MOST (256u * 1024u)

// What a plot is, so a walk that met a pointer into the middle of one can tell
// it from memory that is somebody else's. Read after the mask and before
// anything else.
#define IS_PLOT 0x4b504c54u

typedef struct Plot {
    uint32_t what;
    // Which of the widths above this one hands out, or WIDTH_COUNT for a plot
    // holding one thing wider than any of them.
    uint16_t width_index;
    // A width, not one of the widths above: a plot holding one thing wider
    // than any of them has a stride of the whole of what it holds, and that
    // does not fit in the width of a width.
    size_t stride;
    uint32_t places;
    // The word of the bitmap that places are taken out of now, and which of its
    // places are left. Taking one is taking the lowest of these, and the bitmap
    // is read when they run out, a word at a time from the one after. What is
    // given back in front of it is found when the search starts over.
    uint32_t word;
    uint64_t left;
    // How many bytes the places are, altogether. The shape is not among them:
    // it is asked for separately, so the places fill what was asked for
    // exactly and a value of a hundred and thirty kilobytes does not take a
    // hundred and ninety-two to hold.
    size_t bytes;
    struct Plot *next;
    // The next plot of this width with a free place in it. A plot leaves this
    // list when it fills and joins it when a sweep gives it something back.
    struct Plot *next_free;
    bool listed_free;
    unsigned char *data;
    uint64_t used[BITMAP_WORDS];
    uint64_t marks[BITMAP_WORDS];
    // What each place holds, two bits of it a place, and nought where nothing
    // is, so that taking one only sets them. A byte a place would be
    // four kilobytes of every sixty-four, which is the difference between a
    // shape that costs three per cent of what it holds and one that costs
    // nine.
    uint64_t kind_low[BITMAP_WORDS];
    uint64_t kind_high[BITMAP_WORDS];
    // Which plain places were asked for less than they are wide, each of which
    // says by how much in the last of the bytes it was not asked for. A piece
    // of text a host hands back is an address and a length the host wrote, and
    // what the length is held to is what the text asked for: past that is what
    // a value the place held before left behind. A bit a place here rather
    // than a number, which would cost a quarter of what a plot of the
    // narrowest places holds.
    uint64_t short_of[BITMAP_WORDS];
    // Which open block gives each place back, counted from one, or nought. Not
    // there before a block took one, and one wide thing has no list of its own.
    uint8_t *by;
    uint8_t by_wide;
} Plot;

// Everything of a plot, whose places are poisoned as they are given back.
static void plot_free(Plot *plot) {
    OPEN(plot->data, plot->bytes);
    GROUND_FREE(plot->data);
    if (plot->by != &plot->by_wide) {
        free(plot->by);
    }
    free(plot);
}

// How many bits of a word are set.
static uint32_t count_set(uint64_t word) {
    word -= (word >> 1) & 0x5555555555555555u;
    word = (word & 0x3333333333333333u) + ((word >> 2) & 0x3333333333333333u);
    word = (word + (word >> 4)) & 0x0f0f0f0f0f0f0f0fu;
    return (uint32_t)((word * 0x0101010101010101u) >> 56);
}

static uint32_t taken_of(const Plot *plot) {
    uint32_t taken = 0;
    for (uint32_t word = 0; word * 64 < plot->places; word++) {
        taken += count_set(plot->used[word]);
    }
    return taken;
}

static KestGroundKind kind_of(const Plot *plot, uint32_t place) {
    uint64_t bit = (uint64_t)1 << (place % 64);
    unsigned low = (plot->kind_low[place / 64] & bit) != 0 ? 1u : 0u;
    unsigned high = (plot->kind_high[place / 64] & bit) != 0 ? 2u : 0u;
    return (KestGroundKind)(low | high);
}

// Where in a plot a place is, so the two bitmaps and the address agree.
#if KEST_CHECKED
static void holds_together(const KestGround *ground, const char *after);
#endif

// Which bit is the lowest one set in a word that has one: the lowest bit on its
// own, multiplied by a sequence in which every run of six bits is different (a
// de Bruijn sequence, drawn for this and searched for nothing but that),
// leaves which it was in the top six. Stepping a bit at a time was most of
// what giving back and finding a place cost in a plot with a few places free.
static inline uint32_t lowest_set(uint64_t word) {
#if KEST_GNU_C
    return (uint32_t)__builtin_ctzll(word);
#else
    static const uint8_t AT[64] = {
        0,  1,  2,  17, 53, 3,  18, 27, 61, 54, 48, 4,  57, 19, 34, 28,
        62, 51, 46, 55, 49, 39, 41, 5,  14, 58, 43, 20, 23, 35, 29, 7,
        63, 16, 52, 26, 60, 47, 56, 33, 50, 45, 38, 40, 13, 42, 22, 6,
        15, 25, 59, 32, 44, 37, 12, 21, 24, 31, 36, 11, 30, 10, 9,  8};
    return AT[((word & ((uint64_t)0 - word)) * 0x02fd86e3cead2899u) >> 58];
#endif
}

static uint32_t place_of(const Plot *plot, const void *at) {
    size_t away = (size_t)((const unsigned char *)at - plot->data);
    return (uint32_t)(away / plot->stride);
}

typedef struct Counts {
    uint64_t asked;
    // What the plots that hold one wide thing were worth. The other places are
    // as many times their width as there are of them in `by`.
    uint64_t given_wide;
    uint64_t grown;
    uint64_t sweeps;
    uint64_t reclaimed;
    uint64_t plots_made;
    uint64_t plots_freed;
    uint64_t blocks;
    // The same allocations again, split two ways: by what the place holds and
    // by which of the widths it was cut from. A total says how much a program
    // asks for and neither of these does; what they say is what it asks for --
    // a program that is all short pieces of text and one that is all wide runs
    // have the same total and nothing else in common. Counted here rather than
    // worked out from the plots, because a plot says what is in it now and
    // this is what was ever handed out.
    uint64_t by[WIDTH_COUNT + 1][4];
} Counts;

typedef struct KestGround {
    // First, where the machine reads it at every allocation.
    KestGroundSums sums;
    Plot *plots;
    Plot *free_plots[WIDTH_COUNT];
    // Every plot this holds, by the boundary its addresses mask to: a wide
    // plot covers several of those and is written under each, so one masking
    // and one lookup answer for every address whatever it is in.
    Plot **index;
    size_t index_capacity;
    size_t index_count;
    // No ceiling is as many bytes as there are.
    size_t ceiling;
    // How many bytes may be handed out before one more has to be looked at:
    // what the ceiling leaves, and none while a block is open.
    size_t unasked;
    size_t refused;
    bool refused_by_ceiling;
    // The blocks of working memory that are open, innermost last, and what
    // each has taken. A block gives back what it took rather than waiting for
    // a walk to find it, which is what a `scratch { }` block is for.
    struct Block {
        void **took;
        size_t count;
        size_t capacity;
    } *blocks;
    uint32_t block_count;
    uint32_t block_room;
    // Which of them writes down what is taken: see `kest_ground_taken_by`.
    uint32_t taken_by;
    // What this has done, for a host that asked to be told. Counted always
    // rather than only when somebody is asking, because every one of them is
    // at an allocation, a sweep or a plot -- a program does millions of
    // instructions between any two of those, and a counter there costs
    // nothing measurable where one at the top of the dispatch loop cost a
    // third of the machine.
    Counts counted;
} KestGround;

static uint64_t of_width(const KestGround *ground, size_t width) {
    const uint64_t *by = ground->counted.by[width];
    return by[0] + by[1] + by[2] + by[3];
}

uint32_t kest_ground_widths(const KestGround *ground, uint32_t *widths,
                            uint64_t *taken, uint32_t many, uint64_t *kinds) {
    if (ground == NULL) {
        return 0;
    }
    if (kinds != NULL) {
        for (uint32_t i = 0; i < 4; i++) {
            kinds[i] = 0;
            for (uint32_t width = 0; width <= WIDTH_COUNT; width++) {
                kinds[i] += ground->counted.by[width][i];
            }
        }
    }
    uint32_t said = 0;
    for (uint32_t i = 0; i <= WIDTH_COUNT && said < many; i++) {
        if (widths != NULL) {
            // The last of them is every place wider than the ladder, each of
            // which got a plot of its own, and there is no one width to say.
            widths[said] = i < WIDTH_COUNT ? WIDTHS[i] : 0;
        }
        if (taken != NULL) {
            taken[said] = of_width(ground, i);
        }
        said++;
    }
    return said;
}

void kest_ground_plots(const KestGround *ground, KestGroundPlots *into) {
    if (into == NULL) {
        return;
    }
    memset(into, 0, sizeof *into);
    if (ground == NULL) {
        return;
    }
    for (const Plot *plot = ground->plots; plot != NULL; plot = plot->next) {
        into->plots++;
        into->bytes += plot->bytes;
        into->places += plot->places;
        uint32_t taken = taken_of(plot);
        into->taken += taken;
        uint32_t free_places = plot->places - taken;
        into->free_places += free_places;
        into->free_bytes += (uint64_t)free_places * (uint64_t)plot->stride;
    }
}

KestGround *kest_ground_new(void) {
    KestGround *ground = calloc(1, sizeof(KestGround));
    if (ground != NULL) {
        ground->ceiling = SIZE_MAX;
        ground->unasked = SIZE_MAX;
    }
    return ground;
}

static void forget_plot(KestGround *ground, const Plot *plot);

void kest_ground_free(KestGround *ground) {
    if (ground == NULL) {
        return;
    }
    Plot *plot = ground->plots;
    while (plot != NULL) {
        Plot *next = plot->next;
        plot_free(plot);
        plot = next;
    }
    for (uint32_t i = 0; i < ground->block_room; i++) {
        free(ground->blocks[i].took);
    }
    free(ground->blocks);
    free(ground->index);
    free(ground);
}

// The index is addresses masked to a boundary, and those are already spread
// out: the low sixteen bits are nought for every one of them. So what is
// hashed is what is left after the mask is taken off.
static size_t scatter(uintptr_t unit) {
    uint64_t x = (uint64_t)(unit / PLOT);
    x *= 0x9e3779b97f4a7c15ull;
    x ^= x >> 29;
    return (size_t)x;
}

static bool index_put(KestGround *ground, uintptr_t unit, Plot *plot);

static bool index_grow(KestGround *ground) {
    size_t bigger =
        ground->index_capacity == 0 ? 64 : ground->index_capacity * 2;
    Plot **was = ground->index;
    size_t was_capacity = ground->index_capacity;
    Plot **now = calloc(bigger, sizeof(Plot *) * 2);
    if (now == NULL) {
        return false;
    }
    ground->index = now;
    ground->index_capacity = bigger;
    ground->index_count = 0;
    for (size_t i = 0; i < was_capacity; i++) {
        uintptr_t unit = (uintptr_t)was[i * 2];
        if (unit != 0) {
            if (!index_put(ground, unit, was[i * 2 + 1])) {
                free(now);
                ground->index = was;
                ground->index_capacity = was_capacity;
                return false;
            }
        }
    }
    free(was);
    return true;
}

// Two pointers a slot: the boundary an address masks to, and the plot it is
// in. Kept in one allocation rather than two so a lookup reads one line of
// memory rather than two.
static bool index_put(KestGround *ground, uintptr_t unit, Plot *plot) {
    if (ground->index_capacity == 0 ||
        (ground->index_count + 1) * 10 >= ground->index_capacity * 7) {
        if (!index_grow(ground)) {
            return false;
        }
    }
    size_t mask = ground->index_capacity - 1;
    size_t at = scatter(unit) & mask;
    while (ground->index[at * 2] != NULL) {
        if ((uintptr_t)ground->index[at * 2] == unit) {
            ground->index[at * 2 + 1] = plot;
            return true;
        }
        at = (at + 1) & mask;
    }
    ground->index[at * 2] = (Plot *)unit;
    ground->index[at * 2 + 1] = plot;
    ground->index_count++;
    return true;
}

// This and what asks it are inline, since marking asks them of every address.
#if KEST_GNU_C
__attribute__((always_inline))
#endif
static inline Plot *index_get(const KestGround *ground, uintptr_t unit) {
    if (ground->index_capacity == 0) {
        return NULL;
    }
    size_t mask = ground->index_capacity - 1;
    size_t at = scatter(unit) & mask;
    while (ground->index[at * 2] != NULL) {
        if ((uintptr_t)ground->index[at * 2] == unit) {
            return ground->index[at * 2 + 1];
        }
        at = (at + 1) & mask;
    }
    return NULL;
}

// Taking an entry out of an open-addressed table leaves a hole a later probe
// stops at, so what goes in its place is whatever probed past it. This is the
// standard walk forward, and it is here rather than left undone because a plot
// given back and never forgotten would answer for memory the host owns again.
static void index_take(KestGround *ground, uintptr_t unit) {
    if (ground->index_capacity == 0) {
        return;
    }
    size_t mask = ground->index_capacity - 1;
    size_t at = scatter(unit) & mask;
    while (ground->index[at * 2] != NULL) {
        if ((uintptr_t)ground->index[at * 2] == unit) {
            break;
        }
        at = (at + 1) & mask;
    }
    if (ground->index[at * 2] == NULL) {
        return;
    }
    ground->index[at * 2] = NULL;
    ground->index[at * 2 + 1] = NULL;
    ground->index_count--;
    size_t after = (at + 1) & mask;
    while (ground->index[after * 2] != NULL) {
        uintptr_t moving = (uintptr_t)ground->index[after * 2];
        Plot *plot = ground->index[after * 2 + 1];
        ground->index[after * 2] = NULL;
        ground->index[after * 2 + 1] = NULL;
        ground->index_count--;
        index_put(ground, moving, plot);
        after = (after + 1) & mask;
    }
}

static void forget_plot(KestGround *ground, const Plot *plot) {
    uintptr_t base = (uintptr_t)plot->data;
    for (size_t away = 0; away < plot->bytes; away += PLOT) {
        index_take(ground, base + away);
    }
}

#if KEST_GNU_C
__attribute__((always_inline))
#endif
static inline Plot *plot_holding(const KestGround *ground, const void *at) {
    if (at == NULL) {
        return NULL;
    }
    uintptr_t unit = (uintptr_t)at & PLOT_MASK;
    Plot *plot = index_get(ground, unit);
    if (plot == NULL || plot->what != IS_PLOT) {
        return NULL;
    }
    const unsigned char *low = plot->data;
    const unsigned char *high =
        plot->data + (size_t)plot->places * plot->stride;
    if ((const unsigned char *)at < low || (const unsigned char *)at >= high) {
        return NULL;
    }
    return plot;
}

// A ceiling is over what the program is holding and not over what this asked
// the host for. The two differ by the shape of the places and by the places
// that are standing empty, and neither of those is the program's: an arena
// took blocks of sixty-four kilobytes and charged a ceiling for the bytes it
// handed out of them, and a machine given sixty-four kilobytes could hold
// sixty-four kilobytes. It still can.
static bool room_for(KestGround *ground, size_t width) {
    size_t used = kest_ground_used(&ground->sums);
    if (used > ground->ceiling || width > ground->ceiling - used) {
        ground->refused = width;
        ground->refused_by_ceiling = true;
        return false;
    }
    return true;
}

// What may be handed out without a look at it.
static size_t may_be_taken(const KestGround *ground) {
    size_t used = kest_ground_used(&ground->sums);
    return ground->block_count != 0 || used > ground->ceiling
               ? 0
               : ground->ceiling - used;
}

// After the ceiling moved, something was given back, or a block opened or
// closed.
static void look_again(KestGround *ground) {
    ground->unasked = may_be_taken(ground);
}

static Plot *new_plot(KestGround *ground, size_t width_index, size_t bytes) {
    Plot *plot = calloc(1, sizeof(Plot));
    size_t room = bytes;
#if KEST_CHECKED
    // Every n-th one as part of something big, which an allocator takes from
    // elsewhere. So the heap lies otherwise than without the switch, and
    // nothing a program can tell may follow that.
    const char *scatter = getenv("KEST_SCATTER");
    unsigned long each = scatter == NULL ? 0 : strtoul(scatter, NULL, 10);
    if (each != 0 && ground->counted.plots_made % each == 0) {
        room += (size_t)4 << 20;
    }
#endif
    unsigned char *data = plot == NULL ? NULL : GROUND_ALLOC(PLOT, room);
    ground->counted.plots_made += data == NULL ? 0 : 1;
    if (data == NULL) {
        free(plot);
        ground->refused = bytes;
        ground->refused_by_ceiling = false;
        return NULL;
    }
    plot->what = IS_PLOT;
    plot->width_index = (uint16_t)width_index;
    plot->bytes = bytes;
    plot->data = data;
    POISON(data, bytes);
    if (width_index < WIDTH_COUNT) {
        plot->stride = WIDTHS[width_index];
        plot->places = (uint32_t)(bytes / plot->stride);
        if (plot->places > MOST_PLACES) {
            plot->places = MOST_PLACES;
        }
        // The search begins after the word it is in: at the first.
        plot->word = (plot->places + 63) / 64 - 1;
    } else {
        plot->stride = bytes;
        plot->places = 1;
    }
    uintptr_t base = (uintptr_t)data;
    for (size_t away = 0; away < bytes; away += PLOT) {
        if (!index_put(ground, base + away, plot)) {
            for (size_t undo = 0; undo < away; undo += PLOT) {
                index_take(ground, base + undo);
            }
            GROUND_FREE(data);
            free(plot);
            ground->refused = bytes;
            ground->refused_by_ceiling = false;
            return NULL;
        }
    }
    KestGroundSums *sums = &ground->sums;
    sums->low = sums->high == 0 || base < sums->low ? base : sums->low;
    sums->high = base + bytes > sums->high ? base + bytes : sums->high;
    plot->next = ground->plots;
    ground->plots = plot;
    return plot;
}

static void joined_free(KestGround *ground, Plot *plot) {
    if (plot->listed_free || plot->width_index >= WIDTH_COUNT) {
        return;
    }
    plot->listed_free = true;
    plot->next_free = ground->free_plots[plot->width_index];
    ground->free_plots[plot->width_index] = plot;
}

// Finds the next word of the bitmap with a place nothing is in, from the one
// after that it is in and around, and says whether there was one. A word with
// every bit set is stepped over whole.
static bool found_more(Plot *plot) {
    uint32_t words = (plot->places + 63) / 64;
    for (uint32_t step = 1; step <= words; step++) {
        uint32_t word = (plot->word + step) % words;
        uint64_t there = plot->places - word * 64 >= 64
                             ? ~(uint64_t)0
                             : ~(uint64_t)0 >> (64 - plot->places % 64);
        uint64_t left = there & ~plot->used[word];
        if (left != 0) {
            plot->word = word;
            plot->left = left;
            return true;
        }
    }
    return false;
}

static bool remember(KestGround *ground, Plot *plot, uint32_t place, void *at) {
    uint32_t by = ground->taken_by < ground->block_count ? ground->taken_by
                                                         : ground->block_count;
    if (by == 0) {
        return true;
    }
    if (plot->by == NULL) {
        plot->by = plot->places == 1 ? &plot->by_wide : calloc(plot->places, 1);
        if (plot->by == NULL) {
            ground->refused = plot->places;
            ground->refused_by_ceiling = false;
            return false;
        }
    }
    struct Block *block = &ground->blocks[by - 1];
    if (block->count == block->capacity) {
        size_t bigger = block->capacity == 0 ? 32 : block->capacity * 2;
        void **grown = realloc(block->took, bigger * sizeof(void *));
        if (grown == NULL) {
            // Said as a refusal like a plot the host would not give, because
            // it is one: the machine reads what was asked from here, and with
            // nothing here said the program had asked for nought more.
            ground->refused = bigger * sizeof(void *);
            ground->refused_by_ceiling = false;
            return false;
        }
        block->took = grown;
        block->capacity = bigger;
    }
    block->took[block->count++] = at;
    plot->by[place] = (uint8_t)by;
    return true;
}

static void give_back(KestGround *ground, Plot *plot, uint32_t place) {
    uint64_t bit = (uint64_t)1 << (place % 64);
    uint32_t word = place / 64;
    if ((plot->used[word] & bit) == 0) {
        return;
    }
    plot->used[word] &= ~bit;
    plot->kind_low[word] &= ~bit;
    plot->kind_high[word] &= ~bit;
    plot->short_of[word] &= ~bit;
    POISON(plot->data + (size_t)place * plot->stride, plot->stride);
    ground->sums.back += plot->stride;
    // What was given back last is taken first: a block that opens and closes
    // over and over stays in the few places it is in.
    if (word <= plot->word) {
        plot->left = word == plot->word ? plot->left | bit : bit;
        plot->word = word;
    }
    joined_free(ground, plot);
}

// Writes down how much of a plain place was asked for, in the place: its last
// byte is how many bytes short of the width that is, up to 255, and past that
// the last byte is nought and the four before it say it. A place asked for
// whole has no byte to spare and needs none.
//
// The bytes not asked for are poisoned in a checked build, and the sanitiser
// opens and closes memory eight bytes at a time, so what is opened to write
// or read the count is closed again from where the asking stopped: anything
// narrower would leave a few of them open to a read past the end.
static void say_asked(Plot *plot, uint32_t place, size_t bytes) {
    uint64_t bit = (uint64_t)1 << (place % 64);
    if (bytes >= plot->stride) {
        plot->short_of[place / 64] &= ~bit;
        return;
    }
    plot->short_of[place / 64] |= bit;
    size_t short_by = plot->stride - bytes;
    unsigned char *start = plot->data + (size_t)place * plot->stride;
    unsigned char *end = start + plot->stride;
    if (short_by < 256) {
        OPEN(end - 1, 1);
        end[-1] = (unsigned char)short_by;
    } else {
        uint32_t wide = (uint32_t)short_by;
        OPEN(end - 5, 5);
        memcpy(end - 5, &wide, sizeof(wide));
        end[-1] = 0;
    }
    POISON(start + bytes, short_by);
}

// And reads it back.
static size_t asked_of(const Plot *plot, uint32_t place) {
    if ((plot->short_of[place / 64] & ((uint64_t)1 << (place % 64))) == 0) {
        return plot->stride;
    }
    const unsigned char *start = plot->data + (size_t)place * plot->stride;
    const unsigned char *end = start + plot->stride;
    OPEN(end - 5, 5);
    size_t short_by = end[-1];
    if (short_by == 0) {
        uint32_t wide = 0;
        memcpy(&wide, end - 5, sizeof(wide));
        short_by = wide;
    }
    POISON(start + (plot->stride - short_by), short_by);
    return plot->stride - short_by;
}

size_t kest_ground_width(size_t bytes) {
    if (bytes == 0) {
        return 0;
    }
    if (bytes > WIDEST) {
        return bytes > SIZE_MAX / 2 ? bytes
                                    : (bytes + PLOT - 1) & ~(size_t)(PLOT - 1);
    }
    return WIDTHS[width_index(bytes)];
}

// Nought written over a place. Most are the head of an array or a few elements,
// and for those the call to the C library's own took longer than the writing:
// from both ends towards the middle, sixteen bytes at a time and meeting or
// overlapping there, one of up to 128 bytes is at most eight writes and no
// loop.
static inline void cleared_at_both(unsigned char *first, unsigned char *last) {
    static const unsigned char NOUGHT[16] = {0};
    memcpy(first, NOUGHT, sizeof NOUGHT);
    memcpy(last, NOUGHT, sizeof NOUGHT);
}

#if KEST_GNU_C
__attribute__((always_inline))
#endif
static inline void cleared(unsigned char *at, size_t bytes) {
    if (bytes < 16 || bytes > 128) {
        memset(at, 0, bytes);
        return;
    }
    unsigned char *last = at + bytes - 16;
    cleared_at_both(at, last);
    if (bytes > 32) {
        cleared_at_both(at + 16, last - 16);
    }
    if (bytes > 64) {
        cleared_at_both(at + 32, last - 32);
        cleared_at_both(at + 48, last - 48);
    }
}

// Takes the lowest of the places that are left in the word a plot is in, and
// says what it holds and how much of it was asked for.
#if KEST_GNU_C
__attribute__((always_inline))
#endif
static inline void *taken_from(KestGround *ground, Plot *plot, size_t which,
                               size_t bytes, KestGroundKind kind) {
    uint32_t word = plot->word;
    uint64_t left = plot->left;
    uint64_t bit = left & ((uint64_t)0 - left);
    uint32_t place = word * 64 + lowest_set(left);
    plot->left = left ^ bit;
    plot->used[word] |= bit;
    plot->kind_low[word] |= bit & ((uint64_t)0 - ((unsigned)kind & 1u));
    plot->kind_high[word] |= bit & ((uint64_t)0 - ((unsigned)kind >> 1));
    ground->refused = 0;
    ground->sums.taken += plot->stride;
    ground->counted.asked += bytes;
    ground->counted.by[which][kind]++;
    unsigned char *at = plot->data + (size_t)place * plot->stride;
    OPEN(at, bytes);
    cleared(at, bytes);
    if (kind == KEST_GROUND_PLAIN) {
        say_asked(plot, place, bytes);
    }
    return at;
}

// One thing wider than any of the widths, in a plot of its own.
static void *taken_wide(KestGround *ground, size_t bytes, KestGroundKind kind) {
    // More than any block is: see `kest_room`.
    if (bytes > SIZE_MAX / 2) {
        ground->refused = bytes;
        ground->refused_by_ceiling = false;
        return NULL;
    }
    size_t want = (bytes + PLOT - 1) & ~(size_t)(PLOT - 1);
    if (!room_for(ground, want)) {
        return NULL;
    }
    Plot *plot = new_plot(ground, WIDTH_COUNT, want);
    if (plot == NULL) {
        return NULL;
    }
    ground->refused = 0;
    plot->used[0] = 1;
    plot->kind_low[0] = (unsigned)kind & 1u;
    plot->kind_high[0] = (unsigned)kind >> 1;
    ground->sums.taken += want;
    OPEN(plot->data, bytes);
    memset(plot->data, 0, bytes);
    if (ground->block_count != 0 && !remember(ground, plot, 0, plot->data)) {
        give_back(ground, plot, 0);
        return NULL;
    }
    if (kind == KEST_GROUND_PLAIN) {
        say_asked(plot, 0, bytes);
    }
    ground->counted.asked += bytes;
    ground->counted.given_wide += want;
    ground->counted.by[WIDTH_COUNT][kind]++;
    look_again(ground);
    return plot->data;
}

// Where the word a plot is in has no place left, or a block is open. Out of the
// way of the one that is most of them, which then saves no register.
#if KEST_GNU_C
__attribute__((noinline))
#endif
static void *taken_anew(KestGround *ground, size_t bytes, KestGroundKind kind) {
    if (bytes == 0) {
        return NULL;
    }
    if (bytes > WIDEST) {
        return taken_wide(ground, bytes, kind);
    }
    size_t which = width_index(bytes);
    // Asked before a place is looked for rather than only where a plot is
    // made, because the place a full world has room for is one already
    // standing empty in a plot the host has already given.
    if (!room_for(ground, WIDTHS[which])) {
        return NULL;
    }
    Plot *plot = ground->free_plots[which];
    while (plot != NULL && plot->left == 0 && !found_more(plot)) {
        plot->listed_free = false;
        ground->free_plots[which] = plot->next_free;
        plot = plot->next_free;
    }
    if (plot == NULL) {
        // Enough places that a plot is worth asking the host for, and never
        // so much memory that a program with a small ceiling cannot have one.
        size_t many = PLOT_MOST / WIDTHS[which];
        if (many > PER_PLOT) {
            many = PER_PLOT;
        }
        if (many == 0) {
            many = 1;
        }
        size_t span = many * WIDTHS[which];
        span = (span + PLOT - 1) & ~(size_t)(PLOT - 1);
        plot = new_plot(ground, which, span);
        if (plot == NULL) {
            return NULL;
        }
        joined_free(ground, plot);
        (void)found_more(plot);
    }
    unsigned char *at = taken_from(ground, plot, which, bytes, kind);
    if (ground->block_count != 0) {
        uint32_t place = place_of(plot, at);
        if (!remember(ground, plot, place, at)) {
            give_back(ground, plot, place);
            return NULL;
        }
    }
    look_again(ground);
    return at;
}

void *kest_ground_take(KestGround *ground, size_t bytes, KestGroundKind kind) {
    if (bytes - 1 < SMALL_WIDEST) {
        size_t which = SMALL_WIDTH[(bytes + 15) / 16];
        Plot *plot = ground->free_plots[which];
        if (plot != NULL && plot->left != 0 &&
            plot->stride <= ground->unasked) {
            ground->unasked -= plot->stride;
            return taken_from(ground, plot, which, bytes, kind);
        }
    }
    return taken_anew(ground, bytes, kind);
}

void *kest_ground_grow(KestGround *ground, void *was, size_t had, size_t want) {
    if (ground == NULL || was == NULL || want <= had) {
        return was;
    }
    Plot *plot = plot_holding(ground, was);
    if (plot == NULL) {
        return NULL;
    }
    uint32_t place = place_of(plot, was);
    if (plot->data + (size_t)place * plot->stride != was) {
        return NULL;
    }
    if (want > plot->stride) {
        return NULL;
    }
    // What a place holds past what was asked for is nought, because that is
    // what it was handed out as, and growing into it must not turn up what a
    // value that used to be there left behind.
    OPEN((unsigned char *)was + had, want - had);
    memset((unsigned char *)was + had, 0, want - had);
    if (kind_of(plot, place) == KEST_GROUND_PLAIN) {
        say_asked(plot, place, want);
    }
    ground->counted.grown++;
    return was;
}

size_t kest_ground_room(const KestGround *ground, const void *at) {
    const Plot *plot = plot_holding(ground, at);
    return plot == NULL ? 0 : plot->stride;
}

bool kest_ground_spans(const KestGround *ground, const void *at,
                       size_t length) {
    if (ground == NULL) {
        return false;
    }
    const Plot *plot = plot_holding(ground, at);
    if (plot == NULL) {
        return false;
    }
    uint32_t place = place_of(plot, at);
    if ((plot->used[place / 64] & ((uint64_t)1 << (place % 64))) == 0) {
        return false;
    }
    if (kind_of(plot, place) != KEST_GROUND_PLAIN) {
        return false;
    }
    size_t into = (size_t)((const unsigned char *)at - plot->data) -
                  (size_t)place * plot->stride;
    size_t asked = asked_of(plot, place);
    return into <= asked && length <= asked - into;
}

bool kest_ground_holds(const KestGround *ground, const void *at) {
    if (ground == NULL) {
        return false;
    }
    const Plot *plot = plot_holding(ground, at);
    if (plot == NULL) {
        return false;
    }
    uint32_t place = place_of(plot, at);
    return (plot->used[place / 64] & ((uint64_t)1 << (place % 64))) != 0;
}

bool kest_ground_fronts(const KestGround *ground, const void *at,
                        KestGroundKind kind) {
    if (ground == NULL) {
        return false;
    }
    const Plot *plot = plot_holding(ground, at);
    if (plot == NULL) {
        return false;
    }
    uint32_t place = place_of(plot, at);
    if ((const unsigned char *)at !=
        plot->data + (size_t)place * plot->stride) {
        return false;
    }
    uint64_t bit = (uint64_t)1 << (place % 64);
    return (plot->used[place / 64] & bit) != 0 && kind_of(plot, place) == kind;
}

bool kest_ground_reached(KestGround *ground, const void *at, void **start,
                         KestGroundKind *kind) {
    if (start != NULL) {
        *start = NULL;
    }
    if (kind != NULL) {
        *kind = KEST_GROUND_PLAIN;
    }
    if (ground == NULL) {
        return false;
    }
    Plot *plot = plot_holding(ground, at);
    if (plot == NULL) {
        return false;
    }
    uint32_t place = place_of(plot, at);
    uint64_t bit = (uint64_t)1 << (place % 64);
    if ((plot->used[place / 64] & bit) == 0) {
        return false;
    }
    if ((plot->marks[place / 64] & bit) != 0) {
        return false;
    }
    plot->marks[place / 64] |= bit;
    if (start != NULL) {
        *start = plot->data + (size_t)place * plot->stride;
    }
    if (kind != NULL) {
        *kind = kind_of(plot, place);
    }
    return true;
}

#if KEST_CHECKED
static void holds_together(const KestGround *ground, const char *after) {
    size_t given = 0;
    size_t places = 0;
    for (const Plot *plot = ground->plots; plot != NULL; plot = plot->next) {
        uint32_t in_use = taken_of(plot);
        given += (size_t)in_use * plot->stride;
        places += in_use;
    }
    if (given != kest_ground_used(&ground->sums)) {
        fprintf(stderr,
                "kest: after %s this ground says it is holding %zu of the %zu "
                "its plots gave away, over %zu place(s)\n",
                after, kest_ground_used(&ground->sums), given, places);
        abort();
    }
}
#endif

void kest_ground_sweep(KestGround *ground) {
    if (ground == NULL) {
        return;
    }
#if KEST_CHECKED
    if (ground->unasked != may_be_taken(ground)) {
        fprintf(stderr,
                "kest: this ground says %zu bytes may be taken unasked, and "
                "its ceiling leaves %zu\n",
                ground->unasked, may_be_taken(ground));
        abort();
    }
#endif
    size_t back = ground->sums.back;
    ground->counted.sweeps++;
    Plot **link = &ground->plots;
    Plot *plot = ground->plots;
    while (plot != NULL) {
        Plot *next = plot->next;
        uint64_t any = 0;
        uint32_t gone = 0;
        for (uint32_t word = 0; word * 64 < plot->places; word++) {
            uint64_t live = plot->used[word] & plot->marks[word];
            uint64_t dead = plot->used[word] & ~live;
            plot->marks[word] = 0;
            any |= live;
            if (dead == 0) {
                continue;
            }
            gone += count_set(dead);
            plot->used[word] = live;
            plot->kind_low[word] &= live;
            plot->kind_high[word] &= live;
            plot->short_of[word] &= live;
#if KEST_CHECKED
            for (; dead != 0; dead &= dead - 1) {
                size_t place = word * 64 + lowest_set(dead);
                POISON(plot->data + place * plot->stride, plot->stride);
            }
#endif
        }
        ground->sums.back += gone * plot->stride;
        // A plot nothing is in goes back to the host rather than being kept
        // for a program that may never ask again: a world that grew once and
        // shrank is a world whose memory the host should have back.
        if (any == 0) {
            *link = next;
            if (plot->listed_free) {
                Plot **free_link = &ground->free_plots[plot->width_index];
                while (*free_link != NULL && *free_link != plot) {
                    free_link = &(*free_link)->next_free;
                }
                if (*free_link == plot) {
                    *free_link = plot->next_free;
                }
            }
            forget_plot(ground, plot);
            plot_free(plot);
            ground->counted.plots_freed++;
        } else {
            joined_free(ground, plot);
            link = &plot->next;
        }
        plot = next;
    }
    ground->counted.reclaimed += ground->sums.back - back;
    ground->sums.walked = ground->sums.taken;
    look_again(ground);
#if KEST_CHECKED
    holds_together(ground, "a sweep");
#endif
}

void kest_ground_empty(KestGround *ground) {
    if (ground == NULL) {
        return;
    }
    Plot *plot = ground->plots;
    while (plot != NULL) {
        Plot *next = plot->next;
        forget_plot(ground, plot);
        plot_free(plot);
        plot = next;
    }
    ground->plots = NULL;
    for (size_t which = 0; which < WIDTH_COUNT; which++) {
        ground->free_plots[which] = NULL;
    }
    ground->sums = (KestGroundSums){0};
    // A ground with nothing on it has refused nobody. A host raises a ceiling
    // by what the last allocation asked for, and one raised by a number about
    // a heap that has gone is raised for nothing.
    ground->refused = 0;
    ground->refused_by_ceiling = false;
    for (uint32_t open = 0; open < ground->block_count; open++) {
        ground->blocks[open].count = 0;
    }
    ground->block_count = 0;
    look_again(ground);
}

void kest_ground_unmark(KestGround *ground) {
    if (ground == NULL) {
        return;
    }
    for (Plot *plot = ground->plots; plot != NULL; plot = plot->next) {
        memset(plot->marks, 0, sizeof(plot->marks));
    }
}

bool kest_ground_open(KestGround *ground) {
    if (ground == NULL) {
        return false;
    }
    if (ground->block_count == ground->block_room) {
        uint32_t bigger = ground->block_room == 0 ? 8 : ground->block_room * 2;
        struct Block *grown =
            realloc(ground->blocks, (size_t)bigger * sizeof(struct Block));
        if (grown == NULL) {
            ground->refused = (size_t)bigger * sizeof(struct Block);
            ground->refused_by_ceiling = false;
            return false;
        }
        memset(grown + ground->block_room, 0,
               (size_t)(bigger - ground->block_room) * sizeof(struct Block));
        /* Counted where the block is opened rather than here, which is only
           the list growing. */
        ground->blocks = grown;
        ground->block_room = bigger;
    }
    ground->blocks[ground->block_count].count = 0;
    ground->block_count++;
    ground->counted.blocks++;
    look_again(ground);
    return true;
}

void kest_ground_close(KestGround *ground) {
    if (ground == NULL || ground->block_count == 0) {
        return;
    }
    struct Block *block = &ground->blocks[--ground->block_count];
    for (size_t i = 0; i < block->count; i++) {
        Plot *plot = plot_holding(ground, block->took[i]);
        if (plot != NULL) {
            uint32_t place = place_of(plot, block->took[i]);
            plot->by[place] = 0;
            give_back(ground, plot, place);
            if (plot->width_index >= WIDTH_COUNT && plot->used[0] == 0) {
                // A wide plot holds one thing, so one gone is the whole of it.
                Plot **link = &ground->plots;
                while (*link != NULL && *link != plot) {
                    link = &(*link)->next;
                }
                if (*link == plot) {
                    *link = plot->next;
                }
                forget_plot(ground, plot);
                plot_free(plot);
            }
        }
    }
    block->count = 0;
    look_again(ground);
#if KEST_CHECKED
    holds_together(ground, "a block of working memory closing");
#endif
}

const void *kest_ground_next_taken(const KestGround *ground, uint32_t *block,
                                   size_t *which) {
    while (*block < ground->block_count) {
        const struct Block *open = &ground->blocks[*block];
        if (*which < open->count) {
            return open->took[(*which)++];
        }
        (*block)++;
        *which = 0;
    }
    return NULL;
}

void kest_ground_taken_by(KestGround *ground, uint32_t blocks) {
    ground->taken_by = blocks;
}

uint32_t kest_ground_block_of(const KestGround *ground, const void *at) {
    const Plot *plot = plot_holding(ground, at);
    return plot == NULL || plot->by == NULL ? 0 : plot->by[place_of(plot, at)];
}

const KestGroundSums *kest_ground_sums(const KestGround *ground) {
    return &ground->sums;
}

void kest_ground_cap(KestGround *ground, size_t bytes) {
    if (ground != NULL) {
        ground->ceiling = bytes == 0 ? SIZE_MAX : bytes;
        look_again(ground);
    }
}

size_t kest_ground_refused(const KestGround *ground) {
    return ground == NULL ? 0 : ground->refused;
}

bool kest_ground_refused_by_ceiling(const KestGround *ground) {
    return ground != NULL && ground->refused != 0 && ground->refused_by_ceiling;
}

void kest_ground_counted(const KestGround *ground, KestGroundCounts *into) {
    if (into == NULL) {
        return;
    }
    if (ground == NULL) {
        memset(into, 0, sizeof *into);
        return;
    }
    into->allocations = of_width(ground, WIDTH_COUNT);
    into->asked = ground->counted.asked;
    into->given = ground->counted.given_wide;
    for (uint32_t i = 0; i < WIDTH_COUNT; i++) {
        into->allocations += of_width(ground, i);
        into->given += of_width(ground, i) * WIDTHS[i];
    }
    into->grown = ground->counted.grown;
    into->sweeps = ground->counted.sweeps;
    into->reclaimed = ground->counted.reclaimed;
    into->plots_made = ground->counted.plots_made;
    into->plots_freed = ground->counted.plots_freed;
    into->blocks = ground->counted.blocks;
}
