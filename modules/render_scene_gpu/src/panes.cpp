#include "panes.h"

#include "meshes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

using Three = std::array<float, 3>;

[[nodiscard]] float dot(const Three& one, const Three& other) noexcept {
    return (one[0] * other[0]) + (one[1] * other[1]) + (one[2] * other[2]);
}

/// A particle, or a stretch of a streak or a trail: a flat square that is as far ahead
/// everywhere, `reach` from its middle to its corners, or all `about` meters round it.
struct Puff {
    Three place{};
    float reach = 0;
    float about = 0;
};

/// What of the picture something takes, from -1 to 1 across and up it.
struct Seen {
    std::array<float, 2> least{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    std::array<float, 2> most{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};

    void widen(float across, float up) noexcept {
        least = {std::min(least[0], across), std::min(least[1], up)};
        most = {std::max(most[0], across), std::max(most[1], up)};
    }
    void widen(const Seen& other) noexcept {
        if (other.least[0] > other.most[0]) {
            return;
        }
        widen(other.least[0], other.least[1]);
        widen(other.most[0], other.most[1]);
    }
    /// Whether both show at one place of the picture.
    [[nodiscard]] bool meets(const Seen& other) const noexcept {
        return std::max({least[0], other.least[0], -1.0F}) <= std::min({most[0], other.most[0], 1.0F}) &&
               std::max({least[1], other.least[1], -1.0F}) <= std::min({most[1], other.most[1], 1.0F});
    }
};

/// A view's projection by its rows, the third one how far ahead a place is.
struct Projection {
    Three across{};
    Three up{};
    Three ahead{};
    std::array<float, 3> moved{};
    /// What is as far ahead as this is on the near plane, and the way the eye looks.
    float near = 0;
    Three way{};

    explicit Projection(const std::array<float, 16>& by) noexcept
        : across{by[0], by[4], by[8]}, up{by[1], by[5], by[9]}, ahead{by[3], by[7], by[11]},
          moved{by[12], by[13], by[15]}, near(std::max(by[14], 1e-4F)) {
        const float kLong = std::max(std::sqrt(dot(ahead, ahead)), 1e-12F);
        way = {ahead[0] / kLong, ahead[1] / kLong, ahead[2] / kLong};
    }

    [[nodiscard]] Three of(const Three& place) const noexcept {
        return {dot(across, place) + moved[0], dot(up, place) + moved[1], dot(ahead, place) + moved[2]};
    }

    /// What of the picture `puff` takes; all of it where some may be at the eye, and
    /// none behind it.
    void widen(Seen& seen, const Puff& puff) const noexcept {
        const Three kAt = of(puff.place);
        if (kAt[2] + puff.about < near) {
            return;
        }
        if (puff.about > 0 && kAt[2] - puff.about <= near) {
            seen.widen(-1, -1);
            seen.widen(1, 1);
            return;
        }
        const float kWide = (puff.reach + puff.about) * std::sqrt(dot(across, across));
        const float kHigh = (puff.reach + puff.about) * std::sqrt(dot(up, up));
        for (const float kAhead : {kAt[2] - puff.about, kAt[2] + puff.about}) {
            seen.widen((kAt[0] - kWide) / kAhead, (kAt[1] - kHigh) / kAhead);
            seen.widen((kAt[0] + kWide) / kAhead, (kAt[1] + kHigh) / kAhead);
        }
    }

    /// What of the picture a box takes, by its corners, each axis's low ones before its
    /// high ones: what of it is before the eye, cut at the near plane.
    [[nodiscard]] Seen of(const std::array<Three, 8>& corners) const noexcept {
        Seen seen;
        for (std::size_t corner = 0; corner < 8; ++corner) {
            const Three kFrom = of(corners.at(corner));
            if (kFrom[2] >= near) {
                seen.widen(kFrom[0] / kFrom[2], kFrom[1] / kFrom[2]);
            }
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const Three kTo = of(corners.at(corner | (std::size_t{1} << axis)));
                if ((kFrom[2] < near) != (kTo[2] < near)) {
                    const float kAlong = (near - kFrom[2]) / (kTo[2] - kFrom[2]);
                    seen.widen(std::lerp(kFrom[0], kTo[0], kAlong) / near, std::lerp(kFrom[1], kTo[1], kAlong) / near);
                }
            }
        }
        return seen;
    }
};

/// A side of a pane's box that the eye is not past: the way out through it, and how far
/// along that it lies.
struct Face {
    Three out{};
    float at = 0;
};

