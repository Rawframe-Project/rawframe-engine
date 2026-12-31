// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// CSS Flexbox section 9.2 for one item: the constraint it is sized
// under, its flex base size, its automatic minimum and its contribution
// to a container sized by its content; and whether a row's final pass may
// place its items as its measure sized them.

#include "flex_item.h"

#include <math.h>

// The child's main size measured from its content under mode; with
// contentOnly, its own limits and ratio left out.
static float ContentMain(const muiFlexFrame* frame, uint32_t child, muiMeasureMode mode,
                         muiMeasureAxis cross, bool contentOnly)
{
    muiSizingInput input = muiFlexChildInput(frame, (muiMeasureAxis){0.0f, mode}, cross);
    input.contentOnly = contentOnly;
    input.contentOnlyHeight = contentOnly && !frame->row;
    return muiFlexMainOf(frame, frame->solver->solve(frame->solver, child, &input, false));
}

// The base an item with an aspect ratio and a `content` basis takes from
// its cross size (section 9.2.3 B), its content left to its automatic
// minimum: an exact cross size, or in a column the width it fits, as in
// Chrome; with ownLeft, the width its content fits within its width
// limits, the height its style gives left out as the basis says.
static float RatioBase(const muiFlexFrame* frame, uint32_t child, muiMeasureMode mode,
                       muiMeasureAxis cross, bool ownLeft)
{
    float ratio = frame->solver->nodes[child - 1].style.sizing.aspectRatio;
    float size = cross.size;
    if (cross.mode != mui_measureExact)
    {
        muiSizingInput input = muiFlexChildInput(frame, (muiMeasureAxis){0.0f, mode}, cross);
        input.contentOnly = ownLeft;
        input.contentOnlyHeight = ownLeft && !frame->row;
        size = muiFlexCrossOf(frame, frame->solver->solve(frame->solver, child, &input, false));
    }
    if (cross.mode != mui_measureExact && ownLeft)
    {
        const muiLayoutStyle* style = &frame->solver->nodes[child - 1].style;
        const muiFlexItemState* item = &frame->solver->nodes[child - 1].item;
        const muiEdges padding = muiFlexChildPadding(frame, style);
        size = muiClampSize(size, item->minCross, item->maxCross,
                            muiBoxSum(&padding, style, !frame->row));
    }
    return frame->row ? size * ratio : size / ratio;
}

// A base from content (section 9.2.3 E): its content's size, its own
// limits left out, asked apart only when it has some, the answer then
// differing; through its aspect ratio from its cross size instead where
// RatioBase says.
static float ContentBase(const muiFlexFrame* frame, uint32_t child, const muiAxisSizing* main,
                         muiMeasureMode mode, muiMeasureAxis cross)
{
    float ratio = frame->solver->nodes[child - 1].style.sizing.aspectRatio;
    if (ratio > 0.0f && !main->definite && (!frame->row || cross.mode == mui_measureExact))
    {
        return RatioBase(frame, child, mode, cross, false);
    }
    if (ratio > 0.0f && !frame->row)
    {
        // A column's `content` basis over a height its style gives.
        return RatioBase(frame, child, mode, cross, true);
    }
    bool limited = !main->minimumAuto || main->maximum < INFINITY;
    if (!limited || ratio <= 0.0f)
    {
        return ContentMain(frame, child, mode, cross, limited);
    }
    // A row's ratio item may pass its own width limits, which clamp its
    // hypothetical size, not its base (section 9.2.3 E): its content's
    // width, held by its height limits through the ratio (as Chrome and
    // Firefox).
    const muiFlexItemState* item = &frame->solver->nodes[child - 1].item;
    const muiLayoutStyle* style = &frame->solver->nodes[child - 1].style;
    const muiEdges padding = muiFlexChildPadding(frame, style);
    float least = muiMax(item->minCross, muiBoxSum(&padding, style, false));
    return muiMin(muiMax(ContentMain(frame, child, mode, cross, true), least * ratio),
                  muiMax(item->maxCross, least) * ratio);
}

