#include "panes.h"

#include "particles.h"
#include "runs.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

namespace rawframe::render_scene_gpu {

namespace {

/// What of the picture something takes, from -1 to 1 across and up it, and how
/// far ahead of the eye it begins and ends.
struct Taken {
    std::array<float, 2> least{1, 1};
    std::array<float, 2> most{-1, -1};
    float from = std::numeric_limits<float>::max();
    float to = 0;
};

/// Widens `taken` by what lies about `place` within `radius`.
void widen(Taken& taken, const std::array<float, 16>& by, const std::array<float, 3>& place, float radius) noexcept {
    std::array<float, 4> clip{};
    for (std::size_t row = 0; row < 4; ++row) {
        clip.at(row) =
            (by.at(row) * place[0]) + (by.at(4 + row) * place[1]) + (by.at(8 + row) * place[2]) + by.at(12 + row);
    }
    taken.from = std::min(taken.from, clip[3] - radius);
    taken.to = std::max(taken.to, clip[3] + radius);
    if (clip[3] - radius <= 0) {
        // It is about the eye: it may be seen anywhere.
        taken.least = {-1, -1};
        taken.most = {1, 1};
        return;
    }
    for (std::size_t axis = 0; axis < 2; ++axis) {
        // As wide as the projection makes a meter there.
        const float kWide = radius * std::hypot(by.at(axis), by.at(4 + axis), by.at(8 + axis));
        taken.least.at(axis) = std::min(taken.least.at(axis), (clip.at(axis) - kWide) / (clip[3] - radius));
        taken.least.at(axis) = std::min(taken.least.at(axis), (clip.at(axis) - kWide) / (clip[3] + radius));
        taken.most.at(axis) = std::max(taken.most.at(axis), (clip.at(axis) + kWide) / (clip[3] - radius));
        taken.most.at(axis) = std::max(taken.most.at(axis), (clip.at(axis) + kWide) / (clip[3] + radius));
    }
}

/// Widens `taken` by a box, by its `corners` in clip space, each axis's low ones
/// before its high ones: what of it is before the eye, cut where the near plane is.
void widen(Taken& taken, const std::array<std::array<float, 3>, 8>& corners, float near) noexcept {
    const auto kAdd = [&taken](const std::array<float, 3>& at) {
        for (std::size_t axis = 0; axis < 2; ++axis) {
            taken.least.at(axis) = std::min(taken.least.at(axis), at.at(axis) / at[2]);
            taken.most.at(axis) = std::max(taken.most.at(axis), at.at(axis) / at[2]);
        }
    };
    for (std::size_t corner = 0; corner < 8; ++corner) {
        const std::array<float, 3>& kFrom = corners.at(corner);
        taken.from = std::min(taken.from, kFrom[2]);
        taken.to = std::max(taken.to, kFrom[2]);
        if (kFrom[2] >= near) {
            kAdd(kFrom);
        }
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const std::array<float, 3>& kTo = corners.at(corner | (std::size_t{1} << axis));
            if ((kFrom[2] < near) == (kTo[2] < near)) {
                continue;
            }
            const float kAlong = (near - kFrom[2]) / (kTo[2] - kFrom[2]);
            kAdd({std::lerp(kFrom[0], kTo[0], kAlong), std::lerp(kFrom[1], kTo[1], kAlong), near});
        }
    }
}

/// Where on the picture both are seen: least and most across, then up.
[[nodiscard]] std::optional<std::array<float, 4>> bothOf(const Taken& one, const Taken& other) noexcept {
    const std::array<float, 4> kBoth = {std::max({one.least[0], other.least[0], -1.0F}),
                                        std::max({one.least[1], other.least[1], -1.0F}),
                                        std::min({one.most[0], other.most[0], 1.0F}),
                                        std::min({one.most[1], other.most[1], 1.0F})};
    return kBoth[0] <= kBoth[2] && kBoth[1] <= kBoth[3] ? std::optional{kBoth} : std::nullopt;
}

/// The farthest a particle's streak reaches from it, by the way the shader takes
/// it back (`cameIn` in particle.slang), which each second more only lengthens.
[[nodiscard]] float reachOf(const particles::EmitterDraw& emitter, const particles::ParticleRecord& record) noexcept {
    if (emitter.streak <= 0) {
        return 0;
    }
    // As the shader has it: past so many times its drag slows it by e, no farther.
    constexpr float kMostSlowed = 8;
    const float kBack =
        std::min({emitter.streak, record.through * emitter.lifetime, kMostSlowed / std::max(emitter.drag, 1e-3F)});
    const float kDrag = emitter.drag;
    float reach = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kPulled = std::abs(emitter.acceleration.at(axis));
        const float kFast = std::abs(record.velocity.at(axis));
        const float kFar = kDrag > 1e-3F ? ((kFast + (kPulled / kDrag)) * std::expm1(kDrag * kBack) / kDrag) +
                                               (kPulled / kDrag * kBack)
                                         : (kFast * kBack) + (0.5F * kPulled * kBack * kBack);
        reach += kFar * kFar;
    }
    return std::sqrt(reach);
}

