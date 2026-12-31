// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The property table: a table of rows per group, following the
// muiProperty numbering within it, which static assertions tie to the
// tables' lengths; each row names its struct, layout's or visual's, and
// its place there.

#include "property.h"

#include "color.h"
#include "invariant.h"
#include "minmax.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

typedef uint8_t Kind;

enum
{
    // A muiDimension.
    kindDimension,
    // A float: finite, finite and at least 0, or from 0 to 1.
    kindFinite,
    kindLength,
    kindFraction,
    // An enumerator (int32_t, or uint32_t for bits), a uint8_t or a bool,
    // from low to high.
    kindEnum,
    // A muiColor.
    kindColor,
    // A muiGradient.
    kindGradient,
    // A Scale+Offset muiDimension of 0 or more.
    kindRadius,
    // A muiShadow.
    kindShadow,
    // A uint64_t host key: any value.
    kindKey,
    // A muiEdges of lengths.
    kindEdges,
    // A float from 1 to 1000: a font weight.
    kindWeight,
    // A muiDimension, automatic or Scale+Offset of 0 or more.
    kindAutoLength,
    // A Scale+Offset muiDimension, either part any finite number.
    kindSpacing,
};

typedef uint8_t Group;

enum
{
    groupLayout = mui_groupLayout,
    groupVisual = mui_groupVisual,
    groupText = mui_groupText,
    groupInteraction = mui_groupInteraction,
};

typedef struct Row
{
    uint16_t offset;
    // The field's size in bytes.
    uint8_t size;
    Kind kind;
    Group group;
    // For kindEnum, the values allowed.
    uint8_t low;
    uint8_t high;
} Row;

#define VISUAL(field, type, kind)                                                                  \
    {(uint16_t)offsetof(muiVisualStyle, field), (uint8_t)sizeof(type), kind, groupVisual, 0, 0}
#define TEXT(field, type, kind, low, high)                                                         \
    {(uint16_t)offsetof(muiTextStyle, field), (uint8_t)sizeof(type), kind, groupText, low, high}
#define INTERACTION(field, type, low, high)                                                        \
    {(uint16_t)offsetof(muiInteractionStyle, field),                                               \
     (uint8_t)sizeof(type),                                                                        \
     kindEnum,                                                                                     \
     groupInteraction,                                                                             \
     low,                                                                                          \
     high}
