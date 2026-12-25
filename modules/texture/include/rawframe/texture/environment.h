#pragma once

// A cooked environment: a cube of half floats whose levels are its light as
// ever rougher surfaces reflect it. What it gives a matte surface is taken
// from it once, by whoever reads it, off the frame: over a cube of 512 texels
// a side that is some 30 ms.

#include "rawframe/texture/texture.h"

#include <array>
#include <cstdint>

namespace rawframe::texture {

/// Whether a texture is an environment: a half-float cube.
[[nodiscard]] bool isEnvironment(const Texture& texture) noexcept;

/// A texel's four channels in a level of an environment, nought for one that is
/// no finite number.
[[nodiscard]] std::array<float, 4>
texelOf(const Level& level, std::uint32_t face, std::uint32_t x, std::uint32_t y) noexcept;

/// Its light alone.
[[nodiscard]] std::array<float, 3>
lightOf(const Level& level, std::uint32_t face, std::uint32_t x, std::uint32_t y) noexcept;

/// The irradiance of an environment, taken from level nought, each texel
/// weighed by the solid angle it covers; nought for any other texture.
[[nodiscard]] Irradiance irradianceOf(const Texture& cube) noexcept;

} // namespace rawframe::texture
