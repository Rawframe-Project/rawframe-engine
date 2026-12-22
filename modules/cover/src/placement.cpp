#include "rawframe/cover/placement.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace rawframe::cover {

namespace {

/// The draws of one cell, each by its place: what a clump is does not depend
/// on how many draws were taken before it.
enum class Asked : std::uint32_t {
    Across = 0,
    Along = 1,
    Thinning = 2,
    Kind = 3,
    Steepness = 4,
    Height = 5,
    Yaw = 6,
    Random = 7,
};

/// Every bit of `value` reaches every bit of the answer (murmur3's last
/// step), in whole numbers of 32 bits as every shader has them.
std::uint32_t mixed(std::uint32_t value) noexcept {
    value ^= value >> 16U;
    value *= 0x85EBCA6BU;
    value ^= value >> 13U;
    value *= 0xC2B2AE35U;
    return value ^ (value >> 16U);
}

std::uint32_t cellHash(std::uint32_t seed, std::uint32_t salt, std::int32_t column, std::int32_t row) noexcept {
    std::uint32_t hash = mixed(seed ^ (salt * 0x9E3779B9U));
    hash = mixed(hash ^ static_cast<std::uint32_t>(column));
    return mixed(hash + (static_cast<std::uint32_t>(row) * 0x9E3779B1U));
}

/// From nought up to one, never one: the 24 bits a float holds.
float unitOf(std::uint32_t hash) noexcept {
    return static_cast<float>(hash >> 8U) * 0x1.0p-24F;
}

struct Draws {
    std::uint32_t hash = 0;

    [[nodiscard]] float operator()(Asked asked) const noexcept {
        return unitOf(mixed(hash + ((static_cast<std::uint32_t>(asked) + 1U) * 0x9E3779B9U)));
    }
};

Draws drawsOf(const Cover& cover, std::uint32_t ring, std::int32_t column, std::int32_t row) noexcept {
    return Draws{cellHash(cover.seed, ring + 1U, column, row)};
}

/// The whole number at or below `value`, held where a cell's place and its
/// neighbors' fit 32 bits.
std::int32_t wholeBelow(double value) noexcept {
    constexpr double kMost = 1 << 30;
    return static_cast<std::int32_t>(std::floor(std::clamp(value, -kMost, kMost)));
}

float smooth(double from, double to, float value) noexcept {
    const float kAt = std::clamp((value - static_cast<float>(from)) / static_cast<float>(to - from), 0.0F, 1.0F);
    return kAt * kAt * (3.0F - (2.0F * kAt));
}

/// A smooth noise from nought to one: a number at each corner of a square
/// `meters` wide, from the seed and `salt`, blended across it.
float noiseAt(std::uint32_t seed, std::uint32_t salt, double x, double z, double meters) noexcept {
    const std::int32_t kColumn = wholeBelow(x / meters);
    const std::int32_t kRow = wholeBelow(z / meters);
    const auto kAcross = static_cast<float>((x / meters) - kColumn);
    const auto kAlong = static_cast<float>((z / meters) - kRow);
    const auto kCorner = [&](std::int32_t column, std::int32_t row) {
        return unitOf(cellHash(seed, salt, kColumn + column, kRow + row));
    };
    const float kU = kAcross * kAcross * (3.0F - (2.0F * kAcross));
    const float kV = kAlong * kAlong * (3.0F - (2.0F * kAlong));
    const float kNear = kCorner(0, 0) + ((kCorner(1, 0) - kCorner(0, 0)) * kU);
    const float kFar = kCorner(0, 1) + ((kCorner(1, 1) - kCorner(0, 1)) * kU);
    return kNear + ((kFar - kNear) * kV);
}

/// How far (x, z) is from the line, squared; endless from none.
double apartSquared(const Line& line, double x, double z) noexcept {
    double least = std::numeric_limits<double>::infinity();
    for (std::size_t each = 0; each < line.size(); ++each) {
        const std::array<double, 2>& from = line[each];
        const std::array<double, 2>& to = line[std::min(each + 1, line.size() - 1)];
        const double kDx = to[0] - from[0];
        const double kDz = to[1] - from[1];
        const double kLong = (kDx * kDx) + (kDz * kDz);
        const double kAt =
            kLong > 0 ? std::clamp((((x - from[0]) * kDx) + ((z - from[1]) * kDz)) / kLong, 0.0, 1.0) : 0;
        const double kX = x - (from[0] + (kDx * kAt));
        const double kZ = z - (from[1] + (kDz * kAt));
        least = std::min(least, (kX * kX) + (kZ * kZ));
    }
    return least;
}

/// Where a cell's clump stands, before it is known whether one does. Kept
/// off the cell's own edges, so two are never one on the other.
std::array<double, 2> placeOf(const Ring& ring, const Draws& draws, std::int32_t column, std::int32_t row) noexcept {
    constexpr float kKept = 0.92F;
    constexpr float kEdge = 0.04F;
    return {(column + static_cast<double>((draws(Asked::Across) * kKept) + kEdge)) * ring.cell,
            (row + static_cast<double>((draws(Asked::Along) * kKept) + kEdge)) * ring.cell};
}

} // namespace