// The layout properties, one a row: its id, its field, how its value is
// checked and, for an enumerator, the values allowed. A container's
// alignment cannot be automatic.
#define LAYOUT_ROWS(ROW)                                                                           \
    ROW(mui_propertyWidth, sizing.width, kindDimension, 0, 0)                                      \
    ROW(mui_propertyHeight, sizing.height, kindDimension, 0, 0)                                    \
    ROW(mui_propertyMinWidth, sizing.minWidth, kindDimension, 0, 0)                                \
    ROW(mui_propertyMinHeight, sizing.minHeight, kindDimension, 0, 0)                              \
    ROW(mui_propertyMaxWidth, sizing.maxWidth, kindDimension, 0, 0)                                \
    ROW(mui_propertyMaxHeight, sizing.maxHeight, kindDimension, 0, 0)                              \
    ROW(mui_propertyAspectRatio, sizing.aspectRatio, kindLength, 0, 0)                             \
    ROW(mui_propertyFlexDirection, container.direction, kindEnum, mui_flexRow,                     \
        mui_flexColumnReverse)                                                                     \
    ROW(mui_propertyFlexWrap, container.wrap, kindEnum, mui_wrapNone, mui_wrapReverse)             \
    ROW(mui_propertyJustify, container.justify, kindEnum, mui_justifyStart,                        \
        mui_justifySpaceEvenly)                                                                    \
    ROW(mui_propertyAlignItems, container.alignItems, kindEnum, mui_alignStretch,                  \
        mui_alignBaseline)                                                                         \
    ROW(mui_propertyAlignContent, container.alignContent, kindEnum, mui_alignContentStretch,       \
        mui_alignContentSpaceEvenly)                                                               \
    ROW(mui_propertyRowGap, container.rowGap, kindLength, 0, 0)                                    \
    ROW(mui_propertyColumnGap, container.columnGap, kindLength, 0, 0)                              \
    ROW(mui_propertyGrow, item.grow, kindLength, 0, 0)                                             \
    ROW(mui_propertyShrink, item.shrink, kindLength, 0, 0)                                         \
    ROW(mui_propertyBasis, item.basis, kindDimension, 0, 0)                                        \
    ROW(mui_propertyAlignSelf, item.alignSelf, kindEnum, mui_alignAuto, mui_alignBaseline)         \
    ROW(mui_propertyMarginStart, margin.start, kindFinite, 0, 0)                                   \
    ROW(mui_propertyMarginEnd, margin.end, kindFinite, 0, 0)                                       \
    ROW(mui_propertyMarginTop, margin.top, kindFinite, 0, 0)                                       \
    ROW(mui_propertyMarginBottom, margin.bottom, kindFinite, 0, 0)                                 \
    ROW(mui_propertyMarginAuto, marginAuto, kindEnum, 0,                                           \
        mui_edgeStart | mui_edgeEnd | mui_edgeTop | mui_edgeBottom)                                \
    ROW(mui_propertyBorderStart, border.start, kindLength, 0, 0)                                   \
    ROW(mui_propertyBorderEnd, border.end, kindLength, 0, 0)                                       \
    ROW(mui_propertyBorderTop, border.top, kindLength, 0, 0)                                       \
    ROW(mui_propertyBorderBottom, border.bottom, kindLength, 0, 0)                                 \
    ROW(mui_propertyPaddingStart, padding.start, kindLength, 0, 0)                                 \
    ROW(mui_propertyPaddingEnd, padding.end, kindLength, 0, 0)                                     \
    ROW(mui_propertyPaddingTop, padding.top, kindLength, 0, 0)                                     \
    ROW(mui_propertyPaddingBottom, padding.bottom, kindLength, 0, 0)                               \
    ROW(mui_propertyPosition, placement.position, kindEnum, mui_positionFlow,                      \
        mui_positionAbsolute)                                                                      \
    ROW(mui_propertyInsetStart, placement.inset.start, kindDimension, 0, 0)                        \
    ROW(mui_propertyInsetEnd, placement.inset.end, kindDimension, 0, 0)                            \
    ROW(mui_propertyInsetTop, placement.inset.top, kindDimension, 0, 0)                            \
    ROW(mui_propertyInsetBottom, placement.inset.bottom, kindDimension, 0, 0)                      \
    ROW(mui_propertyAnchorX, placement.anchorX, kindFraction, 0, 0)                                \
    ROW(mui_propertyAnchorY, placement.anchorY, kindFraction, 0, 0)                                \
    ROW(mui_propertyTextDirection, textDirection, kindEnum, mui_inlineInherit,                     \
        mui_inlineRightToLeft)                                                                     \
    ROW(mui_propertyContent, content, kindEnum, mui_contentNone, mui_contentHost)                  \
    ROW(mui_propertyScrollAxes, scrollAxes, kindEnum, mui_scrollNone, mui_scrollBoth)              \
    ROW(mui_propertySafeArea, safeArea, kindEnum, 0,                                               \
        mui_edgeStart | mui_edgeEnd | mui_edgeTop | mui_edgeBottom)

#define LAYOUT_ROW(id, field, kind, low, high)                                                     \
    [id] = {(uint16_t)offsetof(muiLayoutStyle, field),                                             \
            (uint8_t)sizeof(((const muiLayoutStyle*)nullptr)->field),                              \
            kind,                                                                                  \
            groupLayout,                                                                           \
            low,                                                                                   \
            high},
static const Row s_layoutRows[] = {LAYOUT_ROWS(LAYOUT_ROW)};

// The layout properties of the kinds most writes are, from the same rows,
// so that a loop over one kind checks it without asking each its kind.
#define DIMENSION_BIT(id, field, kind, low, high)                                                  \
    | ((kind) == kindDimension ? MUI_PROPERTY_BIT(id) : 0)
#define LENGTH_BIT(id, field, kind, low, high) | ((kind) == kindLength ? MUI_PROPERTY_BIT(id) : 0)
#define ENUM_BIT(id, field, kind, low, high)   | ((kind) == kindEnum ? MUI_PROPERTY_BIT(id) : 0)
static const uint64_t s_dimensionBits = 0 LAYOUT_ROWS(DIMENSION_BIT);
static const uint64_t s_lengthBits = 0 LAYOUT_ROWS(LENGTH_BIT);
static const uint64_t s_enumBits = 0 LAYOUT_ROWS(ENUM_BIT);
#define IS_ONE_WORD(id, field, kind, low, high)                                                    \
    &&((kind) == kindDimension || sizeof(((const muiLayoutStyle*)nullptr)->field) == 4)
static_assert(true LAYOUT_ROWS(IS_ONE_WORD), "a layout number or enumerator is copied as a word");

