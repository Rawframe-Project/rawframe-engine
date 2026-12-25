#pragma once

// Wind that has a place: the air a `WindSource` moves, a fan's, a blast's, or
// what a train drags along, over the World's own wind (wind.h).
//
// A source is a capsule, and what it moved lately lies behind it as a few
// more, its wake: each weakens and widens with its age. They lie in the World
// and not in a picture round the view, so neither a camera's cut nor its turn
// changes them, and a source that jumps leaves its wake where it was.
//
// A point of a picture asks one cell of a grid over the ground which pieces
// reach it, sixteen at most, and works out those. The processor and the device
// read the same packed numbers by the same formula: `airAt` here and in
// render_scene_gpu's shaders/material.slang, held together by a drawn test.
// The wake is for drawing alone, as the gusts are.

#include "rawframe/render_scene/components.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// A source as the World has it at a presented moment.
struct PlacedSource {
    /// Whose it is, the same from frame to frame.
    std::uint64_t entity = 0;
    WindSource source;
    std::array<double, 3> position{};
    /// A unit quaternion (x, y, z, w); its forward is -Z turned by it.
    std::array<float, 4> rotation{0, 0, 0, 1};
    /// How fast it goes, as the World says: a rule and a body take the same.
    std::array<float, 3> velocity{};
    /// How often it was put somewhere instead of going there (world::Jumps).
    std::uint32_t jumps = 0;
};

/// A stretch of moved air: a capsule in the World's axes, a source's own from
/// its back to its front, a wake's from its older end to its newer.
struct AirPiece {
    std::array<double, 3> from{};
    std::array<double, 3> to{};
    /// How wide it is, and how far past that it is felt, at each end.
    float radius = 0;
    std::array<float, 2> reach{};
    /// Its age at each end, a share of `life`, the seconds until it is still.
    std::array<float, 2> age{};
    float life = 0;
    /// What it does to the air when new, in meters a second: a velocity, and
    /// how fast away from its axis and round it.
    std::array<float, 3> flow{};
    float outward = 0;
    float around = 0;
    /// How fast air is pushed away before `to` and drawn in behind `from`;
    /// the other way round where it is less than nought.
    float ends = 0;
    /// How far its eddies swing it, nought to one.
    float rough = 0;
    /// How much of it counts, nought to one: a new stretch of a wake begins
    /// at nought, so none comes at once.
    float share = 1;

    friend bool operator==(const AirPiece&, const AirPiece&) = default;
};

/// The most pieces a frame draws, the strongest near the eye first; and the
/// most a place asks, the strongest there first, wherever the eye is.
inline constexpr std::size_t kMostPieces = 256;
inline constexpr std::size_t kPiecesAPlace = 16;

/// The air one client's sources moved, from frame to frame.
class MovedAir {
public:
    /// The pieces at `seconds` of the World's presented time, where the World
    /// has `sources`: each one's own, and the wakes, of those too that are no
    /// longer there. In an edited World, whose time stands, and after the
    /// time went back there is no wake.
    const std::vector<AirPiece>& at(std::span<const PlacedSource> sources, double seconds, bool edited);

private:
    /// Where a source's middle was, and how it dragged the air there.
    struct Passed {
        std::array<double, 3> at{};
        std::array<float, 3> flow{};
        double seconds = 0;
    };
    /// What a source left where it was before it jumped or went: its wake,
    /// the oldest first, and its own air as it was last.
    struct Left {
        WindSource source;
        std::vector<Passed> wake;
        AirPiece own;
        Passed last;
    };
    struct Known {
        Left now;
        std::uint32_t jumps = 0;
        std::array<float, 3> velocity{};
        bool there = false;
    };

    void follow(Known& known, const PlacedSource& placed, double seconds);
    void lay(Left& left, double seconds);

    std::vector<Left> left_;
    std::map<std::uint64_t, Known> known_;
    std::vector<AirPiece> pieces_;
    double at_ = 0;
    bool begun_ = false;
};

/// Sixteen bytes of what `airAt` reads.
using AirRow = std::array<float, 4>;

/// `pieces` as a view at `eye` reads them: none where nothing blows within
/// the grid's reach. `leftOut` counts what found no room, among the pieces or
/// in a cell.
[[nodiscard]] std::vector<AirRow>
packedAir(std::span<const AirPiece> pieces, const std::array<double, 3>& eye, std::size_t& leftOut);

/// The velocity the pieces in `packed` give the air at `place`, in meters a
/// second along the World's axes; nought from none.
[[nodiscard]] std::array<float, 3> airAt(std::span<const AirRow> packed, const std::array<double, 3>& place) noexcept;

} // namespace rawframe::render_scene
