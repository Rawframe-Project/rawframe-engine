#pragma once

// The packed color the engine's components carry: 0xRRGGBBAA, its
// red, green, and blue sRGB-encoded and its alpha straight, decoded once
// here for every client module that draws one.

#include "rawframe/base/elementary.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace rawframe::base {

/// An sRGB-encoded channel of 0xRRGGBBAA, `shift` bits up, in linear light.
inline float linearOf(std::uint32_t color, unsigned shift) noexcept {
    const float kEncoded = static_cast<float>((color >> shift) & 0xFFU) / 255.0F;
    return kEncoded <= 0.04045F ? kEncoded / 12.92F : std::pow((kEncoded + 0.055F) / 1.055F, 2.4F);
}

/// The sRGB-encoded byte nearest a linear value, nought to one: past them, the
/// nearest. The same byte on every platform, for what a cook writes.
inline std::uint8_t encodedOf(double linear) noexcept {
    const double kHeld = std::clamp(linear, 0.0, 1.0);
    const double kEncoded = kHeld <= 0.0031308 ? kHeld * 12.92 : (1.055 * base::pow(kHeld, 1.0 / 2.4)) - 0.055;
    return static_cast<std::uint8_t>((kEncoded * 255.0) + 0.5);
}

/// 0xRRGGBBAA's red, green, and blue in linear light, and its alpha.
inline std::array<float, 4> colorAndAlphaOf(std::uint32_t color) noexcept {
    return {linearOf(color, 24), linearOf(color, 16), linearOf(color, 8), static_cast<float>(color & 0xFFU) / 255.0F};
}

} // namespace rawframe::base