static const Row s_visualRows[] = {
    VISUAL(background, muiColor, kindColor),
    VISUAL(gradient, muiGradient, kindGradient),
    VISUAL(radius.topStart, muiDimension, kindRadius),
    VISUAL(radius.topEnd, muiDimension, kindRadius),
    VISUAL(radius.bottomEnd, muiDimension, kindRadius),
    VISUAL(radius.bottomStart, muiDimension, kindRadius),
    VISUAL(borderColor.start, muiColor, kindColor),
    VISUAL(borderColor.end, muiColor, kindColor),
    VISUAL(borderColor.top, muiColor, kindColor),
    VISUAL(borderColor.bottom, muiColor, kindColor),
    VISUAL(outerShadow, muiShadow, kindShadow),
    VISUAL(innerShadow, muiShadow, kindShadow),
    VISUAL(image, uint64_t, kindKey),
    VISUAL(imageSlice, muiEdges, kindEdges),
    VISUAL(imageTint, muiColor, kindColor),
    VISUAL(opacity, float, kindFraction),
    {(uint16_t)offsetof(muiVisualStyle, clip), (uint8_t)sizeof(bool), kindEnum, groupVisual, 0, 1},
    VISUAL(scale.x, float, kindLength),
    VISUAL(scale.y, float, kindLength),
    VISUAL(scale.originX, float, kindFraction),
    VISUAL(scale.originY, float, kindFraction),
    {(uint16_t)offsetof(muiVisualStyle, imageMirrors), (uint8_t)sizeof(bool), kindEnum, groupVisual,
     0, 1},
    {(uint16_t)offsetof(muiVisualStyle, imageRepeatX), (uint8_t)sizeof(muiImageRepeat), kindEnum,
     groupVisual, mui_imageStretch, mui_imageSpace},
    {(uint16_t)offsetof(muiVisualStyle, imageRepeatY), (uint8_t)sizeof(muiImageRepeat), kindEnum,
     groupVisual, mui_imageStretch, mui_imageSpace},
};

static const Row s_textRows[] = {
    TEXT(color, muiColor, kindColor, 0, 0),
    TEXT(font, uint64_t, kindKey, 0, 0),
    TEXT(size, muiDimension, kindRadius, 0, 0),
    TEXT(lineHeight, muiDimension, kindAutoLength, 0, 0),
    TEXT(letterSpacing, muiDimension, kindSpacing, 0, 0),
    TEXT(weight, float, kindWeight, 0, 0),
    TEXT(slant, muiFontSlant, kindEnum, mui_slantNormal, mui_slantOblique),
    TEXT(align, muiTextAlign, kindEnum, mui_textAlignStart, mui_textAlignEnd),
    TEXT(wrap, muiTextWrap, kindEnum, mui_textWrap, mui_textNoWrap),
    TEXT(decoration, muiTextDecoration, kindEnum, 0,
         mui_decorationUnderline | mui_decorationOverline | mui_decorationLineThrough),
    TEXT(decorationColor, muiColor, kindColor, 0, 0),
    TEXT(baselineShift, muiDimension, kindSpacing, 0, 0),
    TEXT(synthesis, muiFontSynthesis, kindEnum, mui_synthesisAll, mui_synthesisNone),
};

static const Row s_interactionRows[] = {
    INTERACTION(hitMode, muiHitMode, mui_hitAuto, mui_hitNone),
    INTERACTION(passThrough, bool, 0, 1),
    INTERACTION(layer, muiLayerKind, mui_layerNone, mui_layerOverlay),
    INTERACTION(focusMode, muiFocusMode, mui_focusNone, mui_focusAll),
    INTERACTION(tabOrder, uint8_t, 0, 255),
    INTERACTION(drags, bool, 0, 1),
    // A mask: any value.
    {(uint16_t)offsetof(muiInteractionStyle, accepts), (uint8_t)sizeof(muiDropKinds), kindKey,
     groupInteraction, 0, 0},
    INTERACTION(exitLayout, muiExitLayout, mui_exitKeep, mui_exitPop),
};

typedef struct GroupRows
{
    const Row* rows;
    uint32_t count;
} GroupRows;

static const GroupRows s_groups[MUI_PROPERTY_GROUPS] = {
    {s_layoutRows, (uint32_t)(sizeof s_layoutRows / sizeof s_layoutRows[0])},
    {s_visualRows, (uint32_t)(sizeof s_visualRows / sizeof s_visualRows[0])},
    {s_textRows, (uint32_t)(sizeof s_textRows / sizeof s_textRows[0])},
    {s_interactionRows, (uint32_t)(sizeof s_interactionRows / sizeof s_interactionRows[0])},
};

static_assert(
    sizeof s_layoutRows / sizeof s_layoutRows[0] == mui_propertySafeArea + 1 &&
        sizeof s_visualRows / sizeof s_visualRows[0] == (mui_propertyImageRepeatY & 63) + 1 &&
        sizeof s_textRows / sizeof s_textRows[0] == (mui_propertyFontSynthesis & 63) + 1 &&
        sizeof s_interactionRows / sizeof s_interactionRows[0] == (mui_propertyExitLayout & 63) + 1,
    "one row per property");
