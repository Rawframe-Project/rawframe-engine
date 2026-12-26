// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The core's checks of features and limits, generated from the
// contract in generated/capabilities.c.

#ifndef MAUL_RHI_SRC_CAPABILITIES_CORE_H
#define MAUL_RHI_SRC_CAPABILITIES_CORE_H

#include "maul-rhi/pipeline.h"
#include "maul-rhi/surface.h"

// Whether every feature asked for is granted.
MRHI_NODISCARD bool mrhiFeaturesWithin(const mrhiFeatures* asked, const mrhiFeatures* granted);

// Whether every limit asked for is within the grant: at most it, or at
// least it for a limit that is better lower (the alignments).
MRHI_NODISCARD bool mrhiLimitsWithin(const mrhiLimits* asked, const mrhiLimits* granted);

// Whether every limit that is better lower (the alignments) is a power
// of two, as WebGPU requires of an adapter's limits and a device's.
MRHI_NODISCARD bool mrhiAlignmentsValid(const mrhiLimits* limits);

// The diagnostic code naming the limit at a field's offset in
// mrhiLimits (offsetof); 0 for a limit no call is refused at.
mrhiDiagnosticCode mrhiLimitDiagnostic(size_t field);

// Clears the features a driver's API cannot grant: the rows the
// contract classes absent-rejected.
void mrhiMaskFeatures(mrhiFeatures* features, mrhiDriverKind driver);

// Whether the build answers present times: not one for the web, where the
// browser paces presentation and reports nothing whatever the driver, so
// that no adapter grants present_timing there and the core's present time
// calls compile down to their refusals; unless the test driver, which
// grants it as its adapter says, is built.
#if defined(__wasm__) && !defined(MAUL_RHI_TEST_DRIVER)
#define MRHI_PRESENT_TIMES false
#else
#define MRHI_PRESENT_TIMES true
#endif

// Whether the build can make heaps, and share textures with another process
// or device: not one for the web, where WebGPU has neither. No adapter grants
// the features there, a program's own driver's neither, so no such object
// exists; the calls keep their refusals and the rest compiles away.
#define MRHI_HEAPS           MRHI_PRESENT_TIMES
#define MRHI_SHARED_TEXTURES MRHI_PRESENT_TIMES

// The formats the contract lists, in order.
#define MRHI_KNOWN_FORMATS 70
extern const mrhiFormat mrhiKnownFormats[MRHI_KNOWN_FORMATS];

// Whether a value is a format the contract lists.
MRHI_NODISCARD bool mrhiIsFormatKnown(mrhiFormat format);

// Whether a surface color's format, primaries, transfer and range are
// each one the contract lists.
MRHI_NODISCARD static inline bool mrhiIsSurfaceColorKnown(const mrhiSurfaceColor* color)
{
    return mrhiIsFormatKnown(color->format) &&
           (uint32_t)color->primaries <= mrhi_primariesDisplayP3 &&
           (uint32_t)color->transfer <= mrhi_transferPq &&
           (uint32_t)color->range <= mrhi_rangeExtended;
}

// Whether a surface color is 8-bit sRGB in Rec. 709 of standard range.
MRHI_NODISCARD static inline bool mrhiIsSurfaceColorSrgb8(const mrhiSurfaceColor* color)
{
    return (color->format == mrhi_formatRgba8Unorm || color->format == mrhi_formatBgra8Unorm) &&
           color->primaries == mrhi_primariesBt709 && color->transfer == mrhi_transferSrgb &&
           color->range == mrhi_rangeStandard;
}

