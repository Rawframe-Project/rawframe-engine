#include "lights.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <tuple>
#include <utility>

namespace rawframe::render_scene {

namespace {

/// How much more a light that had squares in the frame before counts.
constexpr float kSquareKept = 1.25F;

/// A Morton index's column and row.
std::pair<std::uint32_t, std::uint32_t> mortonOf(std::uint64_t index) noexcept {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    for (std::uint32_t bit = 0; bit < 32; ++bit) {
        x |= static_cast<std::uint32_t>((index >> (2 * bit)) & 1U) << bit;
        y |= static_cast<std::uint32_t>((index >> ((2 * bit) + 1)) & 1U) << bit;
    }
    return {x, y};
}

/// The models within a square's view and the light's reach, in draw
/// order, into its run of casters.
void cast(SceneLightShadows& out,
          ShadowSlot& slot,
          float range,
          std::span<const ShadowCandidate> candidates,
          const SceneLimits& limits) {
    slot.firstCaster = static_cast<std::uint32_t>(out.casters.size());
    const float kSlant = std::sqrt(1 + (slot.tangent * slot.tangent));
    for (const ShadowCandidate& kCandidate : candidates) {
        const Vector kFrom = {kCandidate.center[0] - slot.position[0],
                              kCandidate.center[1] - slot.position[1],
                              kCandidate.center[2] - slot.position[2]};
        const auto kDot = [&kFrom](const Vector& axis) {
            return (axis[0] * kFrom[0]) + (axis[1] * kFrom[1]) + (axis[2] * kFrom[2]);
        };
        const float kRadius = kCandidate.radius;
        const float kAhead = kDot(slot.forward);
        const float kAcross = kDot(slot.right);
        const float kUpward = kDot(slot.up);
        const float kAway = std::sqrt((kFrom[0] * kFrom[0]) + (kFrom[1] * kFrom[1]) + (kFrom[2] * kFrom[2]));
        if (kAway - kRadius > range || kAhead + kRadius < slot.near ||
            (kAcross - (slot.tangent * kAhead)) / kSlant > kRadius ||
            (-kAcross - (slot.tangent * kAhead)) / kSlant > kRadius ||
            (kUpward - (slot.tangent * kAhead)) / kSlant > kRadius ||
            (-kUpward - (slot.tangent * kAhead)) / kSlant > kRadius) {
            continue;
        }
        if (out.casters.size() == limits.maximumModels) {
            ++out.overLimit;
            continue;
        }
        out.casters.push_back(kCandidate.draw);
    }
    slot.casterCount = static_cast<std::uint32_t>(out.casters.size()) - slot.firstCaster;
}

} // namespace

ShadowSlot shadowSlotOf(const SceneLight& light, std::uint32_t face) noexcept {
    ShadowSlot slot{.position = light.position, .near = std::min(0.05F, light.range / 2)};
    Vector up{0, 1, 0};
    if (light.spot) {
        slot.forward = light.direction;
        slot.tangent = std::tan(std::min(std::acos(std::clamp(light.cosOuter, -1.0F, 1.0F)), 1.5F));
        up = std::abs(slot.forward[1]) < 0.99F ? Vector{0, 1, 0} : Vector{1, 0, 0};
    } else {
        constexpr std::array<Vector, 6> kFaces = {
            {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
        slot.forward = kFaces[face];
        slot.tangent = 1;
        up = face == 2 || face == 3 ? Vector{0, 0, 1} : Vector{0, 1, 0};
    }
    slot.right = normalized(cross(slot.forward, up));
    slot.up = cross(slot.right, slot.forward);
    // Across and up over the distance ahead, depth the near plane over
    // it: reversed-Z with no far plane, as the view's.
    const auto kDot = [&slot](const Vector& axis) {
        return (axis[0] * slot.position[0]) + (axis[1] * slot.position[1]) + (axis[2] * slot.position[2]);
    };
    for (std::size_t column = 0; column < 3; ++column) {
        slot.viewProjection[(column * 4) + 0] = slot.right[column] / slot.tangent;
        slot.viewProjection[(column * 4) + 1] = slot.up[column] / slot.tangent;
        slot.viewProjection[(column * 4) + 3] = slot.forward[column];
    }
    slot.viewProjection[12] = -kDot(slot.right) / slot.tangent;
    slot.viewProjection[13] = -kDot(slot.up) / slot.tangent;
    slot.viewProjection[14] = slot.near;
    slot.viewProjection[15] = -kDot(slot.forward);
    return slot;
}

void clusterLights(SceneFrame& frame,
                   std::span<const LightInstance> punctual,
                   const SceneCamera& camera,
                   const std::array<Vector, 3>& axes,
                   const ViewShape& view,
                   const SceneLimits& limits,
                   std::vector<ShadowAsker>& shadowed,
                   std::vector<ClusterName>& named) {
    const bool sees = view.sees;
    frame.clusters.near = view.near;
    const std::vector<ShadowAsker> kBefore = std::exchange(shadowed, {});
    std::vector<const LightInstance*> ordered;
    for (const LightInstance& light : punctual) {
        ordered.push_back(&light);
    }
    std::ranges::sort(ordered, [](const LightInstance* left, const LightInstance* right) {
        return std::tuple{left->entity, left->spot} < std::tuple{right->entity, right->spot};
    });
    for (const LightInstance* instance : ordered) {
        const SpotLight& kLight = instance->light;
        const bool kFinite = std::isfinite(kLight.lumens) && std::isfinite(kLight.range) &&
                             std::isfinite(kLight.inner) && std::isfinite(kLight.outer) &&
                             std::ranges::all_of(instance->position,
                                                 [](double value) {
                                                     return std::isfinite(value);
                                                 }) &&
                             std::ranges::all_of(instance->rotation, [](float value) {
                                 return std::isfinite(value);
                             });
        if (!sees || !kFinite || kLight.lumens <= 0 || kLight.range <= 0) {
            ++frame.lightsCulled;
            continue;
        }
        const Vector kPlace = {static_cast<float>(instance->position[0] - camera.eye[0]),
                               static_cast<float>(instance->position[1] - camera.eye[1]),
                               static_cast<float>(instance->position[2] - camera.eye[2])};
        const float kRange = kLight.range;
        if (outsideView(axes, view, kPlace, kRange)) {
            ++frame.lightsCulled;
            continue;
        }
        if (frame.lights3d.size() == limits.maximumLights) {
            ++frame.lightsOverLimit;
            continue;
        }
        const Vector kColor = colorOf(kLight.color);
        // Lumens to candela: over the sphere for a point,
        // over π for a spot.
        const float kCandela =
            kLight.lumens / (instance->spot ? std::numbers::pi_v<float> : 4 * std::numbers::pi_v<float>);
        SceneLight made{.position = kPlace,
                        .range = kRange,
                        .intensity = {kColor[0] * kCandela, kColor[1] * kCandela, kColor[2] * kCandela},
                        .spot = instance->spot};
        if (instance->spot) {
            const bool kTurned = std::ranges::any_of(instance->rotation, [](float value) {
                return value != 0;
            });
            const std::array<Vector, 3> kTurn = turnOf(kTurned ? instance->rotation : std::array<float, 4>{0, 0, 0, 1});
            made.direction = normalized({-kTurn[2][0], -kTurn[2][1], -kTurn[2][2]});
            const float kOuter = std::clamp(kLight.outer, 0.0F, std::numbers::pi_v<float>);
            const float kInner = std::clamp(kLight.inner, 0.0F, kOuter);
            made.cosOuter = std::cos(kOuter);
            made.cosInner = std::max(std::cos(kInner), made.cosOuter + 0.0001F);
        }
        const auto kIndex = static_cast<std::uint32_t>(frame.lights3d.size());
        frame.lights3d.push_back(made);
        const auto kHad = std::ranges::find_if(kBefore, [instance](const ShadowAsker& asker) {
            return asker.entity == instance->entity && asker.spot == instance->spot;
        });
        shadowed.push_back({.entity = instance->entity,
                            .spot = instance->spot,
                            .asks = kLight.shadows,
                            .side = kHad != kBefore.end() ? kHad->side : 0});
        // Its slices, and the tiles between the lines from the eye that
        // touch its sphere.
        nameSphere(frame.clusters, axes, view, kPlace, kRange, ClusterItem::Light, kIndex, named);
    }
}

void shadowLights(SceneFrame& frame,
                  std::vector<ShadowAsker>& shadowed,
                  std::span<const ShadowCandidate> candidates,
                  const LightShadowSettings& atlas,
                  const SceneLimits& limits) {
    SceneLightShadows& out = frame.lightShadows;
    out.side = 0;
    out.slots.clear();
    out.casters.clear();
    out.evicted = 0;
    out.overLimit = 0;
    const LightShadowSettings& kAtlas = atlas;
    std::vector<std::pair<float, std::uint32_t>> asking;
    for (std::uint32_t at = 0; at < frame.lights3d.size(); ++at) {
        if (!shadowed[at].asks) {
            shadowed[at].side = 0;
            continue;
        }
        const SceneLight& kLight = frame.lights3d[at];
        const float kAway =
            std::sqrt((kLight.position[0] * kLight.position[0]) + (kLight.position[1] * kLight.position[1]) +
                      (kLight.position[2] * kLight.position[2]));
        const float kCover = kLight.range / std::max(kAway, kLight.range);
        asking.emplace_back(shadowed[at].side > 0 ? kCover * kSquareKept : kCover, at);
    }
    std::ranges::stable_sort(asking, std::greater{}, &std::pair<float, std::uint32_t>::first);
    const std::uint64_t kCells = kAtlas.smallest > 0 ? kAtlas.side / kAtlas.smallest : 0;
    std::uint64_t used = 0;
    // What those that still wait take at the least: kept free for them, up to
    // half of the atlas, so that the first do not take all of it.
    std::uint64_t waiting = 0;
    for (std::size_t at = 0; at < std::min(asking.size(), limits.maximumShadowedLights); ++at) {
        waiting += frame.lights3d[asking[at].second].spot ? 1 : 6;
    }
    // Light, side: in the order granted.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> granted;
    const auto kEarned = [&kAtlas](float cover) {
        std::uint32_t side = kAtlas.largest;
        for (float earned = 0.5F; side > kAtlas.smallest && cover < earned; earned /= 2) {
            side /= 2;
        }
        return side;
    };
    for (const auto& [kCounts, kAt] : asking) {
        const std::uint32_t kHad = std::exchange(shadowed[kAt].side, 0);
        if (granted.size() == limits.maximumShadowedLights || kCells == 0) {
            ++out.evicted;
            continue;
        }
        // What it counts is a quarter over its cover where it had squares.
        std::uint32_t side = kHad > 0
                                 ? std::clamp(kHad, kEarned(kCounts / (kSquareKept * kSquareKept)), kEarned(kCounts))
                                 : kEarned(kCounts);
        const std::uint64_t kFaces = frame.lights3d[kAt].spot ? 1 : 6;
        waiting -= std::min(waiting, kFaces);
        const std::uint64_t kKept = std::min(waiting, kCells * kCells / 2);
        while (side > kAtlas.smallest &&
               used + kKept + (kFaces * (side / kAtlas.smallest) * (side / kAtlas.smallest)) > kCells * kCells) {
            side /= 2;
        }
        if (used + kFaces > kCells * kCells) {
            ++out.evicted;
            continue;
        }
        used += kFaces * (side / kAtlas.smallest) * (side / kAtlas.smallest);
        granted.emplace_back(kAt, side);
        shadowed[kAt].side = side;
    }
    if (granted.empty()) {
        return;
    }
    out.side = kAtlas.side;
    std::ranges::stable_sort(granted, std::greater{}, &std::pair<std::uint32_t, std::uint32_t>::second);
    std::uint64_t cursor = 0;
    for (const auto& [kAt, kSide] : granted) {
        SceneLight& light = frame.lights3d[kAt];
        light.shadowSlot = static_cast<std::uint32_t>(out.slots.size());
        light.shadowSlots = light.spot ? 1 : 6;
        for (std::uint32_t face = 0; face < light.shadowSlots; ++face) {
            const auto [kX, kY] = mortonOf(cursor);
            cursor += std::uint64_t{kSide / kAtlas.smallest} * (kSide / kAtlas.smallest);
            ShadowSlot slot = shadowSlotOf(light, face);
            slot.x = kX * kAtlas.smallest;
            slot.y = kY * kAtlas.smallest;
            slot.side = kSide;
            cast(out, slot, light.range, candidates, limits);
            out.slots.push_back(slot);
        }
    }
}

} // namespace rawframe::render_scene