static_assert(MUI_PROPERTY_GROUP(mui_propertyHitMode) == mui_groupInteraction &&
                  (mui_propertyHitMode & 63) == 0,
              "the interaction group starts at its first id");
static_assert(MUI_PROPERTY_GROUP(mui_propertyTextColor) == mui_groupText &&
                  (mui_propertyTextColor & 63) == 0,
              "the text group starts at its first id");
static_assert(MUI_PROPERTY_GROUP(mui_propertyBackground) == mui_groupVisual &&
                  (mui_propertyBackground & 63) == 0,
              "the visual group starts at its first id");
static_assert(sizeof(muiGradient) <= UINT8_MAX, "sizes fit a row");
static_assert(sizeof(bool) == 1, "a flag is one byte, as an enumerator");
static_assert(sizeof(muiShadow) <= sizeof(muiPropertyValue), "a moving value fits");
static_assert(sizeof(muiGradient) >= sizeof(muiShadow) && sizeof(muiGradient) >= sizeof(muiColor),
              "the largest field a token feeds is a gradient");
static_assert(sizeof(muiColor) == 4 * sizeof(float) && sizeof(muiShadow) == 8 * sizeof(float) &&
                  sizeof(muiEdges) == 4 * sizeof(float) &&
                  sizeof(muiGradientStop) == 5 * sizeof(float),
              "compared as floats alone");
static_assert(MUI_LAYOUT_PROPERTIES == (MUI_PROPERTY_BIT(mui_propertySafeArea) << 1) - 1 &&
                  MUI_VISUAL_PROPERTIES == (MUI_PROPERTY_BIT(mui_propertyImageRepeatY) << 1) - 1 &&
                  MUI_TEXT_PROPERTIES == (MUI_PROPERTY_BIT(mui_propertyFontSynthesis) << 1) - 1 &&
                  MUI_INTERACTION_PROPERTIES == (MUI_PROPERTY_BIT(mui_propertyExitLayout) << 1) - 1,
              "the masks name every property of their groups");

// A known property's row.
static const Row* RowOf(muiProperty property)
{
    return &s_groups[MUI_PROPERTY_GROUP(property)].rows[property & 63];
}

bool muiIsPropertyKnown(muiProperty property)
{
    // Read unsigned, so a negative id or one past the last group is
    // unknown rather than a group outside the table.
    return (uint32_t)property < MUI_PROPERTY_GROUPS * 64u &&
           (property & 63u) < s_groups[MUI_PROPERTY_GROUP(property)].count;
}

static const muiPropertyBits s_known = {{MUI_LAYOUT_PROPERTIES, MUI_VISUAL_PROPERTIES,
                                         MUI_TEXT_PROPERTIES, MUI_INTERACTION_PROPERTIES}};

bool muiIsGroupMaskKnown(muiPropertyGroup group, muiPropertyMask mask)
{
    return (uint32_t)group < MUI_PROPERTY_GROUPS && (mask & ~s_known.words[group]) == 0;
}

muiPropertyBits muiKnownProperties(void)
{
    return s_known;
}

// The struct of a group's values, found once per group by the loops over
// properties, so each property reads its own field at an offset.
static const unsigned char* GroupOf(muiConstValuesRef values, uint32_t group)
{
    return group == groupLayout   ? (const void*)values.layout
           : group == groupVisual ? (const void*)values.visual
           : group == groupText   ? (const void*)values.text
                                  : (const void*)values.interaction;
}

static unsigned char* MutableGroupOf(muiValuesRef values, uint32_t group)
{
    return group == groupLayout   ? (void*)values.layout
           : group == groupVisual ? (void*)values.visual
           : group == groupText   ? (void*)values.text
                                  : (void*)values.interaction;
}

static const void* At(muiConstValuesRef values, const Row* row)
{
    return GroupOf(values, row->group) + row->offset;
}

static void* AtMutable(muiValuesRef values, const Row* row)
{
    return MutableGroupOf(values, row->group) + row->offset;
}

static float NumberAt(const void* at)
{
    float value = 0.0f;
    memcpy(&value, at, sizeof value);
    return value;
}

static muiDimension DimensionAt(const void* at)
{
    muiDimension value = {0};
    memcpy(&value, at, sizeof value);
    return value;
}

MUI_NODISCARD static bool IsUnit(float value)
{
    return value >= 0.0f && value <= 1.0f;
}

