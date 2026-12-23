#include "rawframe/light_volume/trace.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace rawframe::light_volume {

namespace {

constexpr std::uint32_t kFacesOfABox = 4;
/// Boxes are halved, so none lies deeper than the bits of a count.
constexpr std::size_t kDeepest = 64;

Vector3 lessBy(const Vector3& a, const Vector3& b) noexcept {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

double dot(const Vector3& a, const std::array<double, 3>& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

std::array<double, 3> cross(const Vector3& a, const Vector3& b) noexcept {
    return {(double{a[1]} * b[2]) - (double{a[2]} * b[1]),
            (double{a[2]} * b[0]) - (double{a[0]} * b[2]),
            (double{a[0]} * b[1]) - (double{a[1]} * b[0])};
}

bool isFinite(const Face& face) noexcept {
    return std::ranges::all_of(face.corners, [](const Vector3& corner) {
        return std::ranges::all_of(corner, [](float each) {
            return std::isfinite(each);
        });
    });
}

float middleOf(const Face& face, std::size_t axis) noexcept {
    return (face.corners[0].at(axis) / 3) + (face.corners[1].at(axis) / 3) + (face.corners[2].at(axis) / 3);
}

} // namespace

Tracer::Tracer(std::span<const Face> faces) {
    std::vector<std::uint32_t> places;
    places.reserve(faces.size());
    for (std::uint32_t at = 0; at < faces.size(); ++at) {
        if (isFinite(faces[at])) {
            places.push_back(at);
        }
    }
    places_ = std::move(places);
    faces_.assign(faces.begin(), faces.end());
    if (!places_.empty()) {
        boxes_.emplace_back();
        fill(0, 0, static_cast<std::uint32_t>(places_.size()));
    }
    std::vector<Face> sorted;
    sorted.reserve(places_.size());
    for (const std::uint32_t kPlace : places_) {
        sorted.push_back(faces_[kPlace]);
    }
    faces_ = std::move(sorted);
}

void Tracer::fill(std::uint32_t box, std::uint32_t first, std::uint32_t count) {
    const std::span<std::uint32_t> kHere = std::span{places_}.subspan(first, count);
    Box made{.low = faces_[kHere[0]].corners[0], .high = faces_[kHere[0]].corners[0]};
    Vector3 least{};
    Vector3 most{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        least.at(axis) = std::numeric_limits<float>::max();
        most.at(axis) = std::numeric_limits<float>::lowest();
        for (const std::uint32_t kPlace : kHere) {
            for (const Vector3& kCorner : faces_[kPlace].corners) {
                made.low.at(axis) = std::min(made.low.at(axis), kCorner.at(axis));
                made.high.at(axis) = std::max(made.high.at(axis), kCorner.at(axis));
            }
            least.at(axis) = std::min(least.at(axis), middleOf(faces_[kPlace], axis));
            most.at(axis) = std::max(most.at(axis), middleOf(faces_[kPlace], axis));
        }
    }
    if (count <= kFacesOfABox) {
        // In the span's order, so that the first of two met at one distance
        // is the one that came first.
        std::ranges::sort(kHere);
        made.second = first;
        made.count = count;
        boxes_[box] = made;
        return;
    }
    std::size_t axis = 0;
    for (std::size_t other = 1; other < 3; ++other) {
        if (most.at(other) - least.at(other) > most.at(axis) - least.at(axis)) {
            axis = other;
        }
    }
    const std::uint32_t kFirst = count / 2;
    // Two with one middle are told apart by their places, so that the halves
    // are the same whatever finds them.
    std::ranges::nth_element(kHere, kHere.begin() + kFirst, {}, [&](std::uint32_t place) {
        return std::pair{middleOf(faces_[place], axis), place};
    });
    const auto kNear = static_cast<std::uint32_t>(boxes_.size());
    boxes_.resize(boxes_.size() + 2);
    made.second = kNear;
    boxes_[box] = made;
    fill(kNear, first, kFirst);
    fill(kNear + 1, first + kFirst, count - kFirst);
}

std::optional<Meeting> Tracer::met(const Vector3& from, const Vector3& way, float most) const noexcept {
    if (boxes_.empty()) {
        return std::nullopt;
    }
    std::optional<Meeting> found;
    float nearest = most;
    const Vector3 kPer = {1 / way[0], 1 / way[1], 1 / way[2]};
    // Where the ray enters a box, or none where it does not before `nearest`.
    const auto kEnters = [&](const Box& box) -> std::optional<float> {
        float in = 0;
        float out = nearest;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            float low = (box.low.at(axis) - from.at(axis)) * kPer.at(axis);
            float high = (box.high.at(axis) - from.at(axis)) * kPer.at(axis);
            if (low > high) {
                std::swap(low, high);
            }
            // A way along a side of the box gives no number: that side then
            // says nothing. The box is taken a little larger, for the bits
            // lost.
            in = low * 0.9999995F > in ? low * 0.9999995F : in;
            out = high * 1.0000005F < out ? high * 1.0000005F : out;
        }
        return in <= out ? std::optional{in} : std::nullopt;
    };
    std::array<std::uint32_t, kDeepest> waiting{};
    std::size_t count = 1;
    while (count > 0) {
        const Box& kBox = boxes_[waiting.at(--count)];
        if (!kEnters(kBox).has_value()) {
            continue;
        }
        if (kBox.count == 0) {
            const auto kFirst = kEnters(boxes_[kBox.second]);
            const auto kSecond = kEnters(boxes_[kBox.second + 1]);
            const bool kSecondNearer = kFirst.has_value() && kSecond.has_value() && *kSecond < *kFirst;
            if (kSecond.has_value() && !kSecondNearer) {
                waiting.at(count++) = kBox.second + 1;
            }
            if (kFirst.has_value()) {
                waiting.at(count++) = kBox.second;
            }
            if (kSecondNearer) {
                waiting.at(count++) = kBox.second + 1;
            }
            continue;
        }
        for (std::uint32_t at = kBox.second; at < kBox.second + kBox.count; ++at) {
            // The volumes the ray spans with the face's edges: all of one
            // sign where it goes through. An edge that two faces share gives
            // both the same volume but for its sign, bit for bit.
            const Vector3 kA = lessBy(faces_[at].corners[0], from);
            const Vector3 kB = lessBy(faces_[at].corners[1], from);
            const Vector3 kC = lessBy(faces_[at].corners[2], from);
            const double kU = dot(way, cross(kC, kB));
            const double kV = dot(way, cross(kA, kC));
            const double kW = dot(way, cross(kB, kA));
            const bool kFront = kU >= 0 && kV >= 0 && kW >= 0;
            const bool kBack = kU <= 0 && kV <= 0 && kW <= 0;
            const double kAll = kU + kV + kW;
            if ((!kFront && !kBack) || kAll == 0) {
                continue;
            }
            std::array<double, 3> at3{};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                at3.at(axis) = ((kU * kA.at(axis)) + (kV * kB.at(axis)) + (kW * kC.at(axis))) / kAll;
            }
            const auto kAlong = static_cast<float>(dot(way, at3) / dot(way, {way[0], way[1], way[2]}));
            const bool kSooner =
                kAlong < nearest || (found.has_value() && kAlong == nearest && places_[at] < found->face);
            if (kAlong > 0 && kSooner) {
                nearest = kAlong;
                found = Meeting{.along = kAlong, .face = places_[at], .back = kBack && !kFront};
            }
        }
    }
    return found;
}

} // namespace rawframe::light_volume