struct Pane {
    std::size_t draw = 0;
    Seen seen;
    std::array<Face, 6> faces{};
    std::size_t faceCount = 0;
    bool past = false;
    bool stays = false;
};

/// Whether `puff` lies past one of the pane's faces.
[[nodiscard]] bool isPast(const Pane& pane, const Puff& puff, const Three& way) noexcept {
    return std::ranges::any_of(std::span{pane.faces}.first(pane.faceCount), [&](const Face& face) {
        const float kAlong = dot(face.out, way);
        const float kReach = (puff.reach * std::sqrt(std::max(1 - (kAlong * kAlong), 0.0F))) + puff.about;
        return dot(face.out, puff.place) - kReach >= face.at;
    });
}

/// What a whole body of smoke lies in, and the farthest one of it reaches from its place.
struct Body {
    Three least{};
    Three most{};
    float reach = 0;

    explicit Body(std::span<const Puff> puffs) noexcept : least(puffs.front().place), most(puffs.front().place) {
        for (const Puff& kPuff : puffs) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                least.at(axis) = std::min(least.at(axis), kPuff.place.at(axis));
                most.at(axis) = std::max(most.at(axis), kPuff.place.at(axis));
            }
            reach = std::max(reach, kPuff.reach + kPuff.about);
        }
    }
};

/// Whether all of `body` lies past one of the pane's faces.
[[nodiscard]] bool isPast(const Pane& pane, const Body& body) noexcept {
    return std::ranges::any_of(std::span{pane.faces}.first(pane.faceCount), [&](const Face& face) {
        float nearest = -body.reach;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            nearest += face.out.at(axis) * (face.out.at(axis) > 0 ? body.least : body.most).at(axis);
        }
        return nearest >= face.at;
    });
}

/// The farthest a particle's streak reaches from it, by the way the shader takes it back
/// (`cameIn` in particle.slang), which each second more only lengthens.
[[nodiscard]] float backOf(const particles::EmitterDraw& emitter, const particles::ParticleRecord& record) noexcept {
    // As the shader has it: past so many times its drag slows it by e, no farther.
    constexpr float kMostSlowed = 8;
    const float kDrag = emitter.drag;
    const float kBack =
        std::min({emitter.streak, record.through * emitter.lifetime, kMostSlowed / std::max(kDrag, 1e-3F)});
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

/// The pane a draw is, as its mesh's box lies; one that is posed or moved by its own
/// program may leave that box, and no side of it parts anything.
[[nodiscard]] Pane paneOf(const render_scene::SceneFrame& frame,
                          const render_scene::SceneDraw& draw,
                          std::span<const mesh::Part> parts,
                          const Projection& by) {
    // Of a mesh of several materials, the part this draws.
    const auto kDrawn = std::ranges::find(parts, draw.firstIndex, &mesh::Part::firstIndex);
    if (draw.indexCount != 0 && kDrawn != parts.end() && kDrawn->indexCount == draw.indexCount) {
        parts = std::span{&*kDrawn, 1};
    }
    mesh::Bounds bounds = parts.front().bounds;
    for (const mesh::Part& kPart : parts) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            bounds.low.at(axis) = std::min(bounds.low.at(axis), kPart.bounds.low.at(axis));
            bounds.high.at(axis) = std::max(bounds.high.at(axis), kPart.bounds.high.at(axis));
        }
    }
    std::array<Three, 3> along{};
    Three middle = {draw.model[12], draw.model[13], draw.model[14]};
    std::array<Three, 8> corners{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kMiddle = (bounds.low.at(axis) + bounds.high.at(axis)) / 2;
        const float kHalf = (bounds.high.at(axis) - bounds.low.at(axis)) / 2;
        for (std::size_t into = 0; into < 3; ++into) {
            along.at(axis).at(into) = draw.model.at((4 * axis) + into) * kHalf;
            middle.at(into) += draw.model.at((4 * axis) + into) * kMiddle;
        }
    }
    Pane pane;
    const bool kMoves = draw.material < frame.programs.size() && frame.programs[draw.material] != nullptr &&
                        frame.programs[draw.material]->moves;
    if (draw.joints != 0 || kMoves) {
        // As far as the scene, which leaves out what is not seen, takes it to reach.
        const float kFar = std::sqrt(dot(along[0], along[0]) + dot(along[1], along[1]) + dot(along[2], along[2]));
        by.widen(pane.seen, {.place = middle, .about = kFar * (draw.joints != 0 ? 2.0F : 1.0F)});
        return pane;
    }
    for (std::size_t corner = 0; corner < 8; ++corner) {
        corners.at(corner) = middle;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float kWhich = ((corner >> axis) & 1U) != 0 ? 1.0F : -1.0F;
            for (std::size_t into = 0; into < 3; ++into) {
                corners.at(corner).at(into) += kWhich * along.at(axis).at(into);
            }
        }
    }
    pane.seen = by.of(corners);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        // By the model's own axes and not the box's, which a flat pane has two of.
        Three one{};
        Three other{};
        for (std::size_t into = 0; into < 3; ++into) {
            one.at(into) = draw.model.at((4 * ((axis + 1) % 3)) + into);
            other.at(into) = draw.model.at((4 * ((axis + 2) % 3)) + into);
        }
        Three out = {(one[1] * other[2]) - (one[2] * other[1]),
                     (one[2] * other[0]) - (one[0] * other[2]),
                     (one[0] * other[1]) - (one[1] * other[0])};
        const float kLong = std::sqrt(dot(out, out));
        if (!(kLong > 0)) {
            continue;
        }
        out = {out[0] / kLong, out[1] / kLong, out[2] / kLong};
        const float kMiddle = dot(out, middle);
        const float kHalf = std::abs(dot(out, along.at(axis)));
        // The eye is where all is told from.
        if (kMiddle + kHalf >= 0) {
            pane.faces.at(pane.faceCount++) = {.out = out, .at = kMiddle + kHalf};
        }
        if (kHalf - kMiddle >= 0) {
            pane.faces.at(pane.faceCount++) = {.out = {-out[0], -out[1], -out[2]}, .at = kHalf - kMiddle};
        }
    }
    return pane;
}

} // namespace