// Finite: by comparison, which costs a few instructions where isfinite
// is tested bit by bit; a NaN fails it.
MUI_NODISCARD static bool IsFinite(float value)
{
    return fabsf(value) <= FLT_MAX;
}

MUI_NODISCARD static bool IsLength(float value)
{
    return value >= 0.0f && value <= FLT_MAX;
}

MUI_NODISCARD static bool IsColorValid(muiColor color)
{
    return IsUnit(color.r) && IsUnit(color.g) && IsUnit(color.b) && IsUnit(color.a);
}

MUI_NODISCARD static bool IsDimensionValid(muiDimension value)
{
    return (uint32_t)value.kind <= mui_dimensionValue && IsFinite(value.scale) &&
           IsFinite(value.offset);
}

// Whether a gradient names more stops than MUI_MAX_GRADIENT_STOPS.
MUI_NODISCARD static bool HasTooManyStops(const muiGradient* gradient)
{
    return gradient->kind != mui_gradientNone && gradient->stopCount > MUI_MAX_GRADIENT_STOPS;
}

// None with no stops, or a linear, radial or conic gradient with 2 or
// more stops in order from 0 to 1.
MUI_NODISCARD static bool IsGradientValid(const muiGradient* gradient)
{
    if (gradient->kind == mui_gradientNone)
    {
        return gradient->stopCount == 0;
    }
    if ((uint32_t)gradient->kind > mui_gradientConic || gradient->stopCount < 2 ||
        gradient->stopCount > MUI_MAX_GRADIENT_STOPS || !IsFinite(gradient->angle))
    {
        return false;
    }
    float previous = 0.0f;
    for (uint32_t i = 0; i < gradient->stopCount; i++)
    {
        const muiGradientStop* stop = &gradient->stops[i];
        if (!IsColorValid(stop->color) || !IsUnit(stop->position) || stop->position < previous)
        {
            return false;
        }
        previous = stop->position;
    }
    return true;
}

MUI_NODISCARD static bool IsShadowValid(const muiShadow* shadow)
{
    return IsColorValid(shadow->color) && IsFinite(shadow->offsetX) && IsFinite(shadow->offsetY) &&
           IsLength(shadow->blur) && IsFinite(shadow->spread);
}

// The visual kinds, which a struct of their own holds.
MUI_NODISCARD static bool IsCompoundValid(const void* at, const Row* row)
{
    switch (row->kind)
    {
    case kindColor:
    {
        muiColor color;
        memcpy(&color, at, sizeof color);
        return IsColorValid(color);
    }
    case kindGradient:
    {
        muiGradient gradient;
        memcpy(&gradient, at, sizeof gradient);
        return IsGradientValid(&gradient);
    }
    case kindShadow:
    {
        muiShadow shadow;
        memcpy(&shadow, at, sizeof shadow);
        return IsShadowValid(&shadow);
    }
    case kindEdges:
    {
        muiEdges edges;
        memcpy(&edges, at, sizeof edges);
        return IsLength(edges.start) && IsLength(edges.end) && IsLength(edges.top) &&
               IsLength(edges.bottom);
    }
    default:
        // A host key: any value.
        return true;
    }
}

// Whether an enumerator at at is within row's values. A wide one is read
// unsigned, so a negative one is out of range rather than below low.
MUI_NODISCARD static bool IsEnumValid(const void* at, const Row* row)
{
    uint32_t value = *(const uint8_t*)at;
    if (row->size == sizeof(uint32_t))
    {
        memcpy(&value, at, sizeof value);
    }
    return value >= row->low && value <= row->high;
}

// Whether the value at at is one the property of row allows.
MUI_NODISCARD static bool IsValid(const void* at, const Row* row)
{
    switch (row->kind)
    {
    case kindRadius:
    {
        // A corner has no automatic radius.
        muiDimension value = DimensionAt(at);
        return value.kind == mui_dimensionValue && IsLength(value.scale) && IsLength(value.offset);
    }
    case kindAutoLength:
    {
        muiDimension value = DimensionAt(at);
        return value.kind == mui_dimensionAuto
                   ? value.scale == 0.0f && value.offset == 0.0f
                   : value.kind == mui_dimensionValue && IsLength(value.scale) &&
                         IsLength(value.offset);
    }
    case kindSpacing:
    {
        muiDimension value = DimensionAt(at);
        return value.kind == mui_dimensionValue && IsFinite(value.scale) && IsFinite(value.offset);
    }
    case kindWeight:
    {
        float value = NumberAt(at);
        return value >= 1.0f && value <= 1000.0f;
    }
    case kindDimension:
        return IsDimensionValid(DimensionAt(at));
    case kindFinite:
        return IsFinite(NumberAt(at));
    case kindLength:
        return IsLength(NumberAt(at));
    case kindFraction:
        return IsUnit(NumberAt(at));
    case kindEnum:
        return IsEnumValid(at, row);
    default:
        return IsCompoundValid(at, row);
    }
}

