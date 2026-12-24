#pragma once

// A ground as pictures a shader reads: how high it is, and how much of each
// layer covers it, a texel a sample. What draws the ground blends its
// layers by them, and what grows on it or is shaded by its hills asks them
// where and how high the land is.

#include "rawframe/terrain/ground.h"
#include "rawframe/texture/texture.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rawframe::terrain {

/// The layers one weights picture holds, a channel each.
inline constexpr std::size_t kLayersAPicture = 4;

/// Texel (column, row) is that sample, so a place `x` `z` meters from the
/// ground's origin is at ((x / cell) + 0.5) / columns across and
/// ((z / cell) + 0.5) / rows down.
struct Pictures {
    /// Samples along X and along Z, and the meters between them.
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    float cell = 1;
    /// Each sample's height in meters, to be read exactly, not filtered:
    /// one level of 32-bit floats.
    texture::Texture height;
    /// The layers' weights, linear, four a picture in the layers' order,
    /// with every smaller level; none for a ground of no layers. A sample
    /// with no ground on any side of it has no weight of any layer, so
    /// nothing grows over a hole.
    std::vector<texture::Texture> weights;
    /// One level of a byte a texel, full where the cell from sample (column,
    /// row) to the next of both is a hole; of no levels for a ground without
    /// one.
    texture::Texture holes;
};

[[nodiscard]] Pictures picturesOf(const Ground& ground);

} // namespace rawframe::terrain
