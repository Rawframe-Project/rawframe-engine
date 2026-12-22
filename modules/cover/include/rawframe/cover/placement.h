#pragma once

// Where a cover's clumps stand around a camera, worked out in plain code.
// The device works out the same in a compute pass; this is what that pass is
// held to, and what a tool reads.
//
// Everything about a cell's clump but whether its ring still shows it comes
// from the cover's seed, the ring and the cell: two cameras see the same
// field, and a cut to another is right on its first frame.
//
// Cells are worked out by blocks of 32 a side, fixed to the World. For each
// block the corner, the cleared lines, the drifts' noise and the camera are
// told from that corner, in doubles; what follows for its cells is a
// shader's arithmetic, whole numbers of 32 bits and floats of 32. So a cell
// comes out the same whoever looks, and as fine far from the origin as at
// it. Only the ground is asked for a place in the World.

#include "rawframe/cover/cover.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::cover {

/// The ground a cover grows on, as it is asked for a point.
class Ground {
public:
    struct Point {
        float height = 0;
        /// Rise over run.
        float steepness = 0;
    };

    Ground() = default;
    Ground(const Ground&) = delete;
    Ground& operator=(const Ground&) = delete;
    virtual ~Ground() = default;

    /// The ground at (x, z), or none where there is none. `shares` is given
    /// how much of it each of the names `layered` was told is, in that order,
    /// from nought to one; a layer the ground does not have is nought.
    [[nodiscard]] virtual std::optional<Point> at(double x, double z, std::span<float> shares) const = 0;
};

/// The layers a cover grows on, each once, in the order its kinds name them:
/// the order of `Ground::at`'s shares.
[[nodiscard]] std::vector<std::string_view> layersOf(const Cover& cover);

/// A line of points (x, z) every clump keeps `meters` from: a spline that a
/// cover's `clear` names, as the game has it.
struct Cleared {
    std::vector<std::array<double, 2>> points;
    double meters = 0;

    friend bool operator==(const Cleared&, const Cleared&) = default;
};

struct Clump {
    double x = 0;
    double y = 0;
    double z = 0;
    /// Meters it stands high.
    float height = 0;
    /// How many times as wide as its mesh.
    float width = 0;
    /// About the vertical, radians.
    float yaw = 0;
    /// Its own number from nought up to one, for a material to vary it by.
    float random = 0;
    std::uint32_t kind = 0;
    /// Which of its kind's `on` lines it grows by.
    std::uint32_t growth = 0;

    friend bool operator==(const Clump&, const Clump&) = default;
};

/// The cells of a block, a side.
inline constexpr std::int32_t kBlock = 32;

/// The first cell of the block `cell` is in, along one axis.
[[nodiscard]] constexpr std::int32_t cornerOf(std::int32_t cell) noexcept {
    return cell & ~(kBlock - 1);
}

/// Where a block's corner is in a drift's noise: the square, and how far
/// into it.
struct Square {
    std::array<std::int32_t, 2> whole{};
    std::array<float, 2> inside{};
    /// Squares to a meter.
    float scale = 0;

    friend bool operator==(const Square&, const Square&) = default;
};

/// What the cells of a block share, as a device's pass is given it: all of
/// a cover's World they need but the ground.
struct Block {
    std::int32_t column = 0;
    std::int32_t row = 0;
    /// The corner's X and Z in the World.
    std::array<double, 2> corner{};
    /// The cleared lines, from the corner, each with how far it clears.
    std::vector<std::pair<std::vector<std::array<float, 2>>, float>> lines;
    /// One a kind; a kind that does not drift asks for none.
    std::vector<Square> squares;
};

/// The block of ring `ring` that cell (`column`, `row`) is in.
[[nodiscard]] Block
blockOf(const Cover& cover, std::uint32_t ring, std::int32_t column, std::int32_t row, std::span<const Cleared> lines);

/// How much of its ring's thinning a clump takes to grow or shrink: it is
/// never there at once, at its whole height, nor gone at once.
inline constexpr float kFade = 0.15F;

/// The clump of cell (`column`, `row`) of ring `ring` as every camera would
/// see it, its ring's thinning apart; none where nothing grows. `lines` are
/// the cover's clears', a missing one clearing nothing. Where the kind a
/// cell falls to has no mesh for the ring, the cell stays empty: it goes to
/// no other kind.
[[nodiscard]] std::optional<Clump> clumpAt(const Cover& cover,
                                           std::uint32_t ring,
                                           std::int32_t column,
                                           std::int32_t row,
                                           const Ground& ground,
                                           std::span<const Cleared> lines);

/// The clumps of ring `ring` a camera at `eye` is shown, a block after
/// another: each as high as `clumpAt` has it, but for those the ring's edges
/// are taking away, which are lower the nearer they are to gone.
[[nodiscard]] std::vector<Clump> clumpsAround(const Cover& cover,
                                              std::uint32_t ring,
                                              const std::array<double, 3>& eye,
                                              const Ground& ground,
                                              std::span<const Cleared> lines);

} // namespace rawframe::cover