// Whether the layout properties bits names have values they allow.
MUI_NODISCARD static bool IsLayoutValid(const unsigned char* base, uint64_t bits)
{
    for (uint64_t left = bits & s_dimensionBits; left != 0; left &= left - 1)
    {
        if (!IsDimensionValid(DimensionAt(base + s_layoutRows[muiLowestBit(left)].offset)))
        {
            return false;
        }
    }
    for (uint64_t left = bits & s_lengthBits; left != 0; left &= left - 1)
    {
        if (!IsLength(NumberAt(base + s_layoutRows[muiLowestBit(left)].offset)))
        {
            return false;
        }
    }
    for (uint64_t left = bits & s_enumBits; left != 0; left &= left - 1)
    {
        const Row* row = &s_layoutRows[muiLowestBit(left)];
        uint32_t value = 0;
        memcpy(&value, base + row->offset, sizeof value);
        if (value < row->low || value > row->high)
        {
            return false;
        }
    }
    uint64_t others = bits & ~(s_dimensionBits | s_lengthBits | s_enumBits);
    for (uint64_t left = others; left != 0; left &= left - 1)
    {
        const Row* row = &s_layoutRows[muiLowestBit(left)];
        if (!IsValid(base + row->offset, row))
        {
            return false;
        }
    }
    return true;
}

// Whether count floats at a and b are equal by value, as 0 and -0 are.
MUI_NODISCARD static bool AreFloatsEqual(const void* a, const void* b, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
    {
        float x = 0.0f;
        float y = 0.0f;
        memcpy(&x, (const float*)a + i, sizeof x);
        memcpy(&y, (const float*)b + i, sizeof y);
        if (x != y)
        {
            return false;
        }
    }
    return true;
}

MUI_NODISCARD static bool AreGradientsEqual(const muiGradient* a, const muiGradient* b)
{
    if (a->kind != b->kind || a->stopCount != b->stopCount || a->angle != b->angle)
    {
        return false;
    }
    for (uint32_t i = 0; i < a->stopCount && i < MUI_MAX_GRADIENT_STOPS; i++)
    {
        if (!AreFloatsEqual(&a->stops[i], &b->stops[i], sizeof(muiGradientStop) / sizeof(float)))
        {
            return false;
        }
    }
    return true;
}

MUI_NODISCARD static bool AreEqual(const void* a, const void* b, const Row* row)
{
    switch (row->kind)
    {
    case kindDimension:
    case kindRadius:
    case kindAutoLength:
    case kindSpacing:
    {
        // Compared by field: a dimension has padding bytes.
        muiDimension x = DimensionAt(a);
        muiDimension y = DimensionAt(b);
        return x.kind == y.kind && x.scale == y.scale && x.offset == y.offset;
    }
    case kindGradient:
    {
        muiGradient x;
        muiGradient y;
        memcpy(&x, a, sizeof x);
        memcpy(&y, b, sizeof y);
        return AreGradientsEqual(&x, &y);
    }
    case kindEnum:
    case kindKey:
        return memcmp(a, b, row->size) == 0;
    default:
        // A number, or a struct of floats alone.
        return AreFloatsEqual(a, b, row->size / (uint32_t)sizeof(float));
    }
}

bool muiArePropertiesValid(muiConstValuesRef values, muiPropertyBits properties)
{
    if (muiAnyProperty(muiWithout(properties, s_known)))
    {
        return false;
    }
    if (!IsLayoutValid((const unsigned char*)values.layout, properties.words[groupLayout]))
    {
        return false;
    }
    for (uint32_t group = groupLayout + 1; group < MUI_PROPERTY_GROUPS; group++)
    {
        const unsigned char* base = GroupOf(values, group);
        for (uint64_t left = properties.words[group]; left != 0; left &= left - 1)
        {
            const Row* row = &s_groups[group].rows[muiLowestBit(left)];
            if (!IsValid(base + row->offset, row))
            {
                return false;
            }
        }
    }
    return true;
}

muiResult muiPropertiesStatus(muiConstValuesRef values, muiPropertyBits properties)
{
    if (muiArePropertiesValid(values, properties))
    {
        return mui_success;
    }
    if (muiAnyProperty(muiWithout(properties, s_known)))
    {
        return mui_errorInvalid;
    }
    for (uint32_t group = 0; group < MUI_PROPERTY_GROUPS; group++)
    {
        const Row* rows = s_groups[group].rows;
        const unsigned char* base = GroupOf(values, group);
        for (uint64_t left = properties.words[group]; left != 0; left &= left - 1)
        {
            const Row* row = &rows[muiLowestBit(left)];
            muiGradient gradient;
            if (row->kind == kindGradient)
            {
                memcpy(&gradient, base + row->offset, sizeof gradient);
                if (HasTooManyStops(&gradient))
                {
                    return mui_errorLimit;
                }
            }
        }
    }
    return mui_errorInvalid;
}

