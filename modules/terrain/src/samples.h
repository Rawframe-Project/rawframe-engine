#pragma once

// A ground's samples as vertices: private to the module.

#include "rawframe/mesh/shape.h"
#include "rawframe/terrain/ground.h"

#include <cstdint>

namespace rawframe::terrain {

/// Adds the sample as a vertex of `into`: its place, its normal from the
/// heights either side of it or the seam it is on, and its texture
/// coordinates across the whole grid.
void addSample(mesh::Shape& into, const Ground& ground, std::uint32_t column, std::uint32_t row);

} // namespace rawframe::terrain
