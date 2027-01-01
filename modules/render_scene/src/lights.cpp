#include "lights.h"

#include "resting.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <ranges>
#include <span>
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

/// Those of `candidates`, which the light reaches, within a square's view, in draw
/// order, and into `ranges` what of each is.
std::vector<SlotCaster> castersOf(const ShadowSlot& slot,
                                  float range,
                                  std::span<const ShadowCandidate* const> candidates,
                                  std::vector<Range>& ranges) {
    std::vector<SlotCaster> casters;
    // The four sides of its view, each way out, through the light.
    std::array<Vector, 4> sides{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kBack = slot.tangent * slot.forward[axis];
        sides[0][axis] = slot.right[axis] - kBack;
        sides[1][axis] = -slot.right[axis] - kBack;
        sides[2][axis] = slot.up[axis] - kBack;
        sides[3][axis] = -slot.up[axis] - kBack;
    }
    const float kSlanted = std::sqrt(1 + (slot.tangent * slot.tangent));
    const auto kFromLight = [&slot](const Vector& center) {
        return Vector{center[0] - slot.position[0], center[1] - slot.position[1], center[2] - slot.position[2]};
    };
    const auto kPast = [&](const Vector& center, float radius) {
        const Vector kFrom = kFromLight(center);
        return dotOf(kFrom, kFrom) > (range + radius) * (range + radius) ||
               dotOf(kFrom, slot.forward) + radius < slot.near ||
               std::ranges::any_of(
                   sides,
                   [&](const Vector& side) {
                       return dotOf(side, kFrom) > radius * kSlanted;
                   });
    };
    // Half a texel where it is nearest.
    const auto kFine = [&](const Vector& center, float radius) {
        const Vector kFrom = kFromLight(center);
        return std::max(std::sqrt(dotOf(kFrom, kFrom)) - radius, slot.near) * slot.tangent /
               static_cast<float>(std::max(slot.side, 1U));
    };
    for (const ShadowCandidate* const candidate : candidates) {
        const ShadowCandidate& kCandidate = *candidate;
        const Vector kFrom = {kCandidate.center[0] - slot.position[0],
                              kCandidate.center[1] - slot.position[1],
                              kCandidate.center[2] - slot.position[2]};
        const auto kDot = [&kFrom](const Vector& axis) {
            return (axis[0] * kFrom[0]) + (axis[1] * kFrom[1]) + (axis[2] * kFrom[2]);
        };
        // How far it reaches is asked only where its middle is not enough.
        const float kAhead = kDot(slot.forward);
        if ((kAhead < slot.near && kAhead + kCandidate.along(slot.forward) < slot.near) ||
            std::ranges::any_of(sides, [&](const Vector& side) {
                const float kOut = kDot(side);
                return kOut > 0 && kOut > kCandidate.along(side);
            })) {
            continue;
        }
        SlotCaster caster{.of = &kCandidate, .firstRange = ranges.size()};
        kCandidate.cast(kFine, kPast, [&ranges](const Range& run) {
            ranges.push_back(run);
        });
        caster.rangeCount = ranges.size() - caster.firstRange;
        if (caster.rangeCount != 0) {
            casters.push_back(caster);
        }
    }
    return casters;
}

/// The models that `light` reaches, in draw order, into `reached`: asked once for its
/// six squares.
void reachedBy(const SceneLight& light,
               std::span<const ShadowCandidate> candidates,
               std::vector<const ShadowCandidate*>& reached) {
    reached.clear();
    for (const ShadowCandidate& candidate : candidates) {
        const Vector kFrom = {candidate.center[0] - light.position[0],
                              candidate.center[1] - light.position[1],
                              candidate.center[2] - light.position[2]};
        if (std::sqrt(dotOf(kFrom, kFrom)) - candidate.radius <= light.range &&
            candidate.within(light.position, light.range)) {
            reached.push_back(&candidate);
        }
    }
}

} // namespace

float ShadowCandidate::along(const Vector& way) const noexcept {
    float box = 0;
    for (const Vector& kHalf : half) {
        box += std::abs((kHalf[0] * way[0]) + (kHalf[1] * way[1]) + (kHalf[2] * way[2]));
    }
    return std::min(box, radius * std::sqrt((way[0] * way[0]) + (way[1] * way[1]) + (way[2] * way[2])));
}