// A row sizing its content, its height definite only through stretching
// in rows no style fixes, carries no minimum through a stretched item's
// ratio, nor through a percentage height of the item's, which that height
// would resolve (as Chrome, which sizes content before heights). Asked its
// min-content width, as for its own automatic minimum, it carries one
// through an automatic height stretched to its line, and so it does
// whenever the item's own height at its base does not reach the line: a
// sibling or a row above gave the line, which does not hang on the item
// (as Chrome and Firefox).
MUI_NODISCARD static bool LooseMinimum(const muiFlexFrame* frame, uint32_t child,
                                       muiMeasureAxis cross)
{
    const muiSizing* sizing = &frame->solver->nodes[child - 1].style.sizing;
    bool loose =
        frame->row && frame->mainIn.mode != mui_measureExact && frame->crossLoose &&
        !muiResolveAxis(sizing, false, -1.0f).definite &&
        (frame->mainIn.mode == mui_measureMaxContent || sizing->height.kind != mui_dimensionAuto);
    if (!loose || sizing->aspectRatio <= 0.0f || cross.mode != mui_measureExact ||
        sizing->height.kind != mui_dimensionAuto)
    {
        return loose;
    }
    const muiFlexItemState* state = &frame->solver->nodes[child - 1].item;
    muiSizingInput input = muiFlexChildInput(frame, muiExact(state->base),
                                             (muiMeasureAxis){0.0f, mui_measureMaxContent});
    return frame->solver->solve(frame->solver, child, &input, false).height >= cross.size - 0.01f;
}

// Whether a column item's content counts as one line for its automatic
// minimum: a wrapping column without a ratio whose maximum height is a
// percentage, which does not break its lines there (as Chrome and
// Firefox) but caps the content after.
MUI_NODISCARD static bool OneLineMinimum(const muiFlexFrame* frame, const muiLayoutStyle* own)
{
    bool column = own->container.direction == mui_flexColumn ||
                  own->container.direction == mui_flexColumnReverse;
    return !frame->row && column && own->container.wrap != mui_wrapNone &&
           own->sizing.aspectRatio <= 0.0f && own->sizing.maxHeight.kind != mui_dimensionAuto &&
           own->sizing.maxHeight.scale != 0.0f;
}

float muiFlexAutomaticMinimum(const muiFlexFrame* frame, uint32_t child, const muiAxisSizing* main,
                              muiMeasureAxis cross)
{
    // A scroll container's is 0 (section 4.5): it shrinks and scrolls.
    if (frame->solver->nodes[child - 1].style.scrollAxes != mui_scrollNone)
    {
        return 0.0f;
    }
    // A row's ratio item counts its content's own answer, the ratio and
    // its limits applied below (as Chrome). A column's ratio item that
    // wraps as a column breaks its lines at the ratio's height, as when
    // its height is automatic (as Chrome and Firefox).
    const muiLayoutStyle* own = &frame->solver->nodes[child - 1].style;
    float ratio = own->sizing.aspectRatio;
    float content = 0.0f;
    if (ratio <= 0.0f && own->content != mui_contentHost &&
        muiTreeAt(frame->solver->tree, child)->links.firstChild == 0)
    {
        // An empty leaf's min-content size is its padding and border within
        // its limits, as the solver sizes a leaf (src/solve.c): not asked.
        const muiEdges padding = muiFlexChildPadding(frame, own);
        float box = muiBoxSum(&padding, own, frame->row);
        content = muiClampSize(0.0f + box, main->minimum, main->maximum, box);
    }
    else
    {
        muiSizingInput probe =
            muiFlexChildInput(frame, (muiMeasureAxis){0.0f, mui_measureMinContent}, cross);
        probe.contentOnly = ratio > 0.0f && frame->row;
        probe.parentHeight = OneLineMinimum(frame, own) ? -1.0f : probe.parentHeight;
        probe.ratioLines = ratio > 0.0f && !frame->row && own->container.wrap != mui_wrapNone &&
                           (own->container.direction == mui_flexColumn ||
                            own->container.direction == mui_flexColumnReverse);
        content = muiFlexMainOf(frame, frame->solver->solve(frame->solver, child, &probe, false));
    }
    bool loose = LooseMinimum(frame, child, cross);
    if (ratio > 0.0f && cross.mode == mui_measureExact && !loose)
    {
        content = muiMax(content, frame->row ? cross.size * ratio : cross.size / ratio);
    }
    else if (ratio > 0.0f && !frame->row)
    {
        // In a column, the width its content fits through the ratio.
        muiSizingInput input =
            muiFlexChildInput(frame, (muiMeasureAxis){0.0f, mui_measureMaxContent}, cross);
        input.contentOnly = true;
        input.contentOnlyHeight = true;
        content = muiMax(content,
                         frame->solver->solve(frame->solver, child, &input, false).width / ratio);
    }
    if (ratio > 0.0f)
    {
        // Floored by its cross minimum through the ratio (section 4.5),
        // padding and border among it, and capped by its cross maximum so
        // too, no lower than that floor: in a row only while its cross
        // size is not definite, as in Chrome.
        const muiFlexItemState* item = &frame->solver->nodes[child - 1].item;
        const muiLayoutStyle* style = &frame->solver->nodes[child - 1].style;
        const muiEdges padding = muiFlexChildPadding(frame, style);
        float floor = muiMax(item->minCross, muiBoxSum(&padding, style, !frame->row));
        float scale = frame->row ? ratio : 1.0f / ratio;
        bool capped = !frame->row || cross.mode != mui_measureExact;
        float cap = capped ? muiMax(item->maxCross, floor) * scale : INFINITY;
        content = muiMin(muiMax(content, floor * scale), cap);
    }
    content = muiMin(content, main->maximum);
    if (main->definite)
    {
        content = muiMin(content, muiMin(main->size, main->maximum));
    }
    return content;
}

