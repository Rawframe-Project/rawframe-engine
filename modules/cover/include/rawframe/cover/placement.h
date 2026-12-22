#pragma once

// Where a cover's clumps stand around a camera, worked out in plain code.
// The device works out the same in a compute pass; this is what that pass is
// held to, and what a tool reads.
//
// Everything about a cell's clump but whether its ring still shows it comes
// from the cover's seed, the ring and the cell: two cameras see the same
// field, and a cut to another is right on its first frame. The arithmetic is
// a shader's, whole numbers of 32 bits and floats of 32, with places taken
// from the camera's own cell so they stay exact far from the origin.

#include "rawframe/cover/cover.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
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

/// A spline as a line of points (x, z), for the cover's `clear` at the same
/// place among them.
using Line = std::vector<std::array<double, 2>>;

struct Clump {
    double x = 0;
    double y = 0;
    double z = 0;
    /// Meters it stands high.
    float height = 0;
    /// About the vertical, radians.
    float yaw = 0;
    /// Its own number from nought up to one, for a material to vary it by.
    float random = 0;
    std::uint32_t kind = 0;
    /// Which of its kind's `on` lines it grows by.
    std::uint32_t growth = 0;

    friend bool operator==(const Clump&, const Clump&) = default;
};

/// The clump of cell (`column`, `row`) of ring `ring` as every camera would
/// see it, its ring's thinning apart; none where nothing grows. `lines` are
/// the cover's clears', a missing one clearing nothing.
[[nodiscard]] std::optional<Clump> clumpAt(const Cover& cover,
                                           std::uint32_t ring,
                                           std::int32_t column,
                                           std::int32_t row,
                                           const Ground& ground,
                                           std::span<const Line> lines);

/// The clumps of ring `ring` a camera at `eye` is shown, a row of cells
/// after another.
[[nodiscard]] std::vector<Clump> clumpsAround(const Cover& cover,
                                              std::uint32_t ring,
                                              const std::array<double, 3>& eye,
                                              const Ground& ground,
                                              std::span<const Line> lines);

} // namespace rawframe::cover