// Copies the layout properties bits names: dimensions, then the numbers
// and enumerators, each one word, so that every copy compiles to moves.
static void ApplyLayout(unsigned char* to, const unsigned char* from, uint64_t bits)
{
    for (uint64_t left = bits & s_dimensionBits; left != 0; left &= left - 1)
    {
        uint32_t offset = s_layoutRows[muiLowestBit(left)].offset;
        memcpy(to + offset, from + offset, sizeof(muiDimension));
    }
    for (uint64_t left = bits & ~s_dimensionBits; left != 0; left &= left - 1)
    {
        uint32_t offset = s_layoutRows[muiLowestBit(left)].offset;
        memcpy(to + offset, from + offset, sizeof(uint32_t));
    }
}

void muiApplyProperties(muiValuesRef target, muiConstValuesRef source, muiPropertyBits properties)
{
    ApplyLayout((unsigned char*)target.layout, (const unsigned char*)source.layout,
                properties.words[groupLayout]);
    for (uint32_t group = groupLayout + 1; group < MUI_PROPERTY_GROUPS; group++)
    {
        unsigned char* to = MutableGroupOf(target, group);
        const unsigned char* from = GroupOf(source, group);
        for (uint64_t left = properties.words[group]; left != 0; left &= left - 1)
        {
            const Row* row = &s_groups[group].rows[muiLowestBit(left)];
            memcpy(to + row->offset, from + row->offset, row->size);
        }
    }
}

bool muiDoPropertiesDiffer(muiConstValuesRef a, muiConstValuesRef b, muiPropertyBits properties)
{
    for (uint32_t group = 0; group < MUI_PROPERTY_GROUPS; group++)
    {
        uint64_t left = properties.words[group];
        if (left == 0)
        {
            continue;
        }
        const Row* rows = s_groups[group].rows;
        const unsigned char* x = GroupOf(a, group);
        const unsigned char* y = GroupOf(b, group);
        for (; left != 0; left &= left - 1)
        {
            const Row* row = &rows[muiLowestBit(left)];
            if (!AreEqual(x + row->offset, y + row->offset, row))
            {
                return true;
            }
        }
    }
    return false;
}

// The channels of n lengths of 0 or more, or of n finite numbers.
static void ReadFloats(const void* at, uint32_t n, float out[])
{
    memcpy(out, at, n * sizeof(float));
}

static uint32_t ShadowChannels(const void* at, float out[MUI_MAX_CHANNELS])
{
    muiShadow shadow;
    memcpy(&shadow, at, sizeof shadow);
    muiColorToChannels(shadow.color, out);
    out[4] = shadow.offsetX;
    out[5] = shadow.offsetY;
    out[6] = shadow.blur;
    out[7] = shadow.spread;
    return 8;
}

uint32_t muiPropertyChannels(muiConstValuesRef values, muiProperty property,
                             float out[MUI_MAX_CHANNELS])
{
    const Row* row = RowOf(property);
    const void* at = At(values, row);
    switch (row->kind)
    {
    case kindDimension:
    case kindRadius:
    case kindAutoLength:
    case kindSpacing:
    {
        muiDimension value = DimensionAt(at);
        if (value.kind != mui_dimensionValue)
        {
            return 0;
        }
        out[0] = value.scale;
        out[1] = value.offset;
        return 2;
    }
    case kindFinite:
    case kindLength:
    case kindFraction:
    case kindWeight:
        ReadFloats(at, 1, out);
        return 1;
    case kindEdges:
        ReadFloats(at, 4, out);
        return 4;
    case kindColor:
    {
        muiColor color;
        memcpy(&color, at, sizeof color);
        muiColorToChannels(color, out);
        return 4;
    }
    case kindShadow:
        return ShadowChannels(at, out);
    default:
        return 0;
    }
}

static void SetShadow(void* at, const float channels[MUI_MAX_CHANNELS])
{
    const muiShadow shadow = {muiColorFromChannels(channels), channels[4], channels[5],
                              muiMax(channels[6], 0.0f), channels[7]};
    memcpy(at, &shadow, sizeof shadow);
}