float muiFlexMinContribution(const muiFlexFrame* frame, uint32_t child)
{
    const muiLayoutNode* layout = &frame->solver->nodes[child - 1];
    const muiLayoutStyle* style = &layout->style;
    muiAxisSizing main = muiResolveAxis(&style->sizing, frame->row, frame->extentMain);
    muiAxisSizing cross = muiResolveAxis(&style->sizing, !frame->row, frame->extentCross);
    muiMeasureAxis crossConstraint = muiFlexCrossConstraint(frame, style, &cross, true);
    const muiEdges padding = muiFlexChildPadding(frame, style);
    float size = main.definite
                     ? main.size
                     : ContentMain(frame, child, mui_measureMinContent, crossConstraint, false);
    return muiClampSize(size, layout->item.minMain, layout->item.maxMain,
                        muiBoxSum(&padding, style, frame->row)) +
           layout->item.marginMain;
}

// A wrapping column asked its max-content width breaks its lines at its
// items' heights at the widths they take, against which percentages
// inside them resolve (as Chrome): an item whose width is not definite is
// measured at that width first. Its min-content width is its widest
// item's, whatever its lines. Refits says whether FittedCross measures
// the item at that width.
MUI_NODISCARD static bool Refits(const muiFlexFrame* frame, const muiAxisSizing* cross,
                                 muiMeasureAxis constraint)
{
    return !frame->row && frame->multiLine && !cross->definite &&
           constraint.mode == mui_measureMaxContent;
}

static muiMeasureAxis FittedCross(const muiFlexFrame* frame, uint32_t child,
                                  const muiAxisSizing* cross, muiMeasureAxis constraint)
{
    if (!Refits(frame, cross, constraint))
    {
        return constraint;
    }
    muiSizingInput probe =
        muiFlexChildInput(frame, (muiMeasureAxis){0.0f, mui_measureMaxContent}, constraint);
    return muiExact(frame->solver->solve(frame->solver, child, &probe, false).width);
}

// Section 9.9.3 as Chrome reads it: a single-line row asked its width
// counts a stretched ratio child of definite width with its automatic
// minimum through the row's own height where its style gives one, not
// the height the row is laid out at (a column that flexed it), as Chrome
// sizes a box's width before its height.
static muiMeasureAxis OwnLineCross(const muiFlexFrame* frame, uint32_t child,
                                   const muiAxisSizing* cross, muiMeasureAxis constraint)
{
    const muiLayoutStyle* style = &frame->solver->nodes[child - 1].style;
    const muiAxisSizing* own = &frame->crossLimits;
    if (!frame->row || frame->mainIn.mode == mui_measureExact || frame->multiLine ||
        !own->definite || style->sizing.aspectRatio <= 0.0f ||
        !muiIsDefinite(style->sizing.width, frame->extentMain) || !muiFlexIsStretched(frame, style))
    {
        return constraint;
    }
    float inner =
        muiClampSize(own->size, own->minimum, own->maximum, frame->boxCross) - frame->boxCross;
    const muiEdges padding = muiFlexChildPadding(frame, style);
    muiEdges margins = muiMarginsOf(style, frame->rtl);
    float line = muiMax(inner - muiEdgeSum(&margins, false), 0.0f);
    return muiExact(
        muiClampSize(line, cross->minimum, cross->maximum, muiBoxSum(&padding, style, false)));
}

