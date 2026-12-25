#include "rawframe/particles/particles.h"

#include "body.h"
#include "playback.h"
#include "rawframe/base/rf_lap.h"
#include "simulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <numbers>

namespace rawframe::particles {

std::span<const Field> emitterFields() noexcept {
    static constexpr std::array<Field, 22> kFields = {{{"material", offsetof(ParticleEmitter, material)},
                                                       {"rate", offsetof(ParticleEmitter, rate)},
                                                       {"lifetime", offsetof(ParticleEmitter, lifetime)},
                                                       {"speed", offsetof(ParticleEmitter, speed)},
                                                       {"spread", offsetof(ParticleEmitter, spread)},
                                                       {"radius", offsetof(ParticleEmitter, radius)},
                                                       {"sizeStart", offsetof(ParticleEmitter, sizeStart)},
                                                       {"sizeEnd", offsetof(ParticleEmitter, sizeEnd)},
                                                       {"colorStart", offsetof(ParticleEmitter, colorStart)},
                                                       {"colorEnd", offsetof(ParticleEmitter, colorEnd)},
                                                       {"accelerationX", offsetof(ParticleEmitter, accelerationX)},
                                                       {"accelerationY", offsetof(ParticleEmitter, accelerationY)},
                                                       {"accelerationZ", offsetof(ParticleEmitter, accelerationZ)},
                                                       {"drag", offsetof(ParticleEmitter, drag)},
                                                       {"variation", offsetof(ParticleEmitter, variation)},
                                                       {"bursts", offsetof(ParticleEmitter, bursts)},
                                                       {"burstCount", offsetof(ParticleEmitter, burstCount)},
                                                       {"seed", offsetof(ParticleEmitter, seed)},
                                                       {"inherit", offsetof(ParticleEmitter, inherit)},
                                                       {"columns", offsetof(ParticleEmitter, columns)},
                                                       {"rows", offsetof(ParticleEmitter, rows)},
                                                       {"streak", offsetof(ParticleEmitter, streak)}}};
    return kFields;
}

std::span<const Field> trailFields() noexcept {
    static constexpr std::array<Field, 7> kFields = {{{"material", offsetof(Trail, material)},
                                                      {"lifetime", offsetof(Trail, lifetime)},
                                                      {"spacing", offsetof(Trail, spacing)},
                                                      {"widthStart", offsetof(Trail, widthStart)},
                                                      {"widthEnd", offsetof(Trail, widthEnd)},
                                                      {"colorStart", offsetof(Trail, colorStart)},
                                                      {"colorEnd", offsetof(Trail, colorEnd)}}};
    return kFields;
}

std::span<const Field> beamFields() noexcept {
    static constexpr std::array<Field, 14> kFields = {{{"material", offsetof(Beam, material)},
                                                       {"toX", offsetof(Beam, toX)},
                                                       {"toY", offsetof(Beam, toY)},
                                                       {"toZ", offsetof(Beam, toZ)},
                                                       {"bendX", offsetof(Beam, bendX)},
                                                       {"bendY", offsetof(Beam, bendY)},
                                                       {"bendZ", offsetof(Beam, bendZ)},
                                                       {"segments", offsetof(Beam, segments)},
                                                       {"widthStart", offsetof(Beam, widthStart)},
                                                       {"widthEnd", offsetof(Beam, widthEnd)},
                                                       {"colorStart", offsetof(Beam, colorStart)},
                                                       {"colorEnd", offsetof(Beam, colorEnd)},
                                                       {"textureLength", offsetof(Beam, textureLength)},
                                                       {"textureSpeed", offsetof(Beam, textureSpeed)}}};
    return kFields;
}

std::span<const Field> vfxFields() noexcept {
    constexpr std::size_t kValues = offsetof(VfxPlayer, values);
    static constexpr std::array<Field, 9> kFields{{{"vfx", offsetof(VfxPlayer, vfx)},
                                                   {"playing", offsetof(VfxPlayer, playing)},
                                                   {"restarts", offsetof(VfxPlayer, restarts)},
                                                   {"seed", offsetof(VfxPlayer, seed)},
                                                   {"given", offsetof(VfxPlayer, given)},
                                                   {"first", kValues},
                                                   {"second", kValues + sizeof(float)},
                                                   {"third", kValues + (2 * sizeof(float))},
                                                   {"fourth", kValues + (3 * sizeof(float))}}};
    return kFields;
}

void Tally::add(const Frame& frame, const diagnostics::Emitter& emitter) noexcept {
    static constexpr diagnostics::EventIdentity kHeld{"particles", "particles_held"};
    emittersDrawn_ += frame.emitters.size();
    emittersLeftOut_ += frame.emittersLeftOut;
    emittersHeld_ += frame.emittersHeld;
    particlesLeftOut_ += frame.particlesLeftOut;
    ribbonsDrawn_ += frame.ribbons.size();
    ribbonsLeftOut_ += frame.ribbonsLeftOut;
    ribbonsHeld_ += frame.ribbonsHeld;
    bodiesUncovered_ += frame.bodiesUncovered;
    if (frame.bodiesUncovered > 0 && !uncoveredTold_) {
        uncoveredTold_ = true;
        emitter.log(diagnostics::Severity::Info,
                    diagnostics::EventIdentity{"particles", "particles_unshaded"},
                    "a view's lit effects ask for more shade than a frame may work out: the smallest "
                    "as seen are lit without their particles hiding the light from one another",
                    {diagnostics::field("effects", static_cast<std::uint64_t>(frame.bodiesUncovered))});
    }
    if (frame.emittersLeftOut + frame.emittersHeld + frame.particlesLeftOut + frame.ribbonsLeftOut + frame.ribbonsHeld >
        0) {
        emitter.log(diagnostics::Severity::Warning,
                    kHeld,
                    "a frame left out or held particles at a limit point",
                    {diagnostics::field("emittersLeftOut", static_cast<std::uint64_t>(frame.emittersLeftOut)),
                     diagnostics::field("emittersHeld", static_cast<std::uint64_t>(frame.emittersHeld)),
                     diagnostics::field("particlesLeftOut", static_cast<std::uint64_t>(frame.particlesLeftOut)),
                     diagnostics::field("ribbonsLeftOut", static_cast<std::uint64_t>(frame.ribbonsLeftOut)),
                     diagnostics::field("ribbonsHeld", static_cast<std::uint64_t>(frame.ribbonsHeld))});
    }
}

std::array<diagnostics::Field, 8> Tally::fields() const noexcept {
    return {diagnostics::field("particleEmitters", emittersDrawn_),
            diagnostics::field("particleEmittersLeftOut", emittersLeftOut_),
            diagnostics::field("particleEmittersHeld", emittersHeld_),
            diagnostics::field("particlesLeftOut", particlesLeftOut_),
            diagnostics::field("ribbons", ribbonsDrawn_),
            diagnostics::field("ribbonsLeftOut", ribbonsLeftOut_),
            diagnostics::field("ribbonsHeld", ribbonsHeld_),
            diagnostics::field("particleEffectsUnshaded", bodiesUncovered_)};
}

Particles::Particles(Documents documents)
    : simulation_(std::make_unique<Simulation>()), playback_(std::make_unique<Playback>(std::move(documents))) {
}

Particles::Particles(Particles&&) noexcept = default;
Particles& Particles::operator=(Particles&&) noexcept = default;
Particles::~Particles() = default;

void Particles::lightBodies(Frame& frame, std::span<Placed> drawn, const Viewer& viewer) {
    if (!viewer.sun.has_value() || !viewer.lit) {
        return;
    }
    std::vector<bool> done(drawn.size());
    std::vector<std::size_t> parts;
    std::vector<BodyPoint> points;
    std::vector<Across> made;
    // What makes a body; a surface is lit too, and part of none.
    std::vector<bool> haze(drawn.size());
    for (std::size_t at = 0; at < drawn.size(); ++at) {
        EmitterDraw& draw = drawn[at].draw;
        const Falls kFalls = viewer.lit(draw.material);
        draw.lit = kFalls != Falls::Nothing;
        draw.surface = kFalls == Falls::Surface;
        haze[at] = kFalls == Falls::Haze;
    }
    for (std::size_t first = 0; first < drawn.size(); ++first) {
        // Every such emitter of the same body.
        parts.clear();
        points.clear();
        for (std::size_t at = first; at < drawn.size() && !done[first]; ++at) {
            const EmitterDraw& kDraw = drawn[at].draw;
            if (drawn[at].body != drawn[first].body || !haze[at]) {
                continue;
            }
            parts.push_back(at);
            for (const ParticleRecord& kRecord : std::span{frame.records}.subspan(kDraw.first, kDraw.count)) {
                points.push_back({.place = kRecord.place,
                                  .radius = kRecord.size / 2,
                                  .opacity = std::clamp(kRecord.color[3], 0.0F, 1.0F),
                                  .age = kRecord.through * kDraw.lifetime});
            }
        }
        placeInBody(points, made);
        auto across = made.cbegin();
        for (const std::size_t kPart : parts) {
            done[kPart] = true;
            const EmitterDraw& kDraw = drawn[kPart].draw;
            for (ParticleRecord& record : std::span{frame.records}.subspan(kDraw.first, kDraw.count)) {
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    record.body.at(axis) = static_cast<std::int8_t>(
                        std::lround(std::clamp(across->place.at(axis) / kFarthestAcross, -1.0F, 1.0F) * 127));
                }
                record.body[3] =
                    static_cast<std::int8_t>(std::lround(std::clamp(across->radius / kWidestAcross, 0.0F, 1.0F) * 127));
                ++across;
            }
        }
    }
}

