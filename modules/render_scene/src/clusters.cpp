#include "clusters.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>
#include "rawframe/base/texel_measuring.h"

namespace rawframe::render_scene {

namespace {

/// From the least to the most.
using Span = std::pair<float, float>;

/// The slice a depth ahead falls in: nearer than the clusters' near is
/// the first, farther than their far the last, exponential between.
std::uint32_t sliceOf(const SceneClusters& clusters, float ahead) noexcept {
    if (ahead <= clusters.near) {
        return 0;
    }
    const float kSlice =
        std::log(ahead / clusters.near) * static_cast<float>(clusters.slices) / std::log(clusters.far / clusters.near);
    return std::min(static_cast<std::uint32_t>(kSlice), clusters.slices - 1);
}

} // namespace

bool outsideView(const std::array<Vector, 3>& axes,
                 const ViewShape& view,
                 const Vector& center,
                 float radius) noexcept {
    const auto& [kRight, kUp, kForward] = axes;
    const auto kDot = [&center](const Vector& axis) {
        return (axis[0] * center[0]) + (axis[1] * center[1]) + (axis[2] * center[2]);
    };
    const float kAcross = kDot(kRight);
    const float kUpward = kDot(kUp);
    const float kAhead = kDot(kForward);
    const float kWide = std::atan(std::tan(view.half) * view.aspect);
    return kAhead + radius < view.near || (kUpward * std::cos(view.half)) - (kAhead * std::sin(view.half)) > radius ||
           (-kUpward * std::cos(view.half)) - (kAhead * std::sin(view.half)) > radius ||
           (kAcross * std::cos(kWide)) - (kAhead * std::sin(kWide)) > radius ||
           (-kAcross * std::cos(kWide)) - (kAhead * std::sin(kWide)) > radius;
}

static void nameSphereBefore(const SceneClusters& clusters,
                const std::array<Vector, 3>& axes,
                const ViewShape& view,
                const Vector& center,
                float radius,
                ClusterItem item,
                std::uint32_t index,
                std::vector<ClusterName>& named) {
    const auto& [kRight, kUp, kForward] = axes;
    const auto kDot = [&center](const Vector& axis) {
        return (axis[0] * center[0]) + (axis[1] * center[1]) + (axis[2] * center[2]);
    };
    const float kAcross = kDot(kRight);
    const float kUpward = kDot(kUp);
    const float kAhead = kDot(kForward);
    const float kTanY = std::tan(view.half);
    const float kTanX = kTanY * view.aspect;
    const float kNearest = std::max(kAhead - radius, view.near);
    const float kFarthest = std::max(kAhead + radius, kNearest);
    const auto kTouching = [kAhead, radius](float along, float tangent) {
        if (kAhead <= radius) {
            return std::pair{-1.0F, 1.0F};
        }
        const float kSquare = (kAhead * kAhead) - (radius * radius);
        const float kSpread = radius * std::sqrt((along * along) + kSquare);
        return std::pair{((along * kAhead) - kSpread) / kSquare / tangent,
                         ((along * kAhead) + kSpread) / kSquare / tangent};
    };
    const auto [left, right] = kTouching(kAcross, kTanX);
    const auto [bottom, top] = kTouching(kUpward, kTanY);
    const auto kTile = [](float ndc, bool downward, std::uint32_t tiles) {
        const float kAt = (downward ? 0.5F - (ndc * 0.5F) : (ndc * 0.5F) + 0.5F) * static_cast<float>(tiles);
        return static_cast<std::uint32_t>(std::clamp(kAt, 0.0F, static_cast<float>(tiles - 1)));
    };
    const std::uint32_t kX0 = kTile(left, false, clusters.tilesX);
    const std::uint32_t kX1 = kTile(right, false, clusters.tilesX);
    const std::uint32_t kY0 = kTile(top, true, clusters.tilesY);
    const std::uint32_t kY1 = kTile(bottom, true, clusters.tilesY);
    for (std::uint32_t slice = sliceOf(clusters, kNearest); slice <= sliceOf(clusters, kFarthest); ++slice) {
        for (std::uint32_t y = kY0; y <= kY1; ++y) {
            for (std::uint32_t x = kX0; x <= kX1; ++x) {
                named.push_back(
                    {.cluster = (((slice * clusters.tilesY) + y) * clusters.tilesX) + x, .item = item, .index = index});
            }
        }
    }
}

void nameReach(const SceneClusters& clusters,
               const std::array<Vector, 3>& axes,
               const ViewShape& view,
               const ClusterReach& reach,
               ClusterItem item,
               std::uint32_t index,
               std::vector<ClusterName>& named) {
    if (base::texel.on && base::texelTurn() == 0) {
        nameSphereBefore(clusters, axes, view, reach.center, reach.radius, item, index, named);
        return;
    }
    const auto kSeen = [&axes](const Vector& way) {
        Vector made{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made[axis] = (axes[axis][0] * way[0]) + (axes[axis][1] * way[1]) + (axes[axis][2] * way[2]);
        }
        return made;
    };
    // Across, up and ahead, as the clusters lie.
    const Vector kCenter = kSeen(reach.center);
    const Vector kAlong = kSeen(reach.along);
    const float kTanY = std::tan(view.half);
    const float kTanX = kTanY * view.aspect;
    const float kNearest = std::max(kCenter[2] - reach.radius, view.near);
    const float kFarthest = std::max(kCenter[2] + reach.radius, kNearest);
    const std::uint32_t kLast = sliceOf(clusters, kFarthest);
    const auto kDepthOf = [&clusters](std::uint32_t slice) {
        return clusters.near *
               std::pow(clusters.far / clusters.near, static_cast<float>(slice) / static_cast<float>(clusters.slices));
    };
    // How far a place is from a span.
    const auto kOutside = [](float place, const Span& span) {
        return std::max({span.first - place, place - span.second, 0.0F});
    };
    // A cone wider than a half space lies outside no ball by its side.
    const bool kCone = reach.cosine > 0;
    const float kSine = std::sqrt(std::max(1 - (reach.cosine * reach.cosine), 0.0F));
    for (std::uint32_t slice = sliceOf(clusters, kNearest); slice <= kLast; ++slice) {
        // The last slice has no end.
        const Span kDepths = {kDepthOf(slice),
                              slice + 1 == clusters.slices ? std::max(clusters.far, kFarthest) : kDepthOf(slice + 1)};
        const float kDeep = kOutside(kCenter[2], kDepths);
        // Where the lines from the eye at `from` and `to` of the view's half
        // width lie across the slice.
        const auto kSpread = [&kDepths](float from, float to) {
            return Span{std::min(from * kDepths.first, from * kDepths.second),
                        std::max(to * kDepths.first, to * kDepths.second)};
        };
        const auto kEdge = [](std::uint32_t tile, std::uint32_t tiles) {
            return (2 * static_cast<float>(tile) / static_cast<float>(tiles)) - 1;
        };
        for (std::uint32_t y = 0; y < clusters.tilesY; ++y) {
            const Span kHeights = kSpread(-kEdge(y + 1, clusters.tilesY) * kTanY, -kEdge(y, clusters.tilesY) * kTanY);
            const float kHigh = kOutside(kCenter[1], kHeights);
            const float kSquare = (reach.radius * reach.radius) - (kDeep * kDeep) - (kHigh * kHigh);
            if (kSquare < 0) {
                continue;
            }
            // What of the ball is left there, and the tiles it lies in.
            const float kLeft = kCenter[0] - std::sqrt(kSquare);
            const float kRight = kCenter[0] + std::sqrt(kSquare);
            const float kFrom = kLeft / (kLeft < 0 ? kDepths.first : kDepths.second) / kTanX;
            const float kTo = kRight / (kRight > 0 ? kDepths.first : kDepths.second) / kTanX;
            if (kFrom > 1 || kTo < -1) {
                continue;
            }
            const auto kTile = [&clusters](float place) {
                const auto kTiles = static_cast<float>(clusters.tilesX);
                return static_cast<std::uint32_t>(std::clamp((place + 1) * 0.5F * kTiles, 0.0F, kTiles - 1));
            };
            for (std::uint32_t x = kTile(kFrom); x <= kTile(kTo); ++x) {
                if (kCone) {
                    // The ball round the cluster, against the cone's side and
                    // its back (Wronski's test).
                    const Span kWidths =
                        kSpread(kEdge(x, clusters.tilesX) * kTanX, kEdge(x + 1, clusters.tilesX) * kTanX);
                    const std::array<Span, 3> kCell = {kWidths, kHeights, kDepths};
                    float ball = 0;
                    float away = 0;
                    float ahead = 0;
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        const float kHalf = (kCell[axis].second - kCell[axis].first) / 2;
                        const float kOff = kCell[axis].first + kHalf - kCenter[axis];
                        ball += kHalf * kHalf;
                        away += kOff * kOff;
                        ahead += kOff * kAlong[axis];
                    }
                    ball = std::sqrt(ball);
                    const float kAside = std::sqrt(std::max(away - (ahead * ahead), 0.0F));
                    if ((reach.cosine * kAside) - (kSine * ahead) > ball || ahead < -ball) {
                        continue;
                    }
                }
                named.push_back(
                    {.cluster = (((slice * clusters.tilesY) + y) * clusters.tilesX) + x, .item = item, .index = index});
            }
        }
    }
}