void muiSetPropertyChannels(muiValuesRef values, muiProperty property,
                            const float channels[MUI_MAX_CHANNELS])
{
    const Row* row = RowOf(property);
    void* at = AtMutable(values, row);
    switch (row->kind)
    {
    case kindDimension:
    case kindSpacing:
    {
        const muiDimension value = {channels[0], channels[1], mui_dimensionValue};
        memcpy(at, &value, sizeof value);
        break;
    }
    case kindRadius:
    case kindAutoLength:
    {
        const muiDimension value = {muiMax(channels[0], 0.0f), muiMax(channels[1], 0.0f),
                                    mui_dimensionValue};
        memcpy(at, &value, sizeof value);
        break;
    }
    case kindLength:
    {
        // A spring can overshoot below 0.
        const float value = muiMax(channels[0], 0.0f);
        memcpy(at, &value, sizeof value);
        break;
    }
    case kindFraction:
    {
        const float value = muiMin(muiMax(channels[0], 0.0f), 1.0f);
        memcpy(at, &value, sizeof value);
        break;
    }
    case kindWeight:
    {
        const float value = muiMin(muiMax(channels[0], 1.0f), 1000.0f);
        memcpy(at, &value, sizeof value);
        break;
    }
    case kindFinite:
        memcpy(at, &channels[0], sizeof channels[0]);
        break;
    case kindEdges:
    {
        const muiEdges value = {muiMax(channels[0], 0.0f), muiMax(channels[1], 0.0f),
                                muiMax(channels[2], 0.0f), muiMax(channels[3], 0.0f)};
        memcpy(at, &value, sizeof value);
        break;
    }
    case kindColor:
    {
        const muiColor value = muiColorFromChannels(channels);
        memcpy(at, &value, sizeof value);
        break;
    }
    case kindShadow:
        SetShadow(at, channels);
        break;
    default:
        break;
    }
}

void muiReadPropertyValue(muiConstValuesRef values, muiProperty property, muiPropertyValue* out)
{
    const Row* row = RowOf(property);
    MUI_ASSERT(row->size <= sizeof out->bytes);
    memcpy(out->bytes, At(values, row), row->size);
}

void muiWritePropertyValue(muiValuesRef values, muiProperty property, const muiPropertyValue* value)
{
    const Row* row = RowOf(property);
    MUI_ASSERT(row->size <= sizeof value->bytes);
    memcpy(AtMutable(values, row), value->bytes, row->size);
}

muiTokenType muiPropertyTokenType(muiProperty property)
{
    switch (RowOf(property)->kind)
    {
    case kindColor:
        return mui_tokenColor;
    case kindFinite:
    case kindLength:
    case kindFraction:
    case kindWeight:
        return mui_tokenNumber;
    case kindDimension:
    case kindRadius:
    case kindAutoLength:
    case kindSpacing:
        return mui_tokenDimension;
    case kindShadow:
        return mui_tokenShadow;
    case kindGradient:
        return mui_tokenGradient;
    default:
        return 0;
    }
}

bool muiIsTokenValueValid(const muiTokenValue* value)
{
    switch (value->type)
    {
    case mui_tokenColor:
        return IsColorValid(value->color);
    case mui_tokenNumber:
        return IsFinite(value->number);
    case mui_tokenDimension:
        return IsDimensionValid(value->dimension);
    case mui_tokenShadow:
        return IsShadowValid(&value->shadow);
    case mui_tokenGradient:
        return IsGradientValid(&value->gradient);
    default:
        return false;
    }
}

muiResult muiTokenValueStatus(const muiTokenValue* value)
{
    if (muiIsTokenValueValid(value))
    {
        return mui_success;
    }
    return value->type == mui_tokenGradient && HasTooManyStops(&value->gradient) ? mui_errorLimit
                                                                                 : mui_errorInvalid;
}

// The bytes of a token's member, which have the size of the property's
// field for a property of the token's type.
static const void* MemberOf(const muiTokenValue* value)
{
    switch (value->type)
    {
    case mui_tokenColor:
        return &value->color;
    case mui_tokenNumber:
        return &value->number;
    case mui_tokenDimension:
        return &value->dimension;
    case mui_tokenShadow:
        return &value->shadow;
    default:
        return &value->gradient;
    }
}

bool muiApplyTokenValue(muiValuesRef values, muiProperty property, const muiTokenValue* value)
{
    const Row* row = RowOf(property);
    MUI_ASSERT(muiPropertyTokenType(property) == value->type);
    // Written, checked against the property's own rule, and put back when
    // the property does not allow it.
    unsigned char kept[sizeof(muiGradient)];
    void* at = AtMutable(values, row);
    memcpy(kept, at, row->size);
    memcpy(at, MemberOf(value), row->size);
    if (IsValid(at, row))
    {
        return true;
    }
    memcpy(at, kept, row->size);
    return false;
}