std::vector<std::uint8_t> Panes::overSmoke(const render_scene::SceneFrame& frame,
                                           const std::map<std::uint64_t, const HeldMesh*>& usable,
                                           const std::array<float, 16>& viewProjection) {
    // The view's lines are ribbons of materials past the frame's own.
    const auto kLine = [&frame](const particles::Ribbon& ribbon) {
        return ribbon.material >= frame.materials.size();
    };
    const particles::Frame& kSmoke = frame.particles;
    const Projection kBy{viewProjection};
    if (frame.cut) {
        held_.clear();
        allHeld_ = 0;
    }
    if (frame.translucent > kMostPanes) {
        held_.clear();
        allHeld_ = kPaneHeld;
        return {};
    }
    // A view without a vanishing point has no eye for a pane to be between.
    if (frame.translucent == 0 || !(dot(kBy.ahead, kBy.ahead) > 0) ||
        (kSmoke.emitters.empty() && std::ranges::all_of(kSmoke.ribbons, kLine))) {
        held_.clear();
        return {};
    }
    // The nearest first: the draws have the farthest first, after all that is opaque.
    std::vector<Pane> panes;
    for (std::size_t at = frame.draws.size(); at > frame.draws.size() - frame.translucent; --at) {
        const render_scene::SceneDraw& kDraw = frame.draws[at - 1];
        const auto kMesh = usable.find(kDraw.mesh);
        if (lookOf(frame, kDraw.material).kind == Kind::Glass && kMesh != usable.end() &&
            !kMesh->second->parts.empty()) {
            panes.push_back(paneOf(frame, kDraw, kMesh->second->parts, kBy));
            panes.back().draw = at - 1;
        }
    }
    // Each body of smoke whole, and by its puffs only where that does not tell.
    std::size_t asked = 0;
    std::vector<Puff> puffs;
    std::vector<Seen> seen;
    const auto kTell = [&]() {
        if (puffs.empty()) {
            return;
        }
        const Body kBody{puffs};
        Seen whole;
        seen.clear();
        for (const Puff& kPuff : puffs) {
            kBy.widen(seen.emplace_back(), kPuff);
            whole.widen(seen.back());
        }
        asked += panes.size();
        for (Pane& pane : panes) {
            if (pane.stays || !pane.seen.meets(whole)) {
                continue;
            }
            if (isPast(pane, kBody)) {
                pane.past = true;
                continue;
            }
            asked += puffs.size();
            for (std::size_t at = 0; at < puffs.size() && !pane.stays && asked <= kMostPanesAsked; ++at) {
                if (pane.seen.meets(seen[at])) {
                    (isPast(pane, puffs[at], kBy.way) ? pane.past : pane.stays) = true;
                }
            }
        }
    };
    // What covers less than a step of the picture hides nothing.
    constexpr float kShows = 1.0F / 512;
    const std::span<const particles::ParticleRecord> kRecords = kSmoke.records;
    for (const particles::EmitterDraw& kEmitter : kSmoke.emitters) {
        puffs.clear();
        for (const particles::ParticleRecord& kRecord : kRecords.subspan(kEmitter.first, kEmitter.count)) {
            if (kRecord.color[3] <= kShows) {
                continue;
            }
            if (kEmitter.streak > 0) {
                puffs.push_back({.place = kRecord.place, .about = backOf(kEmitter, kRecord) + (0.5F * kRecord.size)});
            } else {
                puffs.push_back({.place = kRecord.place, .reach = 0.7072F * kRecord.size});
            }
        }
        kTell();
    }
    const std::span<const particles::RibbonPoint> kPoints = kSmoke.ribbonPoints;
    const auto kStretch = [&](const particles::Ribbon& ribbon) {
        puffs.clear();
        // Each between two points, about its middle.
        for (std::size_t at = 1; at < ribbon.count; ++at) {
            const particles::RibbonPoint& kFrom = kPoints[ribbon.first + at - 1];
            const particles::RibbonPoint& kTo = kPoints[ribbon.first + at];
            Puff puff;
            Three half{};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                puff.place.at(axis) = (kFrom.place.at(axis) + kTo.place.at(axis)) / 2;
                half.at(axis) = (kTo.place.at(axis) - kFrom.place.at(axis)) / 2;
            }
            puff.about = std::sqrt(dot(half, half)) + (0.5F * std::max(kFrom.width, kTo.width));
            puffs.push_back(puff);
        }
    };
    for (const particles::Ribbon& kRibbon : kSmoke.ribbons) {
        if (!kLine(kRibbon)) {
            kStretch(kRibbon);
            kTell();
        }
    }
    const auto kPast = [](const Pane& pane) {
        return pane.past && !pane.stays;
    };
    if (std::ranges::any_of(panes, kPast)) {
        for (const particles::Ribbon& kRibbon : kSmoke.ribbons) {
            if (!kLine(kRibbon)) {
                continue;
            }
            kStretch(kRibbon);
            Seen line;
            for (const Puff& kPuff : puffs) {
                kBy.widen(line, kPuff);
            }
            asked += panes.size();
            for (Pane& pane : panes) {
                pane.stays = pane.stays || pane.seen.meets(line);
            }
        }
    }
    // One that stayed a moment ago stays, and is not looked for once it is gone.
    allHeld_ = asked > kMostPanesAsked ? kPaneHeld : allHeld_ - frame.elapsed;
    const auto kKeyOf = [&frame](const Pane& pane) {
        const render_scene::SceneDraw& kDraw = frame.draws[pane.draw];
        return Key{.entity = kDraw.entity, .mesh = kDraw.mesh, .material = kDraw.material};
    };
    std::map<Key, float> held;
    for (const Pane& pane : panes) {
        const Key kKey = kKeyOf(pane);
        const auto kBefore = held_.find(kKey);
        const float kLeft = pane.stays ? kPaneHeld : kBefore != held_.end() ? kBefore->second - frame.elapsed : 0;
        if (kLeft > 0) {
            float& left = held[kKey];
            left = std::max(left, kLeft);
        }
    }
    held_ = std::move(held);
    for (Pane& pane : panes) {
        pane.stays = allHeld_ > 0 || held_.contains(kKeyOf(pane));
    }
    if (std::ranges::none_of(panes, kPast)) {
        return {};
    }
    // One stays that is seen under a nearer one that does.
    for (std::size_t at = 0; at < panes.size(); ++at) {
        for (std::size_t nearer = 0; nearer < at && !panes[at].stays; ++nearer) {
            panes[at].stays = panes[nearer].stays && panes[nearer].seen.meets(panes[at].seen);
        }
    }
    // And one goes that is seen over a farther one that does.
    std::vector<std::uint8_t> over;
    for (std::size_t at = panes.size(); at > 0; --at) {
        Pane& pane = panes[at - 1];
        for (std::size_t farther = at; farther < panes.size() && !pane.past; ++farther) {
            pane.past = kPast(panes[farther]) && panes[farther].seen.meets(pane.seen);
        }
        if (kPast(pane)) {
            over.resize(frame.draws.size());
            over[pane.draw] = 1;
        }
    }
    return over;
}

} // namespace rawframe::render_scene_gpu