void Particles::giveChannels(std::span<Placed> drawn) {
    std::map<std::uint64_t, std::uint32_t> kept;
    std::array<std::size_t, kBodyChannels> have{};
    for (const Placed& kEach : drawn) {
        if (const auto kFound = channels_.find(kEach.body);
            kEach.draw.lit && !kEach.draw.surface && kFound != channels_.end() && kept.insert(*kFound).second) {
            ++have.at(kFound->second);
        }
    }
    for (Placed& each : drawn) {
        if (!each.draw.lit || each.draw.surface) {
            continue;
        }
        const auto kFewest = static_cast<std::uint32_t>(std::ranges::min_element(have) - have.begin());
        const auto [kFound, kNew] = kept.try_emplace(each.body, kFewest);
        have.at(kFewest) += kNew ? 1 : 0;
        each.draw.channel = kFound->second;
    }
    channels_ = std::move(kept);
}

void Particles::update(Frame& frame,
                       std::span<const EmitterInstance> emitters,
                       std::span<const TrailInstance> trails,
                       std::span<const BeamInstance> beams,
                       std::span<const VfxInstance> effects,
                       const Viewer& viewer,
                       const std::map<std::uint64_t, std::uint32_t>& materials,
                       const Limits& limits,
                       float elapsed) {
    const double kElapsed = std::isfinite(elapsed) ? std::max(elapsed, 0.0F) : 0.0F;
    clock_ += kElapsed;
    frame.emitters.clear();
    frame.records.clear();
    frame.shadows.clear();
    frame.shadowCells.clear();
    frame.emittersLeftOut = 0;
    frame.emittersHeld = 0;
    frame.particlesLeftOut = 0;
    frame.bodiesUncovered = 0;
    // The effects first, and the emitters in the room they leave.
    std::vector<Placed> drawn;
    Limits left = limits;
    base::RfPart part{"play the effects"};
    left.maximumParticles =
        playback_->update(frame, drawn, effects, viewer, materials, limits, simulation_->flying(), clock_, kElapsed);
    part.next("play the emitters");
    simulation_->update(frame, drawn, emitters, viewer, materials, left, clock_, kElapsed);
    part.next("light, sort, ribbons");
    lightBodies(frame, drawn, viewer);
    giveChannels(drawn);
    std::ranges::stable_sort(drawn, std::ranges::greater{}, &Placed::distance);
    frame.emitters.reserve(drawn.size());
    std::ranges::transform(drawn, std::back_inserter(frame.emitters), &Placed::draw);
    makeRibbons(frame, trails, beams, viewer, materials, limits);
}

float asksAbout(const ParticleRecord& record) noexcept {
    // As in particle.slang: how far light goes along a body before it comes out.
    constexpr float kSpreads = 1.4F;
    // Its own radius in its body's, two of 127ths.
    const float kShare = 2 * static_cast<float>(record.body[3]) / 127;
    const float kDisc = kShare > 0 ? 0.5F * kSpreads * record.size / kShare : 0.5F * record.size;
    // A last point that is there in part lies up to that much past the disc.
    constexpr float kLast = 1.12F;
    return (record.size * std::numbers::sqrt2_v<float> / 2) + (kLast * kDisc);
}

} // namespace rawframe::particles
