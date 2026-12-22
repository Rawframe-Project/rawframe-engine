// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "cover_step.h"

#include "appearance.h"
#include "cover.h"
#include "elementary.h"
#include "force.h"
#include "space.h"

#include <math.h>
#include <string.h>

// The most a particle hides at its middle: past it the depth, the
// logarithm of what it lets through, has no end.
#define MAX_HIDDEN 0.99f

// The least radius a disc is drawn with, in cells. A smaller one is
// widened to it and thinned as its area grew, so what it hides in all
// stays close to true wherever it stands between the cells.
#define LEAST_RADIUS 1.5f

// The cells of a side the body leaves free: the border, which stays empty
// so that a clamped sample outside reads 0; the widening of the smallest
// discs; and the corner's rounding to a whole cell.
#define FREE_CELLS 7

// The share of a smaller cell's map a body fits before the map takes that
// cell: a body whose size sways about a step's edge keeps its cell.
#define SHRINK_SHARE 0.8

// The least and the largest size steps: edges of 2^-20 and 2^130, past
// what any body needs.
#define LEAST_STEP   (-80)
#define LARGEST_STEP 520

// Whether the light has a direction: away from it, and the map's two
// edges, unit vectors at right angles that turn with it without a jump but
// where it passes through the horizon (Duff et al., "Building an
// Orthonormal Basis, Revisited", 2017, about Y). In binary64 throughout: a
// place put together again from its parts along them is off by their
// rounding times its distance from the world's origin.
MVFX_NODISCARD static bool FrameOf(const mvfxInstance* instance, const mvfxCoverDef* def,
                                   double axes[3][3])
{
    double to[3];
    double square = 0.0;
    for (int32_t k = 0; k < 3; ++k)
    {
        to[k] = (double)(def->directionParameter < 0
                             ? def->direction[k]
                             : instance->parameters[def->directionParameter][k]);
        // A binary32 number's square neither overflows nor vanishes here.
        square += to[k] * to[k];
    }
    if (!(square > 0.0) || !isfinite(square))
    {
        return false;
    }
    double length = sqrt(square);
    for (int32_t k = 0; k < 3; ++k)
    {
        to[k] /= length;
    }
    // The axis Y, then Z and X in its cycle.
    double n = to[1];
    double p = to[2];
    double q = to[0];
    double sign = n >= 0.0 ? 1.0 : -1.0;
    double a = -1.0 / (sign + n);
    double b = p * q * a;
    axes[0][2] = 1.0 + sign * p * p * a;
    axes[0][0] = sign * b;
    axes[0][1] = -sign * p;
    axes[1][2] = b;
    axes[1][0] = sign + q * q * a;
    axes[1][1] = -q;
    for (int32_t k = 0; k < 3; ++k)
    {
        axes[2][k] = -to[k];
    }
    return true;
}

// The optical depth at the middle of a particle hiding a share of the
// light behind it.
static float DepthOf(float hidden)
{
    float held = hidden < MAX_HIDDEN ? hidden : MAX_HIDDEN;
    return held > 0.0f ? (float)-mvfxLogDouble(1.0 - (double)held) : 0.0f;
}

// An emitter's particles as discs in the light's frame. A disc is as wide
// as the mean of the particle's width and height.
static void DiscsOf(const mvfxInstance* instance, int32_t emitter, const double axes[3][3],
                    mvfxCoverDisc* discs)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    int32_t count = instance->emitters[emitter].count;
    const float* places[3];
    for (int32_t k = 0; k < 3; ++k)
    {
        places[k] =
            mvfxAttributeArray(instance, emitter, (mvfxAttribute)(mvfx_attributePositionX + k));
    }
    mvfxSpaceMap map = mvfxSpaceMapAt(instance, emitter, mvfx_spaceWorld, &instance->to);
    for (int32_t first = 0; first < count; first += MVFX_APPEARANCE_RUN)
    {
        int32_t run[MVFX_APPEARANCE_RUN];
        float ages[MVFX_APPEARANCE_RUN];
        float sizes[MVFX_APPEARANCE_RUN][4];
        float colors[MVFX_APPEARANCE_RUN][4];
        int32_t n = count - first < MVFX_APPEARANCE_RUN ? count - first : MVFX_APPEARANCE_RUN;
        for (int32_t j = 0; j < n; ++j)
        {
            run[j] = first + j;
        }
        mvfxNormalizedAges(instance, emitter, run, n, ages);
        mvfxSizesOf(instance, emitter, run, n, ages, sizes);
        mvfxColorsOf(instance, emitter, run, n, ages, colors);
        for (int32_t j = 0; j < n; ++j)
        {
            float p[3] = {places[0][first + j], places[1][first + j], places[2][first + j]};
            double world[3];
            mvfxUnmapPoint(&map, p, world);
            mvfxCoverDisc* disc = &discs[first + j];
            for (int32_t k = 0; k < 3; ++k)
            {
                const double* axis = axes[k];
                disc->at[k] = world[0] * axis[0] + world[1] * axis[1] + world[2] * axis[2];
            }
            float width = 0.25f * (fabsf(sizes[j][0]) + fabsf(sizes[j][1])) / map.sigma;
            bool finite = isfinite(disc->at[0]) && isfinite(disc->at[1]) && isfinite(disc->at[2]) &&
                          isfinite(width);
            disc->radius = finite ? width : -1.0f;
            disc->depth = DepthOf(colors[j][3] * compiled->coverOpacity);
        }
    }
}

