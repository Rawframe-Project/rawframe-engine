#include "body.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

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
/// How many stations before and after its age's a particle's own is sought.
constexpr std::size_t kSought = 6;

float dot(const Vector& a, const Vector& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

/// How much a particle weighs in where its body is.
float weightOf(const BodyPoint& point) noexcept {
    return point.opacity * (0.1F + (point.radius * point.radius));
}

/// A place among the stations: the one before it, and how far toward the next.
using Station = std::pair<std::size_t, float>;

/// Where a particle's age puts it among the stations.
Station stationOf(float age, float oldest) noexcept {
    const float kAt =
        std::sqrt(oldest > 0 ? std::clamp(age / oldest, 0.0F, 1.0F) : 0.0F) * static_cast<float>(kStations - 1);
    const auto kBefore = std::min(static_cast<std::size_t>(kAt), kStations - 2);
    return {kBefore, kAt - static_cast<float>(kBefore)};
}

using Stations = std::array<float, kStations>;

void add(Stations& into, Station at, float value) noexcept {
    into.at(at.first) += value * (1 - at.second);
    into.at(at.first + 1) += value * at.second;
}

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

/// The middle line through `points`, each at its own of `stations`; what they
/// weigh there comes into `weights`.
std::array<Stations, 3>
middlesOf(std::span<const BodyPoint> points, std::span<const Station> stations, Stations& weights) noexcept {
    weights = {};
    std::array<Stations, 3> middles{};
    for (std::size_t at = 0; at < points.size(); ++at) {
        const float kWeight = weightOf(points[at]);
        add(weights, stations[at], kWeight);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            add(middles.at(axis), stations[at], points[at].place.at(axis) * kWeight);
        }
    }
    smooth(weights);
    for (Stations& axis : middles) {
        smooth(axis);
        divide(axis, weights, 0);
    }
    return middles;
}

/// Where the middle line comes nearest to a particle, not far from `from`. Of
/// stretches as near as each other, to a particle's size, it is the middle: were
/// it one of them, the least move could make it the other.
Station nearestTo(const BodyPoint& point, Station from, const std::array<Stations, 3>& middles) noexcept {
    std::array<float, (2 * kSought) + 1> fars{};
    std::array<float, (2 * kSought) + 1> places{};
    const std::size_t kFirst = from.first > kSought ? from.first - kSought : 0;
    const std::size_t kCount = std::min(from.first + kSought, kStations - 2) + 1 - kFirst;
    float least = std::numeric_limits<float>::infinity();
    for (std::size_t at = 0; at < kCount; ++at) {
        Vector way{};
        Vector away{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const Stations& kMiddle = middles.at(axis);
            way.at(axis) = kMiddle.at(kFirst + at + 1) - kMiddle.at(kFirst + at);
            away.at(axis) = point.place.at(axis) - kMiddle.at(kFirst + at);
        }
        const float kLong = dot(way, way);
        const float kOn = kLong > 0 ? std::clamp(dot(away, way) / kLong, 0.0F, 1.0F) : 0.0F;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            away.at(axis) -= way.at(axis) * kOn;
        }
        fars.at(at) = dot(away, away);
        places.at(at) = static_cast<float>(kFirst + at) + kOn;
        least = std::min(least, fars.at(at));
    }
    const float kAsNear = std::max(point.radius * point.radius, 1e-6F);
    float sum = 0;
    float counted = 0;
    for (std::size_t at = 0; at < kCount; ++at) {
        const float kNear = std::max(1 - ((fars.at(at) - least) / kAsNear), 0.0F);
        sum += kNear * kNear * places.at(at);
        counted += kNear * kNear;
    }
    const float kPlace = sum / counted;
    const auto kBefore = std::min(static_cast<std::size_t>(kPlace), kStations - 2);
    return {kBefore, kPlace - static_cast<float>(kBefore)};
}

} // namespace

void placeInBody(std::span<const BodyPoint> given, std::vector<Across>& made) {
    made.assign(given.size(), Across{});
    if (given.empty()) {
        return;
    }
    // From one of them, so that a body far off is as exact as one at hand.
    std::vector<BodyPoint> points{given.begin(), given.end()};
    for (BodyPoint& point : points) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            point.place.at(axis) -= given.front().place.at(axis);
        }
    }
    const auto kAt = [](const Stations& from, Station at) {
        return std::lerp(from.at(at.first), from.at(at.first + 1), at.second);
    };
    float oldest = 0;
    for (const BodyPoint& kPoint : points) {
        oldest = std::max(oldest, kPoint.age);
    }
    std::vector<Station> stations;
    stations.reserve(points.size());
    for (const BodyPoint& kPoint : points) {
        stations.push_back(stationOf(kPoint.age, oldest));
    }
    // The age gives a first line. Wind that is not even carries particles of
    // one age to places far apart, and one judged by where its age should be
    // faces the wrong way, a hard disc in the body. So each goes to the place
    // of the line it is nearest to, the line is made anew from there, and each
    // goes to that.
    Stations weights{};
    std::array<Stations, 3> middles = middlesOf(points, stations, weights);
    const auto kSeek = [&] {
        for (std::size_t at = 0; at < points.size(); ++at) {
            stations[at] = nearestTo(points[at], stationOf(points[at].age, oldest), middles);
        }
    };
    kSeek();
    middles = middlesOf(points, stations, weights);
    kSeek();
    // How far each is from the middle line. Two of one age are not at one
    // place along it, so of the way along a line much longer than the body is
    // wide only little counts.
    Stations widths{};
    std::vector<Vector> aways;
    aways.reserve(points.size());
    weights = {};
    for (std::size_t at = 0; at < points.size(); ++at) {
        const BodyPoint& kPoint = points[at];
        const Station kStation = stations[at];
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
        add(weights, kStation, weightOf(kPoint));
        add(widths, kStation, weightOf(kPoint) * (dot(away, away) + (0.25F * kPoint.radius * kPoint.radius)));
    }
    smooth(weights);
    smooth(widths);
    divide(widths, weights, 1);
    for (std::size_t at = 0; at < points.size(); ++at) {
        const Vector& kAway = aways[at];
        // A little past the mean square distance is where a body ends.
        const float kEdge = std::max(1.4F * std::sqrt(kAt(widths, stations[at])), 1e-3F);
        const float kFar = std::sqrt(dot(kAway, kAway)) / kEdge;
        const float kHeld = kFar > kFarthestAcross ? kFarthestAcross / kFar : 1;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made[at].place.at(axis) = kAway.at(axis) / kEdge * kHeld;
        }
        made[at].radius = std::min(points[at].radius / kEdge, kWidestAcross);
    }
}

} // namespace rawframe::particles
