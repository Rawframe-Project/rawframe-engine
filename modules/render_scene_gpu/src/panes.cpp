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
        // About the eye or behind it: it may be seen anywhere.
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

[[nodiscard]] bool meet(const Taken& one, const Taken& other) noexcept {
    for (std::size_t axis = 0; axis < 2; ++axis) {
        const float kFrom = std::max({one.least.at(axis), other.least.at(axis), -1.0F});
        const float kTo = std::min({one.most.at(axis), other.most.at(axis), 1.0F});
        if (kFrom > kTo) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::vector<Taken> panesOf(const render_scene::SceneFrame& frame,
                                         const std::map<std::uint64_t, const HeldMesh*>& usable,
                                         const std::array<float, 16>& by) {
    std::vector<Taken> panes;
    for (const render_scene::SceneDraw& kDraw : frame.draws) {
        const auto kMesh = usable.find(kDraw.mesh);
        if (kMesh == usable.end() || lookOf(frame, kDraw.material).kind != Kind::Glass) {
            continue;
        }
        Taken pane;
        for (const mesh::Part& kPart : kMesh->second->source->parts) {
            for (std::uint32_t corner = 0; corner < 8; ++corner) {
                std::array<float, 3> place = {kDraw.model[12], kDraw.model[13], kDraw.model[14]};
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const float kAlong =
                        (corner >> axis & 1U) != 0 ? kPart.bounds.high.at(axis) : kPart.bounds.low.at(axis);
                    for (std::size_t into = 0; into < 3; ++into) {
                        place.at(into) += kDraw.model.at((4 * axis) + into) * kAlong;
                    }
                }
                widen(pane, by, place, 0);
            }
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
        for (const Taken& kPane : kPanes) {
            if (taken.to > 0 && meet(taken, kPane)) {
                sides.past = sides.past || taken.to > kPane.from;
                sides.nearer = sides.nearer || taken.from < kPane.to;
            }
        }
    };
    const std::span<const particles::ParticleRecord> kRecords = frame.particles.records;
    for (const particles::EmitterDraw& kEmitter : frame.particles.emitters) {
        Taken taken;
        for (const particles::ParticleRecord& kRecord : kRecords.subspan(kEmitter.first, kEmitter.count)) {
            // Its corners reach farther than its sides, and a streak as far back
            // as it came.
            const float kSpeed = std::hypot(kRecord.velocity[0], kRecord.velocity[1], kRecord.velocity[2]);
            widen(taken, viewProjection, kRecord.place, (0.7072F * kRecord.size) + (kSpeed * kEmitter.streak));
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