// The edge of a cell of a size step.
static double EdgeOf(int32_t step)
{
    static const double quarters[4] = {1.0, 0x1.306fe0a31b715p+0, 0x1.6a09e667f3bcdp+0,
                                       0x1.ae89f995ad3adp+0};
    int32_t quarter = ((step % 4) + 4) % 4;
    return ldexp(quarters[quarter], (step - quarter) / 4);
}

// The least size step whose cell is at least an edge.
static int32_t StepOf(double edge)
{
    int exponent = 0;
    (void)frexp(edge, &exponent);
    int32_t step = 4 * (int32_t)(exponent - 1);
    while (EdgeOf(step) < edge)
    {
        step += 1;
    }
    return step < LEAST_STEP ? LEAST_STEP : step > LARGEST_STEP ? LARGEST_STEP : step;
}

// Fits a cover's frame around the discs; false for none. The cell grows as
// soon as the body needs it to and shrinks late (SHRINK_SHARE), and the
// corner moves by whole cells of a lattice fixed in the world, so a body at
// rest keeps its map whatever moves inside it.
MVFX_NODISCARD static bool FitFrame(mvfxCoverState* state, int32_t size, int64_t count)
{
    double low[3] = {HUGE_VAL, HUGE_VAL, HUGE_VAL};
    double high[3] = {-HUGE_VAL, -HUGE_VAL, -HUGE_VAL};
    for (int64_t i = 0; i < count; ++i)
    {
        const mvfxCoverDisc* disc = &state->discs[i];
        for (int32_t k = 0; disc->radius >= 0.0f && k < 3; ++k)
        {
            double reach = k < 2 && disc->depth > 0.0f ? (double)disc->radius : 0.0;
            low[k] = fmin(low[k], disc->at[k] - reach);
            high[k] = fmax(high[k], disc->at[k] + reach);
        }
    }
    if (!(low[0] <= high[0]))
    {
        return false;
    }
    double span = fmax(high[0] - low[0], high[1] - low[1]);
    double farthest = fmax(fmax(fabs(low[0]), fabs(high[0])), fmax(fabs(low[1]), fabs(high[1])));
    // A cell far below the places' own rounding would have no lattice.
    double least = fmax(farthest * 0x1p-40, 0x1p-20);
    double edge = fmax(span / (double)(size - FREE_CELLS), least);
    int32_t needed = StepOf(edge);
    int32_t smaller = StepOf(edge / SHRINK_SHARE);
    int32_t held = state->sizeStep;
    state->sizeStep = held == MVFX_COVER_NO_SIZE || held < needed ? needed
                      : smaller < held                            ? smaller
                                                                  : held;
    double cells = EdgeOf(-state->sizeStep);
    for (int32_t k = 0; k < 2; ++k)
    {
        double middle = 0.5 * low[k] + 0.5 * high[k];
        state->corner[k] = floor(middle * cells) - 0.5 * (double)size;
    }
    state->nearest = low[2];
    state->length = high[2] - low[2];
    return true;
}

// A disc on the map: its middle in cells from the corner, its radius's
// square's inverse, the units it adds at its middle, the slice before it
// and its share of the way to the next.
typedef struct Drawn
{
    float x;
    float y;
    float radius;
    float inverse;
    float units;
    int32_t slice;
    float share;
} Drawn;

// What a disc's place is taken with: the cells in a length, the corner,
// and the slices from the nearest particle on in a length.
typedef struct Grid
{
    double cells;
    double corner[2];
    double nearest;
    double slices;
    int32_t lastSlice;
} Grid;