// muiFlexCrossConstraint for a child whose padding with its border, and
// margins, are known on the cross axis.
static muiMeasureAxis CrossConstraint(const muiFlexFrame* frame, const muiLayoutStyle* child,
                                      const muiAxisSizing* cross, float boxCross, float margin,
                                      bool stretch)
{
    if (cross->definite)
    {
        return muiExact(muiClampSize(cross->size, cross->minimum, cross->maximum, boxCross));
    }
    if (frame->crossIn.mode == mui_measureExact)
    {
        float space = muiMax(frame->innerCross - margin, 0.0f);
        // Only a single line's size is known before the lines are.
        if (stretch && !frame->multiLine && frame->extentCross >= 0.0f &&
            muiFlexIsStretched(frame, child))
        {
            float line = muiMax(frame->extentCross - margin, 0.0f);
            return muiExact(muiClampSize(line, cross->minimum, cross->maximum, boxCross));
        }
        return (muiMeasureAxis){space, mui_measureAtMost};
    }
    if (frame->crossIn.mode == mui_measureAtMost)
    {
        float space = frame->crossIn.size - frame->boxCross - margin;
        return (muiMeasureAxis){muiMax(space, 0.0f), mui_measureAtMost};
    }
    // A height's min-content size is its max-content one (CSS Sizing 3):
    // a row asked it lays its items out at theirs.
    muiMeasureMode mode = frame->row && frame->crossIn.mode == mui_measureMinContent
                              ? mui_measureMaxContent
                              : frame->crossIn.mode;
    return (muiMeasureAxis){0.0f, mode};
}

// What an item of a given basis adds to a container sized by its content:
// its size, no further from the basis than it may flex, and that size
// alone on a line.
static float GivenBasisSize(const muiFlexFrame* frame, uint32_t child, const muiAxisSizing* main,
                            muiMeasureMode mode, muiMeasureAxis crossConstraint, float* aloneOut)
{
    const muiLayoutStyle* style = &frame->solver->nodes[child - 1].style;
    const muiFlexItemState* item = &frame->solver->nodes[child - 1].item;
    float size =
        main->definite ? main->size : ContentMain(frame, child, mode, crossConstraint, false);
    float alone = size;
    if (!(frame->multiLine && mode == mui_measureMinContent))
    {
        alone = style->item.shrink == 0.0f ? muiMax(size, item->base) : size;
        size = style->item.grow == 0.0f ? muiMin(alone, item->base) : alone;
        size = style->item.shrink == 0.0f ? muiMax(size, item->base) : size;
        if (!main->definite && frame->multiLine)
        {
            // Content alone on a line counts its narrowest, as a wrapping
            // row's max-content size is never under its min-content one.
            float narrowest =
                ContentMain(frame, child, mui_measureMinContent, crossConstraint, false);
            alone = muiMax(size, narrowest);
        }
    }
    *aloneOut = alone;
    return size;
}