std::vector<std::string_view> layersOf(const Cover& cover) {
    std::vector<std::string_view> layers;
    for (const Kind& kind : cover.kinds) {
        for (const Growth& growth : kind.on) {
            if (!std::ranges::contains(layers, std::string_view{growth.layer})) {
                layers.emplace_back(growth.layer);
            }
        }
    }
    return layers;
}

std::optional<Clump> clumpAt(const Cover& cover,
                             std::uint32_t ring,
                             std::int32_t column,
                             std::int32_t row,
                             const Ground& ground,
                             std::span<const Line> lines) {
    const Draws kDraws = drawsOf(cover, ring, column, row);
    const auto [kX, kZ] = placeOf(cover.rings[ring], kDraws, column, row);
    for (std::size_t each = 0; each < std::min(cover.clears.size(), lines.size()); ++each) {
        const double kMeters = cover.clears[each].meters;
        if (apartSquared(lines[each], kX, kZ) < kMeters * kMeters) {
            return std::nullopt;
        }
    }
    const std::vector<std::string_view> kLayers = layersOf(cover);
    std::vector<float> shares(kLayers.size(), 0.0F);
    const std::optional<Ground::Point> kPoint = ground.at(kX, kZ, shares);
    if (!kPoint.has_value()) {
        return std::nullopt;
    }
    // One draw falls among every kind's shares laid end to end; past them
    // all, nothing grows.
    const float kDrawn = kDraws(Asked::Kind);
    float upTo = 0;
    for (std::uint32_t kind = 0; kind < cover.kinds.size(); ++kind) {
        const Kind& kKind = cover.kinds[kind];
        const float kGathered = kKind.drift.has_value()
                                    ? smooth(kKind.drift->range.from,
                                             kKind.drift->range.to,
                                             noiseAt(cover.seed, 0x10000U + kind, kX, kZ, kKind.drift->meters))
                                    : 1.0F;
        for (std::uint32_t growth = 0; growth < kKind.on.size(); ++growth) {
            const Growth& kGrowth = kKind.on[growth];
            const auto kLayer = static_cast<std::size_t>(std::ranges::find(kLayers, kGrowth.layer) - kLayers.begin());
            upTo += shares[kLayer] * static_cast<float>(kGrowth.share) * kGathered;
            if (kDrawn >= upTo) {
                continue;
            }
            // Its place was this kind's, whether it grows there or not: a
            // steep bank is bare, not another's.
            if (kKind.bare.has_value() &&
                kDraws(Asked::Steepness) < smooth(kKind.bare->from, kKind.bare->to, kPoint->steepness)) {
                return std::nullopt;
            }
            const auto kLeast = static_cast<float>(kGrowth.least);
            constexpr float kTurn = 6.2831855F;
            return Clump{.x = kX,
                         .y = kPoint->height,
                         .z = kZ,
                         .height = kLeast + ((static_cast<float>(kGrowth.most) - kLeast) * kDraws(Asked::Height)),
                         .yaw = kDraws(Asked::Yaw) * kTurn,
                         .random = kDraws(Asked::Random),
                         .kind = kind,
                         .growth = growth};
        }
    }
    return std::nullopt;
}

std::vector<Clump> clumpsAround(const Cover& cover,
                                std::uint32_t ring,
                                const std::array<double, 3>& eye,
                                const Ground& ground,
                                std::span<const Line> lines) {
    const Ring& kRing = cover.rings[ring];
    const auto kReach = static_cast<std::int32_t>(std::ceil(kRing.to / kRing.cell)) + 1;
    const std::int32_t kColumn = wholeBelow(eye[0] / kRing.cell);
    const std::int32_t kRow = wholeBelow(eye[2] / kRing.cell);
    std::vector<Clump> shown;
    for (std::int32_t row = kRow - kReach; row <= kRow + kReach; ++row) {
        for (std::int32_t column = kColumn - kReach; column <= kColumn + kReach; ++column) {
            const Draws kDraws = drawsOf(cover, ring, column, row);
            const auto [kX, kZ] = placeOf(kRing, kDraws, column, row);
            const double kFlat = ((kX - eye[0]) * (kX - eye[0])) + ((kZ - eye[2]) * (kZ - eye[2]));
            // No nearer than it is across the ground, so the ground is not
            // asked for what is out of reach anyway.
            if (kFlat > kRing.to * kRing.to) {
                continue;
            }
            const std::optional<Clump> kClump = clumpAt(cover, ring, column, row, ground, lines);
            if (!kClump.has_value()) {
                continue;
            }
            const double kUp = kClump->y - eye[1];
            const auto kApart = static_cast<float>(std::sqrt(kFlat + (kUp * kUp)));
            // One draw against both edges: a ring comes in as the one before
            // it thins out.
            const float kOut = 1.0F - smooth(kRing.from, kRing.to, kApart);
            const float kIn = ring == 0 ? 1.0F : smooth(cover.rings[ring - 1].from, cover.rings[ring - 1].to, kApart);
            if (kDraws(Asked::Thinning) < kOut * kIn) {
                shown.push_back(*kClump);
            }
        }
    }
    return shown;
}

} // namespace rawframe::cover