bool ShadowCandidate::within(const Vector& place, float reach) const noexcept {
    // From the box's nearest point.
    Vector off = {place[0] - center[0], place[1] - center[1], place[2] - center[2]};
    for (const Vector& kHalf : half) {
        const float kSquare = (kHalf[0] * kHalf[0]) + (kHalf[1] * kHalf[1]) + (kHalf[2] * kHalf[2]);
        const float kAlong = (off[0] * kHalf[0]) + (off[1] * kHalf[1]) + (off[2] * kHalf[2]);
        const float kShare = kSquare > 0 ? std::clamp(kAlong / kSquare, -1.0F, 1.0F) : 0.0F;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            off[axis] -= kShare * kHalf[axis];
        }
    }
    return (off[0] * off[0]) + (off[1] * off[1]) + (off[2] * off[2]) <= reach * reach;
}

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
        const std::array<Vector, 3> kTurn = turnOf(light.turn);
        const auto kTurned = [&kTurn](const Vector& way) {
            Vector turned{};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                turned[axis] = (kTurn[0][axis] * way[0]) + (kTurn[1][axis] * way[1]) + (kTurn[2][axis] * way[2]);
            }
            return turned;
        };
        slot.forward = kTurned(kFaces[face]);
        slot.tangent = 1;
        up = kTurned(face == 2 || face == 3 ? Vector{0, 0, 1} : Vector{0, 1, 0});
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
                   std::span<const ClosedRoom> rooms,
                   std::vector<ShadowAsker>& shadowed,
                   std::vector<ClusterName>& named) {
    const bool sees = view.sees;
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
        const ClosedRoom* const kRoom = instance->crosses ? nullptr : roomAt(rooms, kPlace);
        if (outsideView(axes, view, kPlace, kRange) || (kRoom != nullptr && kRoom->unseen)) {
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
                        .spot = instance->spot,
                        .radius = std::isfinite(kLight.radius) ? std::clamp(kLight.radius, 0.0F, kRange / 2) : 0.0F,
                        .shine = std::isfinite(kLight.drawn) ? 1 - std::clamp(kLight.drawn, 0.0F, 1.0F) : 1.0F,
                        .room = kRoom != nullptr ? kRoom->probe.room : 0,
                        .crosses = instance->crosses};
        if (std::ranges::any_of(instance->rotation, [](float value) {
                return value != 0;
            })) {
            made.turn = instance->rotation;
        }
        if (instance->spot) {
            const std::array<Vector, 3> kTurn = turnOf(made.turn);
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
        nameReach(frame.clusters,
                  axes,
                  view,
                  {.center = kPlace, .radius = kRange, .along = made.direction, .cosine = made.cosOuter},
                  ClusterItem::Light,
                  kIndex,
                  named);
    }
}

namespace {

/// The finest edge a lamp with a size draws, a meter from it, as a part of the
/// lamp's radius: what lies closer to a surface than that hardly shows.
constexpr float kFinestEdge = 1.0F / 15;

/// A lamp that casts: how much it counts, its light, its faces, and the side of
/// its squares, now and as its cover earns.
struct Sharer {
    float counts = 0;
    std::uint32_t at = 0;
    std::uint32_t faces = 0;
    std::uint32_t side = 0;
    std::uint32_t earned = 0;
};

/// `sharers`, those that count most first, their squares' sides shared out of
/// `cells` of the `smallest` side, which hold every one at that side. Each
/// keeps what it had. Where those that came leave too little, the last give up
/// half of theirs. Then what is free goes to the first that earn more, but for
/// an eighth of the atlas, so that one that comes takes nothing from another.
/// Past that a lamp takes from one that has more and counts a quarter less.
void shareOut(std::span<Sharer> sharers, std::uint64_t cells, std::uint32_t smallest) {
    const auto kTakes = [smallest](const Sharer& sharer, std::uint32_t side) {
        return sharer.faces * std::uint64_t{side / smallest} * (side / smallest);
    };
    std::uint64_t used = 0;
    for (const Sharer& sharer : sharers) {
        used += kTakes(sharer, sharer.side);
    }
    const auto kHalve = [&used, &kTakes](Sharer& sharer) {
        used -= kTakes(sharer, sharer.side) - kTakes(sharer, sharer.side / 2);
        sharer.side /= 2;
    };
    for (Sharer& last : std::views::reverse(sharers)) {
        while (used > cells && last.side > smallest) {
            kHalve(last);
        }
    }
    const std::uint64_t kShared = cells - (cells / 8);
    for (Sharer& sharer : sharers) {
        while (sharer.side < sharer.earned) {
            const std::uint64_t kMore = kTakes(sharer, sharer.side * 2) - kTakes(sharer, sharer.side);
            const auto kGives = [&sharer](const Sharer& last) {
                return last.side > sharer.side && last.counts * kSquareKept < sharer.counts;
            };
            std::uint64_t given = 0;
            for (const Sharer& last : sharers) {
                given += kGives(last) ? kTakes(last, last.side) - kTakes(last, sharer.side) : 0;
            }
            if (used + kMore > kShared + given) {
                break;
            }
            for (Sharer& last : std::views::reverse(sharers)) {
                while (used + kMore > kShared && kGives(last)) {
                    kHalve(last);
                }
            }
            used += kMore;
            sharer.side *= 2;
        }
    }
}

} // namespace