[[nodiscard]] std::vector<Taken> panesOf(const render_scene::SceneFrame& frame,
                                         const std::map<std::uint64_t, const HeldMesh*>& usable,
                                         const std::array<float, 16>& by) {
    std::vector<Taken> panes;
    // The projection's own: what is as far ahead as this is on the near plane.
    const float kNear = std::max(by[14], 1e-4F);
    for (const render_scene::SceneDraw& kDraw : frame.draws) {
        if (lookOf(frame, kDraw.material).kind != Kind::Glass) {
            continue;
        }
        const auto kMesh = usable.find(kDraw.mesh);
        if (kMesh == usable.end() || kMesh->second->source->parts.empty()) {
            continue;
        }
        mesh::Bounds bounds = kMesh->second->source->parts.front().bounds;
        for (const mesh::Part& kPart : kMesh->second->source->parts) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                bounds.low.at(axis) = std::min(bounds.low.at(axis), kPart.bounds.low.at(axis));
                bounds.high.at(axis) = std::max(bounds.high.at(axis), kPart.bounds.high.at(axis));
            }
        }
        const auto kPlaced = [&kDraw](const std::array<float, 3>& at) {
            std::array<float, 3> place = {kDraw.model[12], kDraw.model[13], kDraw.model[14]};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                for (std::size_t into = 0; into < 3; ++into) {
                    place.at(into) += kDraw.model.at((4 * axis) + into) * at.at(axis);
                }
            }
            return place;
        };
        Taken pane;
        const bool kMoves = kDraw.material < frame.programs.size() && frame.programs[kDraw.material] != nullptr &&
                            frame.programs[kDraw.material]->moves;
        if (kDraw.joints != 0 || kMoves) {
            // It may leave the box it rests in: as far as the scene, which leaves
            // out what is not seen, takes it to reach.
            std::array<float, 3> middle{};
            float half = 0;
            float largest = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                middle.at(axis) = (bounds.low.at(axis) + bounds.high.at(axis)) / 2;
                const float kSide = (bounds.high.at(axis) - bounds.low.at(axis)) / 2;
                half += kSide * kSide;
                largest = std::max(largest,
                                   std::hypot(kDraw.model.at(4 * axis),
                                              kDraw.model.at((4 * axis) + 1),
                                              kDraw.model.at((4 * axis) + 2)));
            }
            widen(pane, by, kPlaced(middle), std::sqrt(half) * largest * (kDraw.joints != 0 ? 2.0F : 1.0F));
        } else {
            std::array<std::array<float, 3>, 8> corners{};
            for (std::size_t corner = 0; corner < 8; ++corner) {
                const std::array<float, 3> kPlace = kPlaced({(corner & 1U) != 0 ? bounds.high[0] : bounds.low[0],
                                                             (corner & 2U) != 0 ? bounds.high[1] : bounds.low[1],
                                                             (corner & 4U) != 0 ? bounds.high[2] : bounds.low[2]});
                for (const auto& [kInto, kRow] : {std::pair{0U, 0U}, std::pair{1U, 1U}, std::pair{2U, 3U}}) {
                    corners.at(corner).at(kInto) = (by.at(kRow) * kPlace[0]) + (by.at(4 + kRow) * kPlace[1]) +
                                                   (by.at(8 + kRow) * kPlace[2]) + by.at(12 + kRow);
                }
            }
            widen(pane, corners, kNear);
        }
        if (pane.to > 0) {
            panes.push_back(pane);
        }
    }
    return panes;
}

} // namespace

PaneSides paneSidesOf(const render_scene::SceneFrame& frame,
                      const std::map<std::uint64_t, const HeldMesh*>& usable,
                      const std::array<float, 16>& viewProjection,
                      std::uint32_t samples) {
    PaneSides sides;
    if (samples > 1 || (frame.particles.emitters.empty() && frame.particles.ribbons.empty())) {
        return sides;
    }
    const std::vector<Taken> kPanes = panesOf(frame, usable, viewProjection);
    if (kPanes.empty()) {
        return sides;
    }
    const auto kTell = [&](const Taken& taken) {
        // What lies as far as a pane does, to a rounding, may go to either side.
        constexpr float kSlack = 0.01F;
        for (const Taken& kPane : kPanes) {
            const std::optional<std::array<float, 4>> kBoth = taken.to > 0 ? bothOf(taken, kPane) : std::nullopt;
            if (!kBoth.has_value()) {
                continue;
            }
            sides.past = sides.past || taken.to > kPane.from - kSlack;
            if (taken.from < kPane.to + kSlack) {
                std::array<float, 4> over = sides.nearer.value_or(*kBoth);
                for (std::size_t axis = 0; axis < 2; ++axis) {
                    over.at(axis) = std::min(over.at(axis), kBoth->at(axis));
                    over.at(2 + axis) = std::max(over.at(2 + axis), kBoth->at(2 + axis));
                }
                sides.nearer = over;
            }
        }
    };
    const std::span<const particles::ParticleRecord> kRecords = frame.particles.records;
    for (const particles::EmitterDraw& kEmitter : frame.particles.emitters) {
        Taken taken;
        for (const particles::ParticleRecord& kRecord : kRecords.subspan(kEmitter.first, kEmitter.count)) {
            // Its corners reach farther than its sides, and a streak as far back
            // as it came.
            widen(taken, viewProjection, kRecord.place, (0.7072F * kRecord.size) + reachOf(kEmitter, kRecord));
        }
        kTell(taken);
    }
    const std::span<const particles::RibbonPoint> kPoints = frame.particles.ribbonPoints;
    for (const particles::Ribbon& kRibbon : frame.particles.ribbons) {
        Taken taken;
        for (const particles::RibbonPoint& kPoint : kPoints.subspan(kRibbon.first, kRibbon.count)) {
            widen(taken, viewProjection, kPoint.place, 0.5F * kPoint.width);
        }
        kTell(taken);
    }
    return sides;
}

std::optional<particles_gpu::Panes> particlePanesOf(const PaneSides& sides, mrhiResourceId depth) noexcept {
    return sides.past ? std::optional{particles_gpu::Panes{.depth = keyOf(depth), .nearer = sides.nearer}}
                      : std::nullopt;
}

} // namespace rawframe::render_scene_gpu
