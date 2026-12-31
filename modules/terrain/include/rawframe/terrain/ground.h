#pragma once

// A terrain cooked: its heights, its layers' weights and its holes as the
// runtime reads them, with what it has to know of each terrain that goes on
// from one of its sides. It is a mesh resource in a representation of its own,
// smaller than its triangles and still a ground: what draws it and what
// collides with it make of it what each needs.

#include "rawframe/mesh/mesh.h"
#include "rawframe/result/result.h"
#include "rawframe/terrain/terrain.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::terrain {

inline constexpr std::string_view kGroundRepresentation = "rawframe.terrain";

/// Which way a ground faces at a sample: its unit normal's X and Z, 32,767
/// for one, and Y, which is never below nought, what they leave.
struct Facing {
    std::int16_t x = 0;
    std::int16_t z = 0;

    friend bool operator==(const Facing&, const Facing&) = default;
};

/// A side another terrain goes on from, north to south or west to east.
struct Seam {
    /// Which way the ground faces at each sample of the edge. The terrains
    /// that share an edge or a corner work it out alike from the ground of
    /// them all, so two are lit as one.
    std::vector<Facing> faces;
    /// Whether each of this terrain's cells along the edge has a hole of the
    /// other's right past it, one for a hole.
    std::vector<std::uint8_t> open;
    /// The side of the other's cells, in meters.
    double cell = 0;

    friend bool operator==(const Seam&, const Seam&) = default;
};

struct Ground {
    /// Its `beside` empty: a cooked ground names no document.
    Terrain terrain;
    /// By `Side`; none where the ground ends.
    std::array<std::optional<Seam>, kSides> seams;

    friend bool operator==(const Ground&, const Ground&) = default;
};

/// The terrain past a side of `of`, which is the terrain joined or one this
/// gave before; null for none. It lives as long as the join.
using Beside = std::function<result::Result<const Terrain*>(const Terrain& of, Side side)>;

/// `terrain` as a ground, among the terrains `beside` gives, none without
/// it. Refuses (`BadSource`) two edges that are not one line: sides of
/// different lengths, or heights more than a millimeter apart at any sample
/// of either, the coarser edge running straight between its own; and a
/// terrain beside this one that does not have this one beside it.
///
/// An edge faces the way it does at the coarser of its two grids' samples,
/// and in between as light runs between those. Each is measured as far to
/// every side, the finest cell of the terrains that meet there; round a
/// corner those are all that are reached from this one past the sides that
/// meet in it.
[[nodiscard]] result::Result<Ground> join(const Terrain& terrain, const Beside& beside);

/// The ground as one mesh: two triangles a cell that is no hole, facing up,
/// normals from the heights around each sample or the seam it is on, texture coordinates across
/// the whole grid; one part a layer that is the strongest of any cell, in
/// the layers' order, drawn with its layer's material.
[[nodiscard]] result::Result<mesh::Mesh> meshOf(const Ground& ground);

/// The cooked form, all little-endian: the signature, the version, a byte
/// of what it holds (a bit a side with a terrain beside it, by `Side`, then
/// 16 for holes), the columns, rows and layer count as 32 bits each, the
/// cell as a 64-bit float, then each layer (its material as 64 bits, its
/// name's length as 8 and the name, and a byte of whether it has weights,
/// always nought for the first); the heights as 32 bits each; each weighted
/// layer's weights, a byte a sample; the holes, a byte a cell; and each such
/// side, west, east, north, south: the other's cell as a 64-bit float, the way
/// it faces, X and Z as 16 bits each a sample, and what is open past it, a
/// byte a cell.
inline constexpr std::array<char, 4> kGroundSignature = {'R', 'F', 'T', 'R'};
inline constexpr std::uint8_t kGroundVersion = 2;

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