void shadowLights(SceneFrame& frame,
                  std::vector<ShadowAsker>& shadowed,
                  std::span<const ShadowCandidate> candidates,
                  const LightShadowSettings& atlas,
                  const SceneLimits& limits,
                  RestingCasters& resting) {
    resting.begin();
    SceneLightShadows& out = frame.lightShadows;
    out.side = 0;
    out.slots.clear();
    out.casters.clear();
    out.evicted = 0;
    out.overLimit = 0;
    const std::uint64_t kAcross = atlas.smallest > 0 ? atlas.side / atlas.smallest : 0;
    const std::uint64_t kCells = kAcross * kAcross;
    const auto kEarned = [&atlas](float cover) {
        std::uint32_t side = atlas.largest;
        for (float earned = 0.5F; side > atlas.smallest && cover < earned; earned /= 2) {
            side /= 2;
        }
        return side;
    };
    std::vector<Range> ranges;
    std::vector<const ShadowCandidate*> reached;
    std::vector<Sharer> asking;
    for (std::uint32_t at = 0; at < frame.lights3d.size(); ++at) {
        const std::uint32_t kHad = std::exchange(shadowed[at].side, 0);
        if (!shadowed[at].asks) {
            continue;
        }
        const SceneLight& kLight = frame.lights3d[at];
        const float kAway =
            std::sqrt((kLight.position[0] * kLight.position[0]) + (kLight.position[1] * kLight.position[1]) +
                      (kLight.position[2] * kLight.position[2]));
        const float kCover = kLight.range / std::max(kAway, 0.01F);
        // A square with more texels than its lamp's soft edges show is not asked
        // for, and leaves the atlas to the others. Not in a view that has no
        // soft edges.
        std::uint32_t most = atlas.largest;
        if (kLight.radius > 0 && shadesSoftly(frame)) {
            const float kWide =
                2 * std::tan(kLight.spot ? std::acos(std::max(kLight.cosOuter, 0.05F)) : std::numbers::pi_v<float> / 4);
            most = atlas.smallest;
            while (most < atlas.largest && kWide / static_cast<float>(most) > kLight.radius * kFinestEdge) {
                most *= 2;
            }
        }
        // One that had squares keeps their side until it earns another by a
        // quarter more than it takes, or less.
        const std::uint32_t kSide =
            std::min(most,
                     kHad > 0 ? std::clamp(kHad, kEarned(kCover / kSquareKept), kEarned(kCover * kSquareKept))
                              : kEarned(kCover));
        asking.push_back({.counts = kHad > 0 ? kCover * kSquareKept : kCover,
                          .at = at,
                          .faces = kLight.spot ? 1U : 6U,
                          .side = std::min(std::max(kHad, atlas.smallest), kSide),
                          .earned = kSide});
    }
    std::ranges::stable_sort(asking, std::greater{}, &Sharer::counts);
    // Those the atlas holds at the least side, by how much they count.
    std::uint64_t taken = 0;
    std::vector<Sharer> granted;
    for (const Sharer& sharer : asking) {
        if (granted.size() == limits.maximumShadowedLights || taken + sharer.faces > kCells) {
            ++out.evicted;
            continue;
        }
        taken += sharer.faces;
        granted.push_back(sharer);
    }
    if (granted.empty()) {
        return;
    }
    shareOut(granted, kCells, atlas.smallest);
    out.side = atlas.side;
    std::ranges::sort(granted, [](const Sharer& left, const Sharer& right) {
        return left.side != right.side ? left.side > right.side : left.at < right.at;
    });
    std::uint64_t cursor = 0;
    for (const Sharer& sharer : granted) {
        shadowed[sharer.at].side = sharer.side;
        SceneLight& light = frame.lights3d[sharer.at];
        light.shadowSlot = static_cast<std::uint32_t>(out.slots.size());
        light.shadowSlots = light.spot ? 1 : 6;
        reachedBy(light, candidates, reached);
        for (std::uint32_t face = 0; face < light.shadowSlots; ++face) {
            const auto [kX, kY] = mortonOf(cursor);
            cursor += std::uint64_t{sharer.side / atlas.smallest} * (sharer.side / atlas.smallest);
            ShadowSlot slot = shadowSlotOf(light, face);
            slot.x = kX * atlas.smallest;
            slot.y = kY * atlas.smallest;
            slot.side = sharer.side;
            ranges.clear();
            std::vector<SlotCaster> casters = castersOf(slot, light.range, reached, ranges);
            const std::size_t kRoom = limits.maximumModels - out.casters.size();
            while (!casters.empty() && casters.back().firstRange + casters.back().rangeCount > kRoom) {
                out.overLimit += casters.back().rangeCount;
                casters.pop_back();
            }
            const std::size_t kStill =
                resting.sort(slot, shadowed[sharer.at].entity, light.spot ? 6 : face, casters, ranges, frame);
            slot.firstCaster = static_cast<std::uint32_t>(out.casters.size());
            for (std::size_t each = 0; each < casters.size(); ++each) {
                for (const Range& kRange :
                     std::span{ranges}.subspan(casters[each].firstRange, casters[each].rangeCount)) {
                    SceneDraw& caster = out.casters.emplace_back(*casters[each].of->draw);
                    caster.firstIndex = kRange.firstIndex;
                    caster.indexCount = kRange.indexCount;
                }
                slot.casterCount = static_cast<std::uint32_t>(out.casters.size()) - slot.firstCaster;
                slot.stillCount = each < kStill ? slot.casterCount : slot.stillCount;
            }
            out.slots.push_back(slot);
        }
    }
}

} // namespace rawframe::render_scene
