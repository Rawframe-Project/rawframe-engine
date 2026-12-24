#include "body.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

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

void placeInBody(std::span<const BodyPoint> points, std::vector<Across>& made) {
    made.assign(points.size(), Across{});
    if (points.empty()) {
        return;
    }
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
            made[at].place.at(axis) = kAway.at(axis) / kEdge * kHeld;
        }
        made[at].radius = std::min(points[at].radius / kEdge, kWidestAcross);
    }
}

} // namespace rawframe::particles
