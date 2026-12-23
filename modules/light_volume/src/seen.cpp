#include "rawframe/light_volume/seen.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace rawframe::light_volume {

namespace {

/// The rays asked across a way, evenly over its square.
constexpr std::size_t kRaysAcross = 4;
/// How often the backs close by in a way count against how far a place sees there: a
/// quarter of the way takes all of it.
constexpr double kBackCounts = 4;
constexpr std::size_t kAcross = kWaysAcross * kRaysAcross;
/// How many panes a ray goes through before it is taken as stopped.
constexpr std::uint32_t kMostPanes = 16;

/// The direction at a place of the half above unfolded, both from -1 to 1,
/// and how much of all directions a small square there has, by the square's
/// own size.
Way unfolded(float u, float v) noexcept {
    const float kX = (u + v) / 2;
    const float kZ = (u - v) / 2;
    const float kY = 1 - std::abs(kX) - std::abs(kZ);
    const float kLength = std::sqrt((kX * kX) + (kY * kY) + (kZ * kZ));
    return Way{.toward = {kX / kLength, kY / kLength, kZ / kLength}, .share = 1 / (kLength * kLength * kLength)};
}

struct Rays {
    std::array<Way, 2 * kAcross * kAcross> each{};
    std::array<Way, kWays> ways{};
};

std::size_t wayAt(std::size_t ray) noexcept {
    // The rays below follow those above, as the ways do.
    return ((ray / kAcross / kRaysAcross) * kWaysAcross) + (ray % kAcross / kRaysAcross);
}

Rays made() noexcept {
    Rays rays;
    double all = 0;
    for (std::size_t at = 0; at < rays.each.size(); ++at) {
        const auto kAlong = [](std::size_t place) {
            return ((static_cast<float>(place) + 0.5F) * 2 / static_cast<float>(kAcross)) - 1;
        };
        Way& ray = rays.each.at(at);
        ray = unfolded(kAlong(at % kAcross), kAlong(at / kAcross % kAcross));
        ray.toward[1] = at < rays.each.size() / 2 ? ray.toward[1] : -ray.toward[1];
        all += rays.each.at(at).share;
    }
    for (std::size_t at = 0; at < rays.each.size(); ++at) {
        Way& ray = rays.each.at(at);
        ray.share = static_cast<float>(ray.share / all);
        Way& way = rays.ways.at(wayAt(at));
        way.share += ray.share;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            way.toward.at(axis) += ray.toward.at(axis) * ray.share;
        }
    }
    for (Way& way : rays.ways) {
        const float kLength = std::sqrt((way.toward[0] * way.toward[0]) + (way.toward[1] * way.toward[1]) +
                                        (way.toward[2] * way.toward[2]));
        for (float& each : way.toward) {
            each /= kLength;
        }
    }
    return rays;
}

const Rays& rays() noexcept {
    static const Rays kRays = made();
    return kRays;
}

std::uint8_t in255ths(double share) noexcept {
    return static_cast<std::uint8_t>(std::clamp(std::floor((share * 255) + 0.5), 0.0, 255.0));
}

} // namespace

const std::array<Way, kWays>& ways() noexcept {
    return rays().ways;
}

Vector3 within(std::size_t way, std::uint8_t from) noexcept {
    const auto kAlong = [](std::size_t place, std::uint32_t sixteenths) {
        return ((static_cast<float>(place) + ((static_cast<float>(sixteenths) + 0.5F) / 16)) * 2 /
                static_cast<float>(kWaysAcross)) -
               1;
    };
    Vector3 toward =
        unfolded(kAlong(way % kWaysAcross, from & 15U), kAlong(way / kWaysAcross % kWaysAcross, from >> 4U)).toward;
    toward[1] = way < kWays / 2 ? toward[1] : -toward[1];
    return toward;
}

std::size_t wayOf(const Vector3& toward) noexcept {
    const float kAll = std::abs(toward[0]) + std::abs(toward[1]) + std::abs(toward[2]);
    if (!(kAll > 0)) {
        return 0;
    }
    const auto kPlace = [](float along) {
        return static_cast<std::size_t>(std::clamp(
            (along + 1) * 0.5F * static_cast<float>(kWaysAcross), 0.0F, static_cast<float>(kWaysAcross) - 1));
    };
    const std::size_t kHalf = toward[1] < 0 ? kWays / 2 : 0;
    return kHalf + (kPlace((toward[0] - toward[2]) / kAll) * kWaysAcross) + kPlace((toward[0] + toward[2]) / kAll);
}

Seen seenFrom(const Tracer& tracer, std::span<const Skin> skins, const Vector3& at, float farthest) noexcept {
    std::array<double, kWays> outside{};
    std::array<double, kWays> distance{};
    std::array<std::array<double, 2>, kWays> from{};
    std::array<double, kWays> nearBacks{};
    double met = 0;
    double behind = 0;
    for (std::size_t each = 0; each < rays().each.size(); ++each) {
        const Way& kRay = rays().each.at(each);
        Vector3 start = at;
        float gone = 0;
        float comes = 1;
        float first = farthest;
        double near = 0;
        for (std::uint32_t pane = 0;; ++pane) {
            const auto kMet = tracer.met(start, kRay.toward, std::numeric_limits<float>::max());
            if (!kMet.has_value()) {
                break;
            }
            const Skin kSkin = kMet->face < skins.size() ? skins[kMet->face] : Skin{};
            comes *= kSkin.through;
            if (kSkin.through <= 0 || pane == kMostPanes) {
                comes = 0;
                first = std::min(gone + kMet->along, farthest);
                met += kRay.share;
                if (kMet->back && !kSkin.sheet) {
                    behind += kRay.share;
                    near = first < farthest / 2 ? kRay.share : 0;
                }
                break;
            }
            // Past the pane, by more than its place is rounded by.
            const float kOn = kMet->along + std::max(1e-4F, (gone + kMet->along) * 1e-5F);
            gone += kOn;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                start.at(axis) = at.at(axis) + (kRay.toward.at(axis) * gone);
            }
        }
        const std::size_t kWay = wayAt(each);
        const double kComes = double{comes} * kRay.share;
        outside.at(kWay) += kComes;
        from.at(kWay)[0] += kComes * ((static_cast<double>(each % kRaysAcross) + 0.5) / kRaysAcross);
        from.at(kWay)[1] += kComes * ((static_cast<double>(each / kAcross % kRaysAcross) + 0.5) / kRaysAcross);
        distance.at(kWay) += double{first} * kRay.share;
        nearBacks.at(kWay) += near;
    }
    Seen seen{.backs = static_cast<std::uint8_t>(met > 0 ? std::lround(128 * behind / met) : 0)};
    for (std::size_t way = 0; way < kWays; ++way) {
        seen.outside.at(way) = in255ths(outside.at(way) / ways().at(way).share);
        const auto kSixteenths = [&](std::size_t axis) {
            return outside.at(way) > 0
                       ? static_cast<std::uint32_t>(std::min(from.at(way).at(axis) / outside.at(way) * 16, 15.0))
                       : 8U;
        };
        seen.from.at(way) = static_cast<std::uint8_t>(kSixteenths(0) | (kSixteenths(1) << 4U));
        // A place close behind a wall's back stands outside the room there, or
        // in the wall, so it sees nothing that way and gives that room nothing.
        const double kFront = std::max(1 - (kBackCounts * nearBacks.at(way) / ways().at(way).share), 0.0);
        seen.distance.at(way) = in255ths(kFront * distance.at(way) / ways().at(way).share / farthest);
    }
    return seen;
}

} // namespace rawframe::light_volume