static Grid GridOf(const mvfxCoverState* state, const mvfxCoverDef* def)
{
    // The cell's inverse is its size step's opposite's edge.
    return (Grid){
        .cells = EdgeOf(-state->sizeStep),
        .corner = {state->corner[0], state->corner[1]},
        .nearest = state->nearest,
        .slices = state->length > 0.0 ? (double)(def->slices - 1) / state->length : 0.0,
        .lastSlice = def->slices - 1,
    };
}

static Drawn DrawnOf(const Grid* grid, const mvfxCoverDisc* disc)
{
    float radius = (float)((double)disc->radius * grid->cells);
    float wide = radius > LEAST_RADIUS ? radius : LEAST_RADIUS;
    float inverse = 1.0f / (wide * wide);
    Drawn drawn = {
        .x = (float)(disc->at[0] * grid->cells - grid->corner[0]),
        .y = (float)(disc->at[1] * grid->cells - grid->corner[1]),
        .radius = wide,
        .inverse = inverse,
        // Thinned by its area's share where it was widened.
        .units = disc->depth * (radius * radius * inverse) * MVFX_COVER_UNITS,
    };
    float along = (float)((disc->at[2] - grid->nearest) * grid->slices);
    // The last slice is after its last pair, its share then 1; a product
    // rounded past it is held to it.
    along = along < (float)grid->lastSlice ? along : (float)grid->lastSlice;
    int32_t slice = (int32_t)along;
    drawn.slice = slice < grid->lastSlice - 1 ? slice : grid->lastSlice - 1;
    drawn.share = along - (float)drawn.slice;
    return drawn;
}

// The units a disc adds to a cell of a column, of a row whose square
// distance from its middle is dy2: most at its middle, falling with the
// square of the distance to none at its edge, as the way through a ball
// nearly does.
static inline int32_t UnitsOf(const Drawn* drawn, int32_t column, float dy2)
{
    float dx = (float)column + 0.5f - drawn->x;
    float share = 1.0f - (dx * dx + dy2) * drawn->inverse;
    share = share > 0.0f ? share : 0.0f;
    return (int32_t)(share * drawn->units + 0.5f);
}

// The square distance of a row's middle from a disc's.
static inline float RowOf(const Drawn* drawn, int32_t row)
{
    float dy = (float)row + 0.5f - drawn->y;
    return dy * dy;
}

// A cell's units with more added, held to the ceiling. One particle adds
// far fewer than what is left above it.
static inline uint32_t Held(uint32_t units, int32_t more)
{
    // Both far below 2^31: signed, which compares in one step everywhere.
    int32_t sum = (int32_t)units + more;
    return (uint32_t)(sum < MVFX_COVER_CEILING ? sum : MVFX_COVER_CEILING);
}

// The cells along one edge within a reach of a disc's middle; the frame
// keeps them within the border.
static void CellsWithin(float middle, float reach, int32_t size, int32_t* first, int32_t* last)
{
    *first = (int32_t)fmaxf(middle - reach, 1.0f);
    *last = (int32_t)fminf(middle + reach, (float)(size - 2));
}

// The cells of a row drawn together, which the compiler can vectorize; a
// map's side is a multiple of it.
#define LANES 4

// Adds a disc's units to LANES cells of a row in its two slices, from a
// column on: cells past its edge take none.
static inline void DrawLanes(uint32_t* restrict before, uint32_t* restrict after, int32_t column,
                             float dy2, const Drawn* drawn)
{
    for (int32_t k = 0; k < LANES; ++k)
    {
        int32_t units = UnitsOf(drawn, column + k, dy2);
        int32_t farther = (int32_t)((float)units * drawn->share);
        before[k] = Held(before[k], units - farther);
        after[k] = Held(after[k], farther);
    }
}

// Adds a disc to the slice before it and the one after, by its share of
// the way between them: each row's cells from its edge to its edge.
static void Draw(uint32_t* map, int32_t size, const Drawn* drawn)
{
    int32_t rows[2];
    int32_t columns[2];
    CellsWithin(drawn->y, drawn->radius, size, &rows[0], &rows[1]);
    CellsWithin(drawn->x, drawn->radius, size, &columns[0], &columns[1]);
    int64_t slice = (int64_t)size * size;
    uint32_t* before = map + slice * drawn->slice;
    uint32_t* after = before + slice;
    for (int32_t row = rows[0]; row <= rows[1]; ++row)
    {
        float dy2 = RowOf(drawn, row);
        for (int32_t column = columns[0] / LANES * LANES; column <= columns[1]; column += LANES)
        {
            int64_t at = (int64_t)row * size + column;
            DrawLanes(before + at, after + at, column, dy2, drawn);
        }
    }
}