float muiFlexPrepareItem(const muiFlexFrame* frame, uint32_t child, float* aloneOut)
{
    muiLayoutNode* layout = &frame->solver->nodes[child - 1];
    const muiLayoutStyle* style = &layout->style;
    muiFlexItemState* item = &layout->item;
    muiAxisSizing main = muiResolveAxis(&style->sizing, frame->row, frame->extentMain);
    muiAxisSizing cross = muiResolveAxis(&style->sizing, !frame->row, frame->extentCross);
    const muiEdges padding = muiFlexChildPadding(frame, style);
    float boxMain = muiBoxSum(&padding, style, frame->row);
    muiEdges margins = muiMarginsOf(style, frame->rtl);
    float marginCross = muiEdgeSum(&margins, !frame->row);
    muiMeasureAxis crossConstraint = CrossConstraint(
        frame, style, &cross, muiBoxSum(&padding, style, !frame->row), marginCross, true);
    bool refitted = Refits(frame, &cross, crossConstraint);
    crossConstraint = FittedCross(frame, child, &cross, crossConstraint);
    *item = (muiFlexItemState){
        .marginMain = muiEdgeSum(&margins, frame->row),
        .marginCross = marginCross,
        .maxMain = main.maximum,
        .minCross = cross.minimum,
        .maxCross = cross.maximum,
    };
    float base = 0.0f;
    bool fromContent = false;
    bool basisGiven = muiResolveDimension(style->item.basis, frame->extentMain, &base);
    muiMeasureMode mode =
        frame->mainIn.mode == mui_measureMinContent ? mui_measureMinContent : mui_measureMaxContent;
    if (!basisGiven)
    {
        // A definite cross size gives the base through the aspect ratio
        // (section 9.2.3 B) when the child is sized with an exact cross
        // size and an automatic main one. In a column of no definite
        // height a basis that cannot resolve is `content` (section 7.2.3),
        // ignoring the height, as in Chrome; a row resolves it once its
        // width is known and sizes by the width before.
        fromContent =
            !main.definite || (!frame->row && style->item.basis.kind != mui_dimensionAuto);
        base = fromContent ? ContentBase(frame, child, &main, mode, crossConstraint) : main.size;
    }
    item->base = muiMax(base, boxMain);
    item->innerBase = item->base - boxMain;
    float minimum = main.minimum;
    if (main.minimumAuto && (fromContent || (!basisGiven && !refitted)) &&
        style->sizing.aspectRatio <= 0.0f)
    {
        // A base from content is never below its automatic minimum, nor is
        // one from a definite size, which caps it (section 4.5): it
        // therefore only matters if the line shrinks, which asks it at the
        // cross constraint before FittedCross (one refitted is asked now).
        // One through an aspect ratio may be below.
        item->minimumPending = true;
        minimum = 0.0f;
    }
    else if (main.minimumAuto)
    {
        minimum = muiFlexAutomaticMinimum(frame, child, &main,
                                          OwnLineCross(frame, child, &cross, crossConstraint));
    }
    item->minMain = muiMax(minimum, boxMain);
    item->hypothetical = muiClampSize(item->base, item->minMain, item->maxMain, boxMain);
    *aloneOut = item->hypothetical + item->marginMain;
    if (!basisGiven || !frame->row || frame->mainIn.mode == mui_measureExact)
    {
        return *aloneOut;
    }
    float alone = 0.0f;
    float size = GivenBasisSize(frame, child, &main, mode, crossConstraint, &alone);
    *aloneOut = muiClampSize(alone, item->minMain, item->maxMain, boxMain) + item->marginMain;
    return muiClampSize(size, item->minMain, item->maxMain, boxMain) + item->marginMain;
}

muiMeasureAxis muiFlexCrossConstraint(const muiFlexFrame* frame, const muiLayoutStyle* child,
                                      const muiAxisSizing* cross, bool stretch)
{
    const muiEdges padding = muiFlexChildPadding(frame, child);
    float boxCross = muiBoxSum(&padding, child, !frame->row);
    muiEdges margins = muiMarginsOf(child, frame->rtl);
    float margin = muiEdgeSum(&margins, !frame->row);
    return CrossConstraint(frame, child, cross, boxCross, margin, stretch);
}

void muiFlexResolvePendingMinimums(const muiFlexFrame* frame, uint32_t first, uint32_t count)
{
    for (uint32_t c = first, i = 0; i < count;
         c = muiNextFlowChild(frame->solver->tree, frame->solver->nodes, c), i++)
    {
        muiLayoutNode* layout = &frame->solver->nodes[c - 1];
        muiFlexItemState* item = &layout->item;
        if (!item->minimumPending)
        {
            continue;
        }
        const muiLayoutStyle* style = &layout->style;
        muiAxisSizing main = muiResolveAxis(&style->sizing, frame->row, frame->extentMain);
        muiAxisSizing cross = muiResolveAxis(&style->sizing, !frame->row, frame->extentCross);
        muiMeasureAxis crossConstraint = muiFlexCrossConstraint(frame, style, &cross, true);
        float minimum = muiFlexAutomaticMinimum(frame, c, &main, crossConstraint);
        const muiEdges padding = muiFlexChildPadding(frame, style);
        item->minMain = muiMax(minimum, muiBoxSum(&padding, style, frame->row));
        item->minimumPending = false;
        // A base from content or a definite size is never below the
        // minimum, so the hypothetical size stands.
    }
}

