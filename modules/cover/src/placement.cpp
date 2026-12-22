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

float smooth(const Range& range, float value) noexcept {
    const auto kFrom = static_cast<float>(range.from);
    const auto kTo = static_cast<float>(range.to);
    const float kAt = std::clamp((value - kFrom) / (kTo - kFrom), 0.0F, 1.0F);
    return kAt * kAt * (3.0F - (2.0F * kAt));
}

/// Cells are worked out by blocks of so many a side, fixed to the World:
/// what is far from the origin is told for a block's corner alone, in
/// doubles, and floats measure from there.
constexpr std::int32_t kBlock = 32;

/// The corner of the block `cell` is in, along one axis.
constexpr std::int32_t cornerOf(std::int32_t cell) noexcept {
    return cell & ~(kBlock - 1);
}

using Flat = std::array<float, 2>;

/// Where a block's corner is in a drift's noise: the square, and how far
/// into it.
struct Square {
    std::array<std::int32_t, 2> whole{};
    Flat inside{};
    /// Squares to a meter.
    float scale = 0;
};

/// What a block's cells share: all of a cover's World they need.
struct Block {
    std::int32_t column = 0;
    std::int32_t row = 0;
    std::array<double, 2> corner{};
    /// The cleared lines, from the corner.
    std::vector<std::vector<Flat>> lines;
    /// One a kind; a kind that does not drift asks for none.
    std::vector<Square> squares;
};

Block blockOf(
    const Cover& cover, std::uint32_t ring, std::int32_t column, std::int32_t row, std::span<const Line> lines) {
    Block block{.column = cornerOf(column), .row = cornerOf(row), .corner = {}, .lines = {}, .squares = {}};
    block.corner = {block.column * cover.rings[ring].cell, block.row * cover.rings[ring].cell};
    for (std::size_t each = 0; each < std::min(cover.clears.size(), lines.size()); ++each) {
        std::vector<Flat>& line = block.lines.emplace_back();
        for (const std::array<double, 2>& point : lines[each]) {
            line.push_back(
                {static_cast<float>(point[0] - block.corner[0]), static_cast<float>(point[1] - block.corner[1])});
        }
    }
    for (const Kind& kind : cover.kinds) {
        Square& square = block.squares.emplace_back();
        if (!kind.drift.has_value()) {
            continue;
        }
        square.scale = static_cast<float>(1 / kind.drift->meters);
        for (std::size_t axis = 0; axis < 2; ++axis) {
            const double kAt = block.corner[axis] / kind.drift->meters;
            square.whole[axis] = wholeBelow(kAt);
            square.inside[axis] = static_cast<float>(std::clamp(kAt - square.whole[axis], 0.0, 1.0));
        }
    }
    return block;
}

/// A smooth noise from nought to one: a number at each corner of a square,
/// from the seed and `salt`, blended across it. `at` is meters from the
/// block's corner.
float noiseAt(std::uint32_t seed, std::uint32_t salt, const Square& square, const Flat& at) noexcept {
    const float kX = square.inside[0] + (at[0] * square.scale);
    const float kZ = square.inside[1] + (at[1] * square.scale);
    const float kLeft = std::floor(kX);
    const float kTop = std::floor(kZ);
    const std::int32_t kColumn = square.whole[0] + static_cast<std::int32_t>(kLeft);
    const std::int32_t kRow = square.whole[1] + static_cast<std::int32_t>(kTop);
    const float kAcross = kX - kLeft;
    const float kAlong = kZ - kTop;
    const auto kCorner = [&](std::int32_t column, std::int32_t row) {
        return unitOf(cellHash(seed, salt, kColumn + column, kRow + row));
    };
    const float kU = kAcross * kAcross * (3.0F - (2.0F * kAcross));
    const float kV = kAlong * kAlong * (3.0F - (2.0F * kAlong));
    const float kNear = kCorner(0, 0) + ((kCorner(1, 0) - kCorner(0, 0)) * kU);
    const float kFar = kCorner(0, 1) + ((kCorner(1, 1) - kCorner(0, 1)) * kU);
    return kNear + ((kFar - kNear) * kV);
}

/// How far `at` is from the line, squared; endless from none.
float apartSquared(std::span<const Flat> line, const Flat& at) noexcept {
    float least = std::numeric_limits<float>::infinity();
    for (std::size_t each = 0; each < line.size(); ++each) {
        const Flat& from = line[each];
        const Flat& to = line[std::min(each + 1, line.size() - 1)];
        const float kDx = to[0] - from[0];
        const float kDz = to[1] - from[1];
        const float kLong = (kDx * kDx) + (kDz * kDz);
        const float kPart =
            kLong > 0 ? std::clamp((((at[0] - from[0]) * kDx) + ((at[1] - from[1]) * kDz)) / kLong, 0.0F, 1.0F) : 0;
        const float kX = at[0] - (from[0] + (kDx * kPart));
        const float kZ = at[1] - (from[1] + (kDz * kPart));
        least = std::min(least, (kX * kX) + (kZ * kZ));
    }
    return least;
}

/// Where a cell's clump stands, from its block's corner, before it is known
/// whether one does. Kept off the cell's own edges, so two are never one on
/// the other.
Flat placeOf(const Ring& ring, const Block& block, const Draws& draws, std::int32_t column, std::int32_t row) noexcept {
    constexpr float kKept = 0.92F;
    constexpr float kEdge = 0.04F;
    const auto kCell = static_cast<float>(ring.cell);
    return {(static_cast<float>(column - block.column) + ((draws(Asked::Across) * kKept) + kEdge)) * kCell,
            (static_cast<float>(row - block.row) + ((draws(Asked::Along) * kKept) + kEdge)) * kCell};
}