// Each slice's cells with all nearer the light added.
static void SumSlices(uint32_t* map, const mvfxCoverDef* def)
{
    int64_t slice = (int64_t)def->size * def->size;
    for (int64_t i = slice; i < slice * def->slices; ++i)
    {
        map[i] = Held(map[i], (int32_t)map[i - slice]);
    }
}

// The depth between a disc and the light: at each of its two slices all
// that is nearer and half the slice's own, taken by its share of the way
// between them, less half of its own disc, which is exactly what it finds
// of itself there.
static float CoverAt(const uint32_t* map, int32_t size, const Drawn* drawn)
{
    float x = drawn->x - 0.5f;
    float y = drawn->y - 0.5f;
    if (!(x >= 0.0f && y >= 0.0f && x < (float)(size - 1) && y < (float)(size - 1)))
    {
        return 0.0f;
    }
    int32_t column = (int32_t)x;
    int32_t row = (int32_t)y;
    float across = x - (float)column;
    float down = y - (float)row;
    int64_t slice = (int64_t)size * size;
    float sum = 0.0f;
    for (int32_t corner = 0; corner < 4; ++corner)
    {
        int32_t right = corner & 1;
        int32_t below = corner >> 1;
        const uint32_t* at =
            map + slice * drawn->slice + (int64_t)(row + below) * size + column + right;
        float nearer = drawn->slice > 0 ? (float)*(at - slice) : 0.0f;
        float depth = 0.5f * ((1.0f - drawn->share) * nearer + (float)*at +
                              drawn->share * (float)*(at + slice));
        float own = 0.5f * (float)UnitsOf(drawn, column + right, RowOf(drawn, row + below));
        float weight = (right == 1 ? across : 1.0f - across) * (below == 1 ? down : 1.0f - down);
        sum += weight * (depth - own);
    }
    return fmaxf(sum, 0.0f) / MVFX_COVER_UNITS;
}

// Fills cover c's map from the discs in its room.
static void FillMap(mvfxCoverState* state, const mvfxCoverDef* def, int64_t count)
{
    Grid grid = GridOf(state, def);
    memset(state->map, 0,
           (size_t)def->size * (size_t)def->size * (size_t)def->slices * sizeof(uint32_t));
    for (int64_t i = 0; i < count; ++i)
    {
        const mvfxCoverDisc* disc = &state->discs[i];
        if (disc->radius >= 0.0f && disc->depth > 0.0f)
        {
            Drawn drawn = DrawnOf(&grid, disc);
            Draw(state->map, def->size, &drawn);
        }
    }
    SumSlices(state->map, def);
}

static void StepCover(mvfxInstance* instance, int32_t c)
{
    const mvfxEffect* effect = instance->effect;
    const mvfxCoverDef* def = &effect->covers[c];
    mvfxCoverState* state = &instance->covers[c];
    bool lit = FrameOf(instance, def, state->axes);
    int64_t count = 0;
    for (int32_t e = 0; e < effect->emitterCount; ++e)
    {
        if (lit && mvfxIsInCover(&effect->emitters[e], c))
        {
            DiscsOf(instance, e, state->axes, state->discs + count);
            count += instance->emitters[e].count;
        }
    }
    state->filled = lit && FitFrame(state, def->size, count);
    if (state->filled)
    {
        FillMap(state, def, count);
    }
    else
    {
        mvfxResetCover(state);
    }
    Grid grid = state->filled ? GridOf(state, def) : (Grid){0};
    const mvfxCoverDisc* disc = state->discs;
    for (int32_t e = 0; e < effect->emitterCount; ++e)
    {
        if (!mvfxIsInCover(&effect->emitters[e], c))
        {
            continue;
        }
        float* covers = mvfxAttributeArray(instance, e, (mvfxAttribute)(mvfx_attributeCover + c));
        for (int32_t i = 0; i < instance->emitters[e].count; ++i)
        {
            covers[i] = 0.0f;
            if (state->filled && disc[i].radius >= 0.0f)
            {
                Drawn drawn = DrawnOf(&grid, &disc[i]);
                covers[i] = CoverAt(state->map, def->size, &drawn);
            }
        }
        disc += lit ? instance->emitters[e].count : 0;
    }
}

void mvfxStepCovers(mvfxInstance* instance)
{
    for (int32_t c = 0; c < instance->effect->coverCount; ++c)
    {
        StepCover(instance, c);
    }
}

double mvfxCoverCell(const mvfxCoverState* state)
{
    return EdgeOf(state->sizeStep);
}
