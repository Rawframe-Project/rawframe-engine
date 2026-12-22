#pragma once

// A terrain cooked: its heights, its layers' weights and its holes as the
// runtime reads them, with the heights just past each side another terrain
// goes on from. It is a mesh resource in a representation of its own,
// smaller than its triangles and still a ground: what draws it and what
// collides with it make of it what each needs.

#include "rawframe/mesh/mesh.h"
#include "rawframe/result/result.h"
#include "rawframe/terrain/terrain.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::terrain {

inline constexpr std::string_view kGroundRepresentation = "rawframe.terrain";

struct Ground {
    /// Its `beside` empty: a cooked ground names no document.
    Terrain terrain;
    /// Past each side with a terrain beside it, by `Side`, the height one
    /// cell on from each sample of the edge, in millimeters, north to south
    /// or west to east; empty where the ground ends. What slopes across the
    /// edge is read from them, so two grounds are lit as one.
    std::array<std::vector<std::int32_t>, kSides> beyond;

    friend bool operator==(const Ground&, const Ground&) = default;
};

/// `terrain` as a ground, with the terrain past each side in `beside`, null
/// for none. Refuses (`BadSource`) two edges that are not one line: sides
/// of different lengths, or heights more than a millimeter apart at any
/// sample of either, the coarser edge running straight between its own.
[[nodiscard]] result::Result<Ground> join(const Terrain& terrain, const std::array<const Terrain*, kSides>& beside);

/// The ground as one mesh: two triangles a cell that is no hole, facing up,
/// normals from the heights around each sample, texture coordinates across
/// the whole grid; one part a layer that is the strongest of any cell, in
/// the layers' order, drawn with its layer's material.
[[nodiscard]] result::Result<mesh::Mesh> meshOf(const Ground& ground);

/// The cooked form, all little-endian: the signature, the version, a byte
/// of what it holds (a bit a side with heights beyond it, by `Side`, then
/// 16 for holes), the columns, rows and layer count as 32 bits each, the
/// cell as a 64-bit float, then each layer (its material as 64 bits, its
/// name's length as 8 and the name, and a byte of whether it has weights,
/// always nought for the first); the heights as 32 bits each; each weighted
/// layer's weights, a byte a sample; the holes, a byte a cell; and the
/// heights beyond each side, west, east, north, south.
inline constexpr std::array<char, 4> kGroundSignature = {'R', 'F', 'T', 'R'};
inline constexpr std::uint8_t kGroundVersion = 1;

[[nodiscard]] std::vector<std::byte> encode(const Ground& ground);

/// Refuses (`BadMesh`) anything but a cooked ground of this version within
/// `limits`, exactly as long as its counts say, holding what a terrain
/// document could: nothing is allocated before its counts are checked.
[[nodiscard]] result::Result<Ground> decode(std::span<const std::byte> bytes, const TerrainLimits& limits = {});

/// The mesh a mesh resource's bytes hold, in either representation one is
/// cooked into: `mesh::kMeshRepresentation` or `kGroundRepresentation`.
/// Refuses (`BadMesh`) another.
[[nodiscard]] result::Result<mesh::Mesh> meshIn(std::string_view representation, std::span<const std::byte> bytes);

} // namespace rawframe::terrain
