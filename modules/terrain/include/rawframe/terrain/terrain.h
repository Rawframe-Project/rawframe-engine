#pragma once

// A terrain document: a ground's heights on a grid, how much of each layer
// covers it at every sample, and the cells it leaves open, as text. A scene
// draws it and a static body collides with it as with a mesh (a
// `rawframe.physics3d.body` of shape Mesh). Written by hand, by a tool, by
// the session's brushes, or by Studio's Terrain mode; cooked by the
// `rawframe.terrain` importer into the form ground.h reads.
//
//     terrain 2
//     grid 4 3
//     cell 2
//     beside east valley.terrain
//     layer grass a1e844c906888b94
//     layer rock d42b8d7ca0f22201
//     heights
//     0 0 0.5 1
//     0 0.25 1 1.5
//     0 0.5 1.5 2
//     weights rock
//     00004080
//     000080ff
//     000080ff
//     holes
//     001
//     000
//
// `grid` is the samples along X and along Z, `cell` the meters between
// them; sample (0, 0) is at the origin, a row runs along +X, and rows go
// along +Z. Heights are meters, kept to the millimeter. A layer names its
// material by the identity the game's description gives it (`material
// <identity> <path>`), sixteen hexadecimal digits, as a Model names one.
// After the heights, each layer but the first may have its weights, in the
// layers' order: two hexadecimal digits a sample, 00 none of it and ff
// nothing else; the first layer covers what the others leave. A `holes`
// part marks the cells, each between four samples, with no ground in them:
// 1 for a hole. `beside` names the terrain that goes on past a side (west
// is -X, east +X, north -Z, south +Z), so the cook can hold the two edges
// to one line. `#` begins a comment.

#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::terrain {

struct Layer {
    std::string name;
    /// Its material, by the identity the game gives it.
    std::uint64_t material = 0;

    friend bool operator==(const Layer&, const Layer&) = default;
};

/// A terrain's sides, in the order `Terrain::beside` holds them.
enum class Side : std::uint8_t {
    West = 0,
    East = 1,
    North = 2,
    South = 3
};
inline constexpr std::size_t kSides = 4;

struct Terrain {
    /// Samples along X and along Z.
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    /// Meters between samples.
    double cell = 1;
    /// The terrain document past each side, beside this one, by `Side`;
    /// empty where the ground ends.
    std::array<std::string, kSides> beside;
    std::vector<Layer> layers;
    /// Each sample's height in millimeters, row by row, X fastest.
    std::vector<std::int32_t> heights;
    /// Each sample's weights, a layer after another, samples in the
    /// heights' order; a sample's sum to 255. Empty with no layers.
    std::vector<std::uint8_t> weights;
    /// Whether each cell is a hole (1) or ground (0), row by row, X fastest:
    /// (rows - 1) by (columns - 1). Empty with no hole.
    std::vector<std::uint8_t> holes;

    friend bool operator==(const Terrain&, const Terrain&) = default;
};

/// The explicit limit profile of one terrain: a grid one of Maul3D's native
/// height fields holds. A larger ground is several, each beside the next.
struct TerrainLimits {
    std::uint32_t mostSamples = 255;
    double leastCell = 0.001;
    double mostCell = 100;
    std::int32_t mostMillimeters = 10'000'000;
    std::size_t mostLayers = 16;
    std::size_t mostNameBytes = 64;
};

/// Refuses (`BadSource`, naming the line) what is not a terrain document of
/// this form within `limits`: a grid of 2 to `mostSamples` each way, a cell
/// of `leastCell` to `mostCell`, at most `mostLayers` layers of
/// distinct names, each sample's height, a layer's weights for every sample
/// and never more than ff together, and holes that leave some ground.
[[nodiscard]] result::Result<Terrain> parseTerrain(std::string_view text, const TerrainLimits& limits = {});

/// The document `terrain` is, in the form `parseTerrain` reads back to it.
[[nodiscard]] std::string writeTerrain(const Terrain& terrain);

/// The layer most of a cell's ground is, by its place among them: the most
/// weight over its four samples, the first of equals; nought with no
/// layers.
[[nodiscard]] std::uint8_t strongestLayer(const Terrain& terrain, std::uint32_t column, std::uint32_t row) noexcept;

/// Whether the cell is a hole.
[[nodiscard]] bool holeAt(const Terrain& terrain, std::uint32_t column, std::uint32_t row) noexcept;

/// Where a brush reaches: its middle on the ground's plane, in meters, and
/// how far.
struct Brush {
    double x = 0;
    double z = 0;
    double radius = 1;
};

/// Raises the samples within the brush by `meters` at its middle, falling
/// smoothly to nought at its edge (lowers them where negative), held within
/// the limits' heights; how many changed.
std::size_t raise(Terrain& terrain, const Brush& brush, double meters, const TerrainLimits& limits = {});

/// Moves the samples within the brush toward the mean of their neighbors,
/// by `strength` (nought to one) at its middle, falling to nought at its
/// edge; how many changed.
std::size_t smooth(Terrain& terrain, const Brush& brush, double strength);

/// Covers the samples within the brush with `layer`, which must be one the
/// terrain names: wholly at its middle, falling smoothly to nothing at its
/// edge, the other layers giving way each by its share; how many changed.
std::size_t paint(Terrain& terrain, const Brush& brush, std::uint8_t layer);

/// Whether the cell's two triangles meet along the line from its first
/// sample to the one across from it (columns and rows both one on), or along
/// the other: in turn, as the squares of a chessboard, which is how Maul3D
/// splits a height field's. What is drawn, stood on and
/// sampled all ask here.
[[nodiscard]] constexpr bool splitsAcross(std::uint32_t column, std::uint32_t row) noexcept {
    return (column + row) % 2 == 0;
}

/// The cell's two triangles, counter-clockwise from above, as places from
/// its first sample in a grid of `columns` samples a row.
[[nodiscard]] constexpr std::array<std::uint32_t, 6>
cellCorners(std::uint32_t column, std::uint32_t row, std::uint32_t columns) noexcept {
    const std::uint32_t kAcross = columns + 1;
    return splitsAcross(column, row) ? std::array<std::uint32_t, 6>{0, kAcross, 1, 0, columns, kAcross}
                                     : std::array<std::uint32_t, 6>{1, 0, columns, 1, columns, kAcross};
}

/// The ground's height in meters at `x` `z` from the terrain's origin, on
/// the two triangles of the cell there that its mesh is made of, so what
/// stands there stands on what is drawn and collided with; none off
/// the grid or in a hole.
[[nodiscard]] std::optional<double> heightAt(const Terrain& terrain, double x, double z) noexcept;

/// The place among the layers of the one with the most weight at `x` `z`,
/// blended between the samples around it, the first of equals; none off the
/// grid or in a hole.
[[nodiscard]] std::optional<std::uint8_t> layerAt(const Terrain& terrain, double x, double z) noexcept;

} // namespace rawframe::terrain
