#include "body.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace rawframe::particles {

namespace {

using Vector = std::array<float, 3>;

/// The stations of a body's middle line, over its particles' ages. They
/// stand closer where the particles are young: there a plume turns and
/// widens fastest.
constexpr std::size_t kStations = 32;
constexpr int kSmoothings = 3;
/// The stations each way that tell which way the middle line runs.
constexpr std::size_t kEitherWay = 3;

/// The grid the light passes through: its most cells across, and along the
/// light.
constexpr int kAcross = 48;
constexpr int kAlong = 24;

/// How much of what a particle hides holds the light up. Steam and smoke
/// take next to none of it: they scatter it on, mostly ahead, so through a
/// thickness of them it falls as one over one more than this share of it, as
/// light diffuses, and not by a power of e, which would leave a plume's
/// inside black. What a dark smoke does take is its color's.
constexpr float kHeldUp = 0.18F;

float dot(const Vector& a, const Vector& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

/// How much a particle weighs in where its body is.
float weightOf(const BodyPoint& point) noexcept {
    return point.opacity * (0.1F + (point.radius * point.radius));
}

/// Where a particle is among the stations: the one before it, and how far
/// toward the next.
std::pair<std::size_t, float> stationOf(float age, float oldest) noexcept {
    const float kAt =
        std::sqrt(oldest > 0 ? std::clamp(age / oldest, 0.0F, 1.0F) : 0.0F) * static_cast<float>(kStations - 1);
    const auto kBefore = std::min(static_cast<std::size_t>(kAt), kStations - 2);
    return {kBefore, kAt - static_cast<float>(kBefore)};
}

using Stations = std::array<float, kStations>;

void smooth(Stations& values) noexcept {
    for (int pass = 0; pass < kSmoothings; ++pass) {
        const Stations kBefore = values;
        for (std::size_t at = 0; at < kStations; ++at) {
            values.at(at) = (kBefore.at(at) * 0.5F) +
                            ((kBefore.at(at > 0 ? at - 1 : 0) + kBefore.at(std::min(at + 1, kStations - 1))) * 0.25F);
        }
    }
}

/// Each station's `sum` over its `weight`; one with none as the nearest
/// that has.
void divide(Stations& sum, const Stations& weight, float none) noexcept {
    float last = none;
    for (std::size_t at = 0; at < kStations; ++at) {
        if (weight.at(at) > 1e-6F) {
            last = sum.at(at) / weight.at(at);
            break;
        }
    }
    for (std::size_t at = 0; at < kStations; ++at) {
        last = weight.at(at) > 1e-6F ? sum.at(at) / weight.at(at) : last;
        sum.at(at) = last;
    }
}

} // namespace

void BodyLighter::spine(std::span<const BodyPoint> points, std::vector<BodyLight>& made) {
    Stations weights{};
    std::array<Stations, 3> middles{};
    const auto kAdd = [](Stations& into, std::pair<std::size_t, float> at, float value) {
        into.at(at.first) += value * (1 - at.second);
        into.at(at.first + 1) += value * at.second;
    };
    const auto kAt = [](const Stations& from, std::pair<std::size_t, float> at) {
        return std::lerp(from.at(at.first), from.at(at.first + 1), at.second);
    };
    float oldest = 0;
    for (const BodyPoint& kPoint : points) {
        oldest = std::max(oldest, kPoint.age);
    }
    for (const BodyPoint& kPoint : points) {
        const auto kStation = stationOf(kPoint.age, oldest);
        const float kWeight = weightOf(kPoint);
        kAdd(weights, kStation, kWeight);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            kAdd(middles.at(axis), kStation, kPoint.place.at(axis) * kWeight);
        }
    }
    smooth(weights);
    for (Stations& axis : middles) {
        smooth(axis);
        divide(axis, weights, 0);
    }
    // How far each is from the middle line. Two of one age are not at one
    // place along it, so of the way along a line much longer than the body is
    // wide only little counts.
    Stations widths{};
    std::vector<Vector> aways;
    aways.reserve(points.size());
    for (const BodyPoint& kPoint : points) {
        const auto kStation = stationOf(kPoint.age, oldest);
        Vector away{};
        Vector runs{};
        const std::size_t kBefore = kStation.first > kEitherWay ? kStation.first - kEitherWay : 0;
        const std::size_t kAfter = std::min(kStation.first + 1 + kEitherWay, kStations - 1);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            away.at(axis) = kPoint.place.at(axis) - kAt(middles.at(axis), kStation);
            runs.at(axis) = middles.at(axis).at(kAfter) - middles.at(axis).at(kBefore);
        }
        const float kLong = dot(runs, runs);
        const float kOnward = dot(away, runs);
        const float kWide = std::max(dot(away, away) - (kLong > 0 ? kOnward * kOnward / kLong : 0.0F), 0.0F) +
                            (kPoint.radius * kPoint.radius);
        const float kTaken = kLong + kWide > 0 ? kOnward / (kLong + kWide) : 0.0F;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            away.at(axis) -= runs.at(axis) * kTaken;
        }
        aways.push_back(away);
        kAdd(widths, kStation, weightOf(kPoint) * (dot(away, away) + (0.25F * kPoint.radius * kPoint.radius)));
    }
    smooth(widths);
    divide(widths, weights, 1);
    for (std::size_t at = 0; at < points.size(); ++at) {
        const Vector& kAway = aways[at];
        // A little past the mean square distance is where a body ends.
        const float kEdge = std::max(1.4F * std::sqrt(kAt(widths, stationOf(points[at].age, oldest))), 1e-3F);
        const float kFar = std::sqrt(dot(kAway, kAway)) / kEdge;
        const float kHeld = kFar > kFarthestAcross ? kFarthestAcross / kFar : 1;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made[at].across.at(axis) = kAway.at(axis) / kEdge * kHeld;
        }
    }
}

