#include "rawframe/light_volume/volume.h"

#include <algorithm>
#include <cmath>

namespace rawframe::light_volume {

namespace {

/// The nine harmonics toward `way`.
std::array<float, 9> harmonics(const Vector3& way) noexcept {
    const auto [kX, kY, kZ] = way;
    return {0.282095F,
            0.488603F * kY,
            0.488603F * kZ,
            0.488603F * kX,
            1.092548F * kX * kY,
            1.092548F * kY * kZ,
            0.315392F * ((3 * kZ * kZ) - 1),
            1.092548F * kX * kZ,
            0.546274F * ((kX * kX) - (kY * kY))};
}

/// What a surface that takes light by the cosine keeps of each, over pi.
constexpr std::array<float, 9> kKept = {1, 2.0F / 3, 2.0F / 3, 2.0F / 3, 0.25F, 0.25F, 0.25F, 0.25F, 0.25F};
constexpr float kAllAround = 12.5663706F;

/// A place that sees so many backs lies inside something.
constexpr std::uint8_t kMostBacks = 64;

/// How far before the box's sides the first and the last place of a row
/// stand, in lengths between two: near enough that a wall is lit as at the
/// wall, and not in it.
constexpr float kBefore = 0.1F;

float apartAlong(const Volume& volume, std::size_t axis) noexcept {
    return 2 * volume.half.at(axis) / (static_cast<float>(volume.count.at(axis) - 1) + (2 * kBefore));
}

} // namespace

Vector3 along(const Terms& coming, const Vector3& way) noexcept {
    const std::array<float, 9> kBy = harmonics(way);
    Vector3 light{};
    for (std::size_t color = 0; color < 3; ++color) {
        for (std::size_t term = 0; term < 9; ++term) {
            light.at(color) += coming.at(term).at(color) * kBy.at(term);
        }
    }
    return light;
}

Vector3 taken(const Terms& terms, const Vector3& normal) noexcept {
    Vector3 light = along(terms, normal);
    for (float& color : light) {
        color = std::max(color, 0.0F);
    }
    return light;
}

Terms comingOf(const Terms& terms) noexcept {
    Terms coming = terms;
    for (std::size_t term = 0; term < 9; ++term) {
        for (float& color : coming.at(term)) {
            color /= kKept.at(term);
        }
    }
    return coming;
}

std::array<std::uint32_t, 3> countsOf(const Vector3& half, float apart) noexcept {
    std::array<std::uint32_t, 3> counts{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        counts.at(axis) =
            std::max(2U, 1 + static_cast<std::uint32_t>(std::ceil((2 * half.at(axis) / apart) - (2 * kBefore))));
    }
    return counts;
}

float farthestOf(const Volume& volume) noexcept {
    return 2 *
           std::sqrt((apartAlong(volume, 0) * apartAlong(volume, 0)) + (apartAlong(volume, 1) * apartAlong(volume, 1)) +
                     (apartAlong(volume, 2) * apartAlong(volume, 2)));
}

Vector3 placeOf(const Volume& volume, std::size_t at) noexcept {
    const std::array<std::size_t, 3> kAt = {
        at % volume.count[0], at / volume.count[0] % volume.count[1], at / volume.count[0] / volume.count[1]};
    Vector3 place{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        place.at(axis) =
            ((static_cast<float>(kAt.at(axis)) + kBefore) * apartAlong(volume, axis)) - volume.half.at(axis);
    }
    return place;
}

Volume volumeOf(const Tracer& tracer, std::span<const Skin> skins, const Vector3& half, float apart) {
    Volume volume{.half = half, .count = countsOf(half, apart)};
    const std::size_t kPlaces = std::size_t{volume.count[0]} * volume.count[1] * volume.count[2];
    const float kFarthest = farthestOf(volume);
    volume.seen.reserve(kPlaces);
    for (std::size_t at = 0; at < kPlaces; ++at) {
        volume.seen.push_back(seenFrom(tracer, skins, placeOf(volume, at), kFarthest));
    }
    return volume;
}

Terms litBy(const Seen& seen, const std::function<Vector3(const Vector3&)>& outside) {
    Terms terms{};
    for (std::size_t each = 0; each < kWays; ++each) {
        if (seen.outside.at(each) == 0) {
            continue;
        }
        const Way& kWay = ways().at(each);
        const Vector3 kFrom = within(each, seen.from.at(each));
        const std::array<float, 9> kBy = harmonics(kFrom);
        const Vector3 kLight = outside(kFrom);
        const float kShare = static_cast<float>(seen.outside.at(each)) / 255 * kWay.share * kAllAround;
        for (std::size_t term = 0; term < 9; ++term) {
            for (std::size_t color = 0; color < 3; ++color) {
                terms.at(term).at(color) += kLight.at(color) * kShare * kBy.at(term) * kKept.at(term);
            }
        }
    }
    return terms;
}

Round roundOf(const Volume& volume, const Vector3& point) noexcept {
    std::array<std::size_t, 3> low{};
    Vector3 within{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kAlong = std::clamp(((point.at(axis) + volume.half.at(axis)) / apartAlong(volume, axis)) - kBefore,
                                        0.0F,
                                        static_cast<float>(volume.count.at(axis) - 1));
        low.at(axis) = std::min(static_cast<std::size_t>(kAlong), std::size_t{volume.count.at(axis)} - 2);
        within.at(axis) = kAlong - static_cast<float>(low.at(axis));
    }
    Round round;
    float whole = 0;
    const float kFarthest = farthestOf(volume);
    for (std::size_t corner = 0; corner < 8; ++corner) {
        const std::array<std::size_t, 3> kUp = {corner & 1U, (corner >> 1U) & 1U, corner >> 2U};
        const std::size_t kAt =
            low[0] + kUp[0] + (volume.count[0] * (low[1] + kUp[1] + (volume.count[1] * (low[2] + kUp[2]))));
        const Seen& kSeen = volume.seen[kAt];
        const Vector3 kPlace = placeOf(volume, kAt);
        const Vector3 kToward = {point[0] - kPlace[0], point[1] - kPlace[1], point[2] - kPlace[2]};
        const float kFar = std::sqrt((kToward[0] * kToward[0]) + (kToward[1] * kToward[1]) + (kToward[2] * kToward[2]));
        const float kSees = static_cast<float>(kSeen.distance.at(wayOf(kToward))) / 255 * kFarthest;
        float share = 1;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            share *= kUp.at(axis) == 1 ? within.at(axis) : 1 - within.at(axis);
        }
        share = std::max(share, 1e-3F);
        // What stands nearer to the place than the point hides it. It still
        // counts where no other place does, and so little otherwise that open
        // sky does not show in a cellar, a ten thousandth as light.
        const float kPast = std::clamp((kFar - kSees) / std::max(0.25F * kSees, 1e-3F), 0.0F, 1.0F);
        share *= std::max((1 - kPast) * (1 - kPast), 1e-7F);
        share *= kSeen.backs > kMostBacks ? 1e-4F : 1.0F;
        round.at.at(corner) = kAt;
        round.share.at(corner) = share;
        whole += share;
    }
    for (float& share : round.share) {
        share /= whole;
    }
    return round;
}

Vector3
lightAt(const Volume& volume, std::span<const Terms> terms, const Vector3& point, const Vector3& normal) noexcept {
    // A surface asks a little before itself, so that a wall's own places
    // stand before it.
    Vector3 asked = point;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        asked.at(axis) += normal.at(axis) * kBefore * apartAlong(volume, axis);
    }
    const Round kRound = roundOf(volume, asked);
    Terms sum{};
    for (std::size_t corner = 0; corner < 8; ++corner) {
        for (std::size_t term = 0; term < 9; ++term) {
            for (std::size_t color = 0; color < 3; ++color) {
                sum.at(term).at(color) += terms[kRound.at.at(corner)].at(term).at(color) * kRound.share.at(corner);
            }
        }
    }
    return taken(sum, normal);
}

} // namespace rawframe::light_volume
