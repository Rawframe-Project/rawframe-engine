// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The loop of CSS Flexbox section 9.7: distribute free space by the flex
// factors, clamp to the limits, freeze the items that violated a limit
// in the direction of the total violation, and repeat. Sums run in child
// order so the result is the same everywhere.

#include "flex_resolve.h"

#include "invariant.h"
#include "minmax.h"

#include <math.h>

static float Outer(const muiFlexItemState* item, float size)
{
    return size + item->marginMain;
}

// Freezes the inflexible children at their hypothetical size and gives
// the initial free space; false when that is every child.
MUI_NODISCARD static bool FreezeInflexible(const muiTree* tree, muiLayoutNode* nodes,
                                           uint32_t first, uint32_t count, float innerMain,
                                           bool growing, float* freeOut)
{
    float used = 0.0f;
    bool flexible = false;
    for (uint32_t c = first, i = 0; i < count; c = muiNextFlowChild(tree, nodes, c), i++)
    {
        muiFlexItemState* item = &nodes[c - 1].item;
        const muiFlexItem* flex = &nodes[c - 1].style.item;
        float factor = growing ? flex->grow : flex->shrink;
        item->frozen = factor == 0.0f || (growing && item->base > item->hypothetical) ||
                       (!growing && item->base < item->hypothetical);
        item->target = item->hypothetical;
        item->violation = 0;
        used += Outer(item, item->frozen ? item->target : item->base);
        flexible = flexible || !item->frozen;
    }
    *freeOut = innerMain - used;
    return flexible;
}

typedef struct FlexTotals
{
    // Free space left with the unfrozen children at their base size.
    float remaining;
    // The unfrozen children's flex factors (grow or shrink), and their
    // shrink factors scaled by their inner base size.
    float factors;
    float scaledShrink;
    bool anyUnfrozen;
} FlexTotals;

static FlexTotals SumUnfrozen(const muiTree* tree, const muiLayoutNode* nodes, uint32_t first,
                              uint32_t count, float innerMain, bool growing)
{
    FlexTotals totals = {.remaining = innerMain};
    for (uint32_t c = first, i = 0; i < count; c = muiNextFlowChild(tree, nodes, c), i++)
    {
        const muiFlexItemState* item = &nodes[c - 1].item;
        const muiFlexItem* flex = &nodes[c - 1].style.item;
        if (item->frozen)
        {
            totals.remaining -= Outer(item, item->target);
            continue;
        }
        totals.anyUnfrozen = true;
        totals.remaining -= Outer(item, item->base);
        totals.factors += growing ? flex->grow : flex->shrink;
        totals.scaledShrink += flex->shrink * item->innerBase;
    }
    return totals;
}

// The relative error a total violation may carry and still be zero: the
// clamps then cancel exactly, as browsers' fixed-point sums find.
static const float VIOLATION_SLACK = 1.0e-5f;

// Gives the unfrozen children their share of freeSpace, clamps them to
// their limits, and returns the total violation. A clamp within the
// error of the float sums violates nothing: the share lands on the
// limit, as browsers' fixed-point sums find.
static float Distribute(const muiTree* tree, muiLayoutNode* nodes, uint32_t first, uint32_t count,
                        float freeSpace, bool growing, const FlexTotals* totals)
{
    float violation = 0.0f;
    for (uint32_t c = first, i = 0; i < count; c = muiNextFlowChild(tree, nodes, c), i++)
    {
        muiFlexItemState* item = &nodes[c - 1].item;
        const muiFlexItem* flex = &nodes[c - 1].style.item;
        if (item->frozen)
        {
            continue;
        }
        float target = item->base;
        if (growing && totals->factors > 0.0f)
        {
            target = item->base + freeSpace * (flex->grow / totals->factors);
        }
        else if (!growing && totals->scaledShrink > 0.0f)
        {
            float ratio = flex->shrink * item->innerBase / totals->scaledShrink;
            target = item->base - fabsf(freeSpace) * ratio;
        }
        // The minimum wins over the maximum, as in CSS.
        float clamped = muiMax(item->minMain, muiMin(target, item->maxMain));
        float error = muiMax(fabsf(item->base), 1.0f) * VIOLATION_SLACK;
        item->violation = clamped > target + error ? 1 : (clamped < target - error ? -1 : 0);
        violation += clamped - target;
        item->target = clamped;
    }
    return violation;
}

// Freezes every unfrozen child when the total violation is zero, the
// ones raised to their minimum when it is positive, and the ones lowered
// to their maximum when it is negative. Returns whether it froze one.
MUI_NODISCARD static bool FreezeViolators(const muiTree* tree, muiLayoutNode* nodes, uint32_t first,
                                          uint32_t count, float violation)
{
    int8_t sign = violation > 0.0f ? 1 : (violation < 0.0f ? -1 : 0);
    bool froze = false;
    for (uint32_t c = first, i = 0; i < count; c = muiNextFlowChild(tree, nodes, c), i++)
    {
        muiFlexItemState* item = &nodes[c - 1].item;
        if (!item->frozen && (sign == 0 || item->violation == sign))
        {
            item->frozen = true;
            froze = true;
        }
    }
    return froze;
}

// The relative excess a line's float sum may carry and still fit.
static const float LINE_SLACK = 1.0e-5f;