void BodyLighter::passing(std::span<const BodyPoint> points, const Vector& way, std::vector<float>& made) {
    // The light's own axes: two across it, and the way it goes.
    Vector right = std::abs(way[1]) < 0.9F ? Vector{way[2], 0, -way[0]} : Vector{0, -way[2], way[1]};
    const float kLong = std::sqrt(dot(right, right));
    for (float& axis : right) {
        axis /= kLong;
    }
    const std::array<Vector, 3> kAxes = {right,
                                         Vector{(way[1] * right[2]) - (way[2] * right[1]),
                                                (way[2] * right[0]) - (way[0] * right[2]),
                                                (way[0] * right[1]) - (way[1] * right[0])},
                                         Vector{-way[0], -way[1], -way[2]}};
    Vector least{};
    Vector most{};
    least.fill(std::numeric_limits<float>::max());
    most.fill(std::numeric_limits<float>::lowest());
    for (const BodyPoint& kPoint : points) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float kPlace = dot(kPoint.place, kAxes.at(axis));
            least.at(axis) = std::min(least.at(axis), kPlace - kPoint.radius);
            most.at(axis) = std::max(most.at(axis), kPlace + kPoint.radius);
        }
    }
    // Cells as fine as the grid's most allow, with one to spare each side.
    const float kWide = std::max({most[0] - least[0], most[1] - least[1], 1e-2F});
    const float kSide = kWide / static_cast<float>(kAcross - 3);
    const Vector kCell = {kSide, kSide, std::max(most[2] - least[2], 1e-2F) / static_cast<float>(kAlong - 3)};
    constexpr std::array<int, 3> kCells = {kAcross, kAcross, kAlong};
    cells_.assign(std::size_t{kAcross} * kAcross * kAlong, 0.0F);
    const auto kIndex = [](int x, int y, int z) {
        return (((static_cast<std::size_t>(y) * kAcross) + static_cast<std::size_t>(x)) * kAlong) +
               static_cast<std::size_t>(z);
    };
    const auto kPlaceIn = [&](const BodyPoint& point) {
        Vector at{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            at.at(axis) = ((dot(point.place, kAxes.at(axis)) - least.at(axis)) / kCell.at(axis)) + 1;
        }
        return at;
    };
    // What each hides, spread over the cells it reaches.
    for (const BodyPoint& kPoint : points) {
        const float kHides = -std::log(1 - std::min(kPoint.opacity, 0.98F)) * kHeldUp;
        if (!(kHides > 0)) {
            continue;
        }
        const Vector kAt = kPlaceIn(kPoint);
        std::array<std::array<float, kAcross>, 3> weights{};
        std::array<int, 3> first{};
        std::array<int, 3> last{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float kReach = std::max(kPoint.radius / kCell.at(axis), 1.0F);
            first.at(axis) = std::clamp(static_cast<int>(std::ceil(kAt.at(axis) - kReach)), 0, kCells.at(axis) - 1);
            last.at(axis) = std::clamp(static_cast<int>(std::floor(kAt.at(axis) + kReach)), 0, kCells.at(axis) - 1);
            float sum = 0;
            for (int at = first.at(axis); at <= last.at(axis); ++at) {
                const float kOff = (static_cast<float>(at) - kAt.at(axis)) / kReach;
                float& weight = weights.at(axis).at(static_cast<std::size_t>(at));
                weight = std::max(1 - (kOff * kOff), 0.0F);
                sum += weight;
            }
            for (int at = first.at(axis); at <= last.at(axis) && sum > 0; ++at) {
                weights.at(axis).at(static_cast<std::size_t>(at)) /= sum;
            }
        }
        // Over its disc, as thick on the mean as it is through the middle
        // of a ball two thirds as full.
        const float kDisc = 2.1F * kPoint.radius * kPoint.radius / (kSide * kSide);
        const float kMass = kHides * kDisc;
        for (int y = first[1]; y <= last[1]; ++y) {
            for (int x = first[0]; x <= last[0]; ++x) {
                const float kHere =
                    kMass * weights[0].at(static_cast<std::size_t>(x)) * weights[1].at(static_cast<std::size_t>(y));
                for (int z = first[2]; z <= last[2]; ++z) {
                    cells_[kIndex(x, y, z)] += kHere * weights[2].at(static_cast<std::size_t>(z));
                }
            }
        }
    }
    // What stands before each cell's middle, from where the light comes.
    passed_.resize(cells_.size());
    for (std::size_t column = 0; column < cells_.size(); column += kAlong) {
        float before = 0;
        for (std::size_t at = column; at < column + kAlong; ++at) {
            passed_[at] = before + (cells_[at] / 2);
            before += cells_[at];
        }
    }
    made.resize(points.size());
    for (std::size_t point = 0; point < points.size(); ++point) {
        const Vector kAt = kPlaceIn(points[point]);
        std::array<int, 3> cell{};
        Vector part{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            cell.at(axis) = std::clamp(static_cast<int>(kAt.at(axis)), 0, kCells.at(axis) - 2);
            part.at(axis) = std::clamp(kAt.at(axis) - static_cast<float>(cell.at(axis)), 0.0F, 1.0F);
        }
        float hidden = 0;
        for (int corner = 0; corner < 8; ++corner) {
            const int kX = corner & 1;
            const int kY = (corner >> 1) & 1;
            const int kZ = corner >> 2;
            hidden += (kX != 0 ? part[0] : 1 - part[0]) * (kY != 0 ? part[1] : 1 - part[1]) *
                      (kZ != 0 ? part[2] : 1 - part[2]) * passed_[kIndex(cell[0] + kX, cell[1] + kY, cell[2] + kZ)];
        }
        made[point] = 1 / (1 + hidden);
    }
}

void BodyLighter::light(std::span<const BodyPoint> points, const Vector& toSun, std::vector<BodyLight>& made) {
    made.assign(points.size(), BodyLight{});
    if (points.empty()) {
        return;
    }
    spine(points, made);
    std::vector<float> share;
    passing(points, toSun, share);
    for (std::size_t at = 0; at < points.size(); ++at) {
        made[at].sun = share[at];
    }
    passing(points, {0, 1, 0}, share);
    for (std::size_t at = 0; at < points.size(); ++at) {
        made[at].sky = share[at];
    }
}

} // namespace rawframe::particles