void packClusters(SceneFrame& frame, std::vector<ClusterName>& named, const SceneLimits& limits) {
    SceneClusters& clusters = frame.clusters;
    const std::uint32_t kCount = clusters.tilesX * clusters.tilesY * clusters.slices;
    clusters.ranges.assign(std::size_t{kCount} * 4, 0);
    clusters.indices.clear();
    const std::array<std::size_t, 3> kLimits = {
        limits.maximumLightsPerCluster, limits.maximumDecalsPerCluster, limits.maximumProbesPerCluster};
    // Placed by counting rather than sorted: each class of each
    // cluster counted, the first named up to its limit, so each one's place
    // is known, then each name put in its place in the order named. A
    // stable sort of every name each frame was a tenth of a client's own
    // time.
    for (const ClusterName& name : named) {
        std::uint32_t& count =
            clusters.ranges[(std::size_t{name.cluster} * 4) + 1 + static_cast<std::size_t>(name.item)];
        if (count == kLimits[static_cast<std::size_t>(name.item)]) {
            ++frame.clusterOverflow;
        } else {
            ++count;
        }
    }
    std::vector<std::uint32_t> next(std::size_t{kCount} * 3);
    std::uint32_t placed = 0;
    for (std::size_t cluster = 0; cluster < kCount; ++cluster) {
        clusters.ranges[cluster * 4] = placed;
        for (std::size_t kind = 0; kind < 3; ++kind) {
            next[(cluster * 3) + kind] = placed;
            placed += clusters.ranges[(cluster * 4) + 1 + kind];
        }
    }
    clusters.indices.resize(placed);
    for (const ClusterName& name : named) {
        const std::size_t kCluster = name.cluster;
        const auto kKind = static_cast<std::size_t>(name.item);
        std::uint32_t& at = next[(kCluster * 3) + kKind];
        // Its class's end: past it, the name was one over the limit.
        std::uint32_t end = clusters.ranges[kCluster * 4];
        for (std::size_t kind = 0; kind <= kKind; ++kind) {
            end += clusters.ranges[(kCluster * 4) + 1 + kind];
        }
        if (at < end) {
            clusters.indices[at] = name.index;
            ++at;
        }
    }
}

} // namespace rawframe::render_scene