uint32_t muiCollectLine(const muiTree* tree, const muiLayoutNode* nodes, uint32_t first,
                        float innerMain, float gap, bool wrap)
{
    uint32_t count = 0;
    float used = 0.0f;
    for (uint32_t c = first; c != 0; c = muiNextFlowChild(tree, nodes, c))
    {
        float outer = Outer(&nodes[c - 1].item, nodes[c - 1].item.hypothetical);
        float next = count == 0 ? outer : used + gap + outer;
        // Lengths that fit exactly can pass by a rounding of their float
        // sum (a line 59.95 long holding 19.95 and 40): only a real
        // excess breaks the line, as in Chrome's fixed-point layout.
        if (wrap && count > 0 && next > innerMain + muiMax(fabsf(innerMain), 1.0f) * LINE_SLACK)
        {
            break;
        }
        used = next;
        count++;
    }
    // A line holds at least its first item, so the lines after it move on.
    MUI_ASSERT(first == 0 || count != 0);
    return count;
}

void muiResolveFlexibleLengths(const muiTree* tree, muiLayoutNode* nodes, uint32_t first,
                               uint32_t count, float innerMain, float gaps)
{
    float available = innerMain - gaps;
    float hypotheticalSum = 0.0f;
    for (uint32_t c = first, i = 0; i < count; c = muiNextFlowChild(tree, nodes, c), i++)
    {
        hypotheticalSum += Outer(&nodes[c - 1].item, nodes[c - 1].item.hypothetical);
    }
    bool growing = hypotheticalSum < available;
    float initialFree = 0.0f;
    if (!FreezeInflexible(tree, nodes, first, count, available, growing, &initialFree))
    {
        return;
    }
    for (uint32_t passes = 0;; passes++)
    {
        // Each pass freezes a child, so the pass after the last of count
        // finds none unfrozen.
        MUI_ASSERT(passes <= count);
        FlexTotals totals = SumUnfrozen(tree, nodes, first, count, available, growing);
        if (!totals.anyUnfrozen)
        {
            return;
        }
        float freeSpace = totals.remaining;
        if (totals.factors < 1.0f)
        {
            float scaled = initialFree * totals.factors;
            if (fabsf(scaled) < fabsf(freeSpace))
            {
                freeSpace = scaled;
            }
        }
        float violation = Distribute(tree, nodes, first, count, freeSpace, growing, &totals);
        bool cancels = fabsf(violation) <= muiMax(fabsf(available), 1.0f) * VIOLATION_SLACK;
        // The loop ends because each pass freezes a child. A total past the
        // line's slack whose every clamp is within its child's own (a base
        // so large its float steps exceed the line) violates nothing, as
        // Distribute counts it, and freezes them all.
        if (!FreezeViolators(tree, nodes, first, count, cancels ? 0.0f : violation))
        {
            // A child is unfrozen, so freezing all of them freezes one.
            muiAssertCall(FreezeViolators(tree, nodes, first, count, 0.0f));
        }
    }
}

// Where overflowing content goes under safe alignment: to the writing
// mode's start (CSS Box Alignment), the far end of a reversed axis.
static float SafeLead(float freeSpace, bool reversed)
{
    return reversed ? muiMin(freeSpace, 0.0f) : 0.0f;
}

void muiJustifySpacing(muiJustify justify, float freeSpace, uint32_t count, bool reversed,
                       float* leadOut, float* betweenOut)
{
    float lead = 0.0f;
    float between = 0.0f;
    float positive = muiMax(freeSpace, 0.0f);
    switch (justify)
    {
    case mui_justifyEnd:
        lead = freeSpace;
        break;
    case mui_justifyCenter:
        lead = freeSpace / 2.0f;
        break;
    case mui_justifySpaceBetween:
        between = count > 1 ? positive / (float)(count - 1) : 0.0f;
        break;
    case mui_justifySpaceAround:
        // Overflow packs at the start: the distributed values fall back to
        // safe centring (CSS Box Alignment), which never pushes content
        // past the writing mode's start.
        between = count > 0 ? positive / (float)count : 0.0f;
        lead = between / 2.0f + SafeLead(freeSpace, reversed);
        break;
    case mui_justifySpaceEvenly:
        between = positive / (float)(count + 1);
        lead = between + SafeLead(freeSpace, reversed);
        break;
    default:
        break;
    }
    *leadOut = lead;
    *betweenOut = between;
}

void muiAlignContentSpacing(muiAlignContent align, float freeSpace, uint32_t count, bool reversed,
                            float* leadOut, float* betweenOut, float* growOut)
{
    float lead = 0.0f;
    float between = 0.0f;
    float grow = 0.0f;
    float positive = muiMax(freeSpace, 0.0f);
    switch (align)
    {
    case mui_alignContentStretch:
        grow = count > 0 ? positive / (float)count : 0.0f;
        break;
    case mui_alignContentEnd:
        lead = freeSpace;
        break;
    case mui_alignContentCenter:
        lead = freeSpace / 2.0f;
        break;
    case mui_alignContentSpaceBetween:
        between = count > 1 ? positive / (float)(count - 1) : 0.0f;
        break;
    case mui_alignContentSpaceAround:
        between = count > 0 ? positive / (float)count : 0.0f;
        lead = between / 2.0f + SafeLead(freeSpace, reversed);
        break;
    case mui_alignContentSpaceEvenly:
        between = positive / (float)(count + 1);
        lead = between + SafeLead(freeSpace, reversed);
        break;
    default:
        break;
    }
    *leadOut = lead;
    *betweenOut = between;
    *growOut = grow;
}