// Whether an item's height is a length its style gives: the measure and
// the final pass size it the same, at the width the measure gave it, so
// what lies inside it resolves against the same size in both.
MUI_NODISCARD static bool IsHeightFixed(const muiLayoutStyle* style)
{
    const muiSizing* sizing = &style->sizing;
    return sizing->height.kind == mui_dimensionValue && sizing->height.scale == 0.0f &&
           sizing->minHeight.kind == mui_dimensionAuto &&
           sizing->maxHeight.kind == mui_dimensionAuto && sizing->aspectRatio == 0.0f;
}

// muiScaledBelow for a row's measure that a final pass may follow: none
// of its children sizes itself from the row's extents, and none below
// them from a definite size above, except inside an item of a fixed
// height (IsHeightFixed).
MUI_NODISCARD static bool ScaledItems(const muiSolver* solver, uint32_t node)
{
    if (!muiScaledBelow(solver->tree, solver->nodes, node))
    {
        return false;
    }
    for (uint32_t c = muiTreeAt(solver->tree, node)->links.firstChild; c != 0;
         c = muiTreeAt(solver->tree, c)->links.next)
    {
        const muiLayoutStyle* style = &solver->nodes[c - 1].style;
        const muiSizing* sizing = &style->sizing;
        if (muiIsScaled(sizing->width) || muiIsScaled(sizing->height) ||
            muiIsScaled(sizing->minWidth) || muiIsScaled(sizing->maxWidth) ||
            muiIsScaled(sizing->minHeight) || muiIsScaled(sizing->maxHeight) ||
            muiIsScaled(style->item.basis) || sizing->aspectRatio != 0.0f ||
            (!IsHeightFixed(style) && muiScaledBelow(solver->tree, solver->nodes, c)))
        {
            return true;
        }
    }
    return false;
}

// Whether a run sizes a single-line row at an exact width and an open
// height, nothing below it sizing itself from a definite size above it
// (ScaledItems): its items' states then serve a final pass at that width
// and the inner height it found (muiFlexFramed).
bool muiFlexFrameable(const muiFlexFrame* frame, const muiSizingInput* fitted)
{
    return frame->row && !frame->multiLine && !frame->ratioHeight &&
           fitted->width.mode == mui_measureExact && fitted->height.mode != mui_measureExact &&
           !fitted->contentOnly && !fitted->ratioPercent && !fitted->ratioLines &&
           frame->style->sizing.aspectRatio == 0.0f && !ScaledItems(frame->solver, frame->node);
}

// Whether a final pass may place the items as the row's last run, a
// measure muiFlexFrameable, sized them, which the pass would size the
// same: at the same width, direction and inner height, every item a leaf
// whose height has no limits or one of a fixed height (IsHeightFixed),
// not stretched to the line, and every answer its cache holds fits the
// line. Of the queries the pass asks, only the items' heights differ
// from the measure's: at most the line's space instead of open, which an
// answer that fits it answers the same, as the measure function's
// contract says (muiMeasureFunction).
bool muiFlexFramed(const muiFlexFrame* frame, const muiSizingInput* input)
{
    const muiSolver* solver = frame->solver;
    const muiLayoutCache* cache = &solver->nodes[frame->node - 1].cache;
    if (!cache->framed || frame->mainIn.mode != mui_measureExact ||
        frame->crossIn.mode != mui_measureExact || frame->mainIn.size != cache->framedWidth ||
        frame->innerCross != cache->framedCross || input->rtl != cache->framedRtl ||
        input->contentOnly || input->ratioPercent || input->ratioLines)
    {
        return false;
    }
    for (uint32_t c = muiFirstFlowChild(solver->tree, solver->nodes, frame->node); c != 0;
         c = muiNextFlowChild(solver->tree, solver->nodes, c))
    {
        const muiLayoutNode* child = &solver->nodes[c - 1];
        const muiSizing* sizing = &child->style.sizing;
        if ((muiTreeAt(solver->tree, c)->links.firstChild != 0 && !IsHeightFixed(&child->style)) ||
            child->cache.replaced || sizing->minHeight.kind != mui_dimensionAuto ||
            sizing->maxHeight.kind != mui_dimensionAuto || muiFlexIsStretched(frame, &child->style))
        {
            return false;
        }
        for (int i = 0; i < MUI_CACHE_ENTRIES; i++)
        {
            const muiCacheEntry* entry = &child->cache.entries[i];
            if (entry->valid && entry->size.height + child->item.marginCross > frame->innerCross)
            {
                return false;
            }
        }
    }
    return true;
}
