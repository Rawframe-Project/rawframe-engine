// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The value every property has until something sets it: CSS's initial
// values, where it has the property.

#include "property.h"

static const muiLayoutStyle s_layoutDefaults = {
    .container = {.direction = mui_flexRow,
                  .wrap = mui_wrapNone,
                  .justify = mui_justifyStart,
                  .alignItems = mui_alignStretch,
                  .alignContent = mui_alignContentStretch},
    .item = {.shrink = 1.0f, .alignSelf = mui_alignAuto},
};

static const muiVisualStyle s_visualDefaults = {
    .radius = {{0.0f, 0.0f, mui_dimensionValue},
               {0.0f, 0.0f, mui_dimensionValue},
               {0.0f, 0.0f, mui_dimensionValue},
               {0.0f, 0.0f, mui_dimensionValue}},
    .borderColor = {{0.0f, 0.0f, 0.0f, 1.0f},
                    {0.0f, 0.0f, 0.0f, 1.0f},
                    {0.0f, 0.0f, 0.0f, 1.0f},
                    {0.0f, 0.0f, 0.0f, 1.0f}},
    .imageTint = {1.0f, 1.0f, 1.0f, 1.0f},
    .opacity = 1.0f,
    .scale = {1.0f, 1.0f, 0.5f, 0.5f},
};

const muiLayoutStyle* muiLayoutDefaults(void)
{
    return &s_layoutDefaults;
}

const muiVisualStyle* muiVisualDefaults(void)
{
    return &s_visualDefaults;
}

// CSS's medium size and normal weight, black, and the font's own line
// height.
static const muiTextStyle s_textDefaults = {
    .color = {0.0f, 0.0f, 0.0f, 1.0f},
    .size = {0.0f, 16.0f, mui_dimensionValue},
    .lineHeight = {0.0f, 0.0f, mui_dimensionAuto},
    .letterSpacing = {0.0f, 0.0f, mui_dimensionValue},
    .baselineShift = {0.0f, 0.0f, mui_dimensionValue},
    .weight = 400.0f,
    .slant = mui_slantNormal,
    .align = mui_textAlignStart,
    .wrap = mui_textWrap,
};

const muiTextStyle* muiTextDefaults(void)
{
    return &s_textDefaults;
}

muiTextStyle muiDefaultTextStyle(void)
{
    return s_textDefaults;
}

// Hit in full, blocking.
static const muiInteractionStyle s_interactionDefaults = {.hitMode = mui_hitAuto};

const muiInteractionStyle* muiInteractionDefaults(void)
{
    return &s_interactionDefaults;
}

muiInteractionStyle muiDefaultInteractionStyle(void)
{
    return s_interactionDefaults;
}
