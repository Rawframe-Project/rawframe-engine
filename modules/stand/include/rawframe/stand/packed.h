#pragma once

// A stand as it is cooked and as a device keeps it: sixteen bytes a plant,
// in chunks of plants near each other, which a frame takes or leaves whole
// before it asks for each plant; and what the device then decides for one,
// in plain code its own answers are held to.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"
#include "rawframe/stand/stand.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::stand {

/// A cooked stand's resource type and representation.
inline constexpr base::Bits128 kPackedType = base::parseBits128Hex("5e0b7c41d29f4d6a93c8f10e64b7a25d").value;
inline constexpr std::string_view kPackedRepresentation = "rawframe.stand.packed";

/// The plants of a chunk, but for the last, which may have fewer.
inline constexpr std::uint32_t kChunkPlants = 64;

/// A plant in four words, the low half of each first: where it is along X
/// and along Y, in its chunk's steps from the chunk's origin; along Z, and
/// its turn, 65,536 to a whole one; how many times as high and as wide as
/// its mesh, in parts of 4,096; and its color, with its kind in the highest
/// eight bits.
struct PackedPlant {
    std::array<std::uint32_t, 4> words{};

    friend bool operator==(const PackedPlant&, const PackedPlant&) = default;
};
static_assert(sizeof(PackedPlant) == 16);

struct PackedLevel {
    float to = 0;
    float margin = 0;
    std::uint64_t mesh = 0;
    std::uint64_t material = 0;

    friend bool operator==(const PackedLevel&, const PackedLevel&) = default;
};

struct PackedShadow {
    float to = 0;
    std::uint64_t mesh = 0;
    std::uint64_t material = 0;
    bool outline = false;

    friend bool operator==(const PackedShadow&, const PackedShadow&) = default;
};

struct PackedKind {
    float height = 1;
    float reach = 1;
    std::vector<PackedLevel> levels;
    std::vector<PackedShadow> shadows;
    /// What of a plant stops others, both nought where nothing does. A
    /// device is not told.
    float solidRadius = 0;
    float solidHeight = 0;

    friend bool operator==(const PackedKind&, const PackedKind&) = default;
};

struct Chunk {
    /// Meters from the stand's entity, and meters a step.
    std::array<float, 3> origin{};
    float step = 0;
    /// What its plants fill, their meshes and all: the least corner and the
    /// greatest, from the stand's entity.
    std::array<float, 3> least{};
    std::array<float, 3> most{};
    /// How many it has of each kind there is any of.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> kinds;

    friend bool operator==(const Chunk&, const Chunk&) = default;
};

struct Packed {
    std::vector<PackedKind> kinds;
    /// Chunk `n` has the plants from `n` times `kChunkPlants`.
    std::vector<Chunk> chunks;
    std::vector<PackedPlant> plants;

    friend bool operator==(const Packed&, const Packed&) = default;
};

/// Each mesh with its material a kind is drawn by, its levels' and its
/// shadows'.
[[nodiscard]] std::vector<std::pair<std::uint64_t, std::uint64_t>> drawnBy(const PackedKind& kind);

/// `stand` packed: its plants gathered by where they stand, the same every
/// time it is asked.
[[nodiscard]] Packed packed(const Stand& stand);

/// The bytes of `packed`, little-endian: `RFST`, the generation, and how
/// many kinds and plants; each kind; each chunk's origin and step; and the
/// plants' words.
[[nodiscard]] std::vector<std::byte> bytesOf(const Packed& packed);

/// Refuses (`BadPacked`) bytes that are not what `bytesOf` writes, or are
/// past `limits`.
[[nodiscard]] result::Result<Packed> packedFrom(std::span<const std::byte> bytes, const StandLimits& limits = {});

/// A plant as it is unpacked: where its foot is from the stand's entity.
struct Standing {
    std::uint32_t kind = 0;
    std::array<float, 3> at{};
    /// Radians about the vertical.
    float turn = 0;
    float high = 1;
    float wide = 1;
    std::uint32_t color = 0xFFFFFF;
};

[[nodiscard]] Standing standingOf(const Chunk& chunk, const PackedPlant& plant) noexcept;

/// What a plant is drawn as: a level of its kind, and the share of its
/// pixels that level keeps, below one over the level's margin. The next
/// level, where there is one, has the others.
struct Shown {
    std::uint32_t level = 0;
    float share = 1;
};

/// What a plant of `kind` is drawn as so many meters from the camera;
/// nothing past its last level.
[[nodiscard]] std::optional<Shown> shownAt(const PackedKind& kind, float meters) noexcept;

/// What a plant of `kind` casts by where its shadow falls up to so many meters
/// from the camera, the first that reaches so far or the last there is; null
/// where the kind casts none.
[[nodiscard]] const PackedShadow* castAt(const PackedKind& kind, float meters) noexcept;

} // namespace rawframe::stand