/// The clump of a cell of `block`; `shares` has a place for each of `layers`.
std::optional<Clump> clumpIn(const Cover& cover,
                             std::uint32_t ring,
                             const Block& block,
                             const Draws& draws,
                             const Flat& at,
                             const Ground& ground,
                             std::span<const std::string_view> layers,
                             std::span<float> shares) {
    for (std::size_t each = 0; each < block.lines.size(); ++each) {
        const auto kMeters = static_cast<float>(cover.clears[each].meters);
        if (apartSquared(block.lines[each], at) < kMeters * kMeters) {
            return std::nullopt;
        }
    }
    const double kX = block.corner[0] + at[0];
    const double kZ = block.corner[1] + at[1];
    std::ranges::fill(shares, 0.0F);
    const std::optional<Ground::Point> kPoint = ground.at(kX, kZ, shares);
    if (!kPoint.has_value()) {
        return std::nullopt;
    }
    // One draw falls among every kind's shares laid end to end; past them
    // all, nothing grows.
    const float kDrawn = draws(Asked::Kind);
    float upTo = 0;
    for (std::uint32_t kind = 0; kind < cover.kinds.size(); ++kind) {
        const Kind& kKind = cover.kinds[kind];
        const float kGathered =
            kKind.drift.has_value()
                ? smooth(kKind.drift->range, noiseAt(cover.seed, 0x10000U + kind, block.squares[kind], at))
                : 1.0F;
        for (std::uint32_t growth = 0; growth < kKind.on.size(); ++growth) {
            const Growth& kGrowth = kKind.on[growth];
            const auto kLayer = static_cast<std::size_t>(std::ranges::find(layers, kGrowth.layer) - layers.begin());
            upTo += shares[kLayer] * static_cast<float>(kGrowth.share) * kGathered;
            if (kDrawn >= upTo) {
                continue;
            }
            // Its place was this kind's, whether it grows there or not: a
            // steep bank is bare, not another's, and so is a ring it has no
            // mesh for.
            if (!std::ranges::contains(kKind.draws, ring, &Draw::ring) ||
                (kKind.bare.has_value() && draws(Asked::Steepness) < smooth(*kKind.bare, kPoint->steepness))) {
                return std::nullopt;
            }
            const auto kLeast = static_cast<float>(kGrowth.least);
            constexpr float kTurn = 6.2831855F;
            return Clump{.x = kX,
                         .y = kPoint->height,
                         .z = kZ,
                         .height = kLeast + ((static_cast<float>(kGrowth.most) - kLeast) * draws(Asked::Height)),
                         .yaw = draws(Asked::Yaw) * kTurn,
                         .random = draws(Asked::Random),
                         .kind = kind,
                         .growth = growth};
        }
    }
    return std::nullopt;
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
    const Block kHere = blockOf(cover, ring, column, row, lines);
    const Draws kDraws = drawsOf(cover, ring, column, row);
    const std::vector<std::string_view> kLayers = layersOf(cover);
    std::vector<float> shares(kLayers.size());
    return clumpIn(
        cover, ring, kHere, kDraws, placeOf(cover.rings[ring], kHere, kDraws, column, row), ground, kLayers, shares);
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
    const std::vector<std::string_view> kLayers = layersOf(cover);
    std::vector<float> shares(kLayers.size());
    std::vector<Clump> shown;
    const auto kShow = [&](const Block& block, const Flat& from, std::int32_t column, std::int32_t row) {
        const Draws kDraws = drawsOf(cover, ring, column, row);
        const Flat kAt = placeOf(kRing, block, kDraws, column, row);
        const float kX = kAt[0] - from[0];
        const float kZ = kAt[1] - from[1];
        const float kFlat = (kX * kX) + (kZ * kZ);
        const auto kTo = static_cast<float>(kRing.to);
        // No nearer than it is across the ground, so the ground is not
        // asked for what is out of reach anyway.
        if (kFlat > kTo * kTo) {
            return;
        }
        const std::optional<Clump> kClump = clumpIn(cover, ring, block, kDraws, kAt, ground, kLayers, shares);
        if (!kClump.has_value()) {
            return;
        }
        const auto kUp = static_cast<float>(kClump->y - eye[1]);
        const float kApart = std::sqrt(kFlat + (kUp * kUp));
        // One draw against both edges: a ring comes in as the one before
        // it thins out.
        const auto kGone = [&](const Ring& of) {
            return smooth(Range{.from = of.from, .to = of.to}, kApart);
        };
        const float kIn = ring == 0 ? 1.0F : kGone(cover.rings[ring - 1]);
        if (kDraws(Asked::Thinning) < (1.0F - kGone(kRing)) * kIn) {
            shown.push_back(*kClump);
        }
    };
    for (std::int32_t top = cornerOf(kRow - kReach); top <= kRow + kReach; top += kBlock) {
        for (std::int32_t left = cornerOf(kColumn - kReach); left <= kColumn + kReach; left += kBlock) {
            const Block kHere = blockOf(cover, ring, left, top, lines);
            const Flat kFrom = {static_cast<float>(eye[0] - kHere.corner[0]),
                                static_cast<float>(eye[2] - kHere.corner[1])};
            for (std::int32_t row = top; row < top + kBlock; ++row) {
                for (std::int32_t column = left; column < left + kBlock; ++column) {
                    kShow(kHere, kFrom, column, row);
                }
            }
        }
    }
    return shown;
}

} // namespace rawframe::cover