// Whether surface caps meet the floors every presenting surface has:
// 8-bit sRGB in Rec. 709 among its colors, of which at most
// MRHI_SURFACE_COLORS are read; FIFO; opaque alpha; render target usage;
// and sRGB through twin views or twin images.
MRHI_NODISCARD static inline bool mrhiSurfaceCapsMeetFloors(const mrhiSurfaceCaps* caps)
{
    bool srgb8 = false;
    for (uint32_t i = 0; i < caps->colorCount && i < MRHI_SURFACE_COLORS; ++i)
    {
        srgb8 = srgb8 || mrhiIsSurfaceColorSrgb8(&caps->colors[i]);
    }
    return srgb8 && (caps->presentModes & mrhi_presentFifoBit) != 0 &&
           (caps->alphaModes & mrhi_alphaOpaqueBit) != 0 &&
           (caps->usages & mrhi_textureRenderTarget) != 0 && (caps->twinViews || caps->twinImages);
}

// What every adapter can do with a format: WebGPU's guaranteed
// capabilities; nothing for the compressed families.
mrhiFormatCaps mrhiFloorFormatCaps(mrhiFormat format);

// Whether the feature a format's family needs is granted; true for a
// format without a family.
MRHI_NODISCARD bool mrhiFormatFamilyGranted(mrhiFormat format, const mrhiFeatures* features);

// What a color format is as a render target: its channels, the scalar
// type of the outputs that write it, its bytes per sample and their
// alignment toward the color bytes limit, and whether WebGPU resolves its
// samples. All zero for other formats.
typedef struct mrhiFormatTarget
{
    uint8_t channels;
    mrhiScalarType scalar;
    uint8_t bytes;
    uint8_t alignment;
    bool resolves;
} mrhiFormatTarget;

mrhiFormatTarget mrhiGetFormatTarget(mrhiFormat format);

// What a vertex format feeds: the scalar type of the inputs it suits,
// its components, and its bytes. All zero for no format.
typedef struct mrhiVertexLayout
{
    mrhiScalarType scalar;
    uint8_t components;
    uint8_t bytes;
} mrhiVertexLayout;

mrhiVertexLayout mrhiGetVertexLayout(mrhiVertexFormat format);

// A format's block in texels: 1 by 1 but for the compressed families.
typedef struct mrhiFormatBlock
{
    uint32_t width;
    uint32_t height;
} mrhiFormatBlock;

mrhiFormatBlock mrhiGetFormatBlock(mrhiFormat format);

// What a texel copy moves of a format's aspect (mrhi_aspectAll for a
// color format, depth or stencil only for a depth format): the bytes of
// one block, and whether the aspect may be copied from and to, as
// WebGPU allows. All zero for an aspect that is never copied.
typedef struct mrhiFormatCopy
{
    uint8_t bytes;
    bool source;
    bool destination;
} mrhiFormatCopy;

mrhiFormatCopy mrhiGetFormatCopy(mrhiFormat format, mrhiTextureAspect aspect);

// The sRGB or linear twin of a format, the one reinterpretation a view
// may make, or mrhi_formatNone.
mrhiFormat mrhiFormatSrgbPair(mrhiFormat format);

// Whether a format has a depth aspect, and a stencil aspect.
MRHI_NODISCARD bool mrhiFormatHasDepth(mrhiFormat format);
MRHI_NODISCARD bool mrhiFormatHasStencil(mrhiFormat format);

// A known format's position in mrhiKnownFormats, or MRHI_KNOWN_FORMATS.
uint32_t mrhiFormatIndex(mrhiFormat format);

// Whether every capability asked for is granted.
MRHI_NODISCARD bool mrhiFormatCapsWithin(const mrhiFormatCaps* asked,
                                         const mrhiFormatCaps* granted);

// The bits of each bitflags type the contract lists.
extern const mrhiBufferUsage mrhiBufferUsageKnown;
extern const mrhiTextureUsage mrhiTextureUsageKnown;
extern const mrhiPresentModes mrhiPresentModesKnown;
extern const mrhiAlphaModes mrhiAlphaModesKnown;
extern const mrhiShaderStages mrhiShaderStagesKnown;
extern const mrhiShaderBuiltins mrhiShaderBuiltinsKnown;
extern const mrhiShaderHeapUses mrhiShaderHeapUsesKnown;
extern const mrhiColorWrites mrhiColorWritesKnown;

#endif // MAUL_RHI_SRC_CAPABILITIES_CORE_H
