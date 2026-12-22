#include "rawframe/particles/particles.h"

#include "playback.h"
#include "simulation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory>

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

std::array<diagnostics::Field, 7> Tally::fields() const noexcept {
    return {diagnostics::field("particleEmitters", emittersDrawn_),
            diagnostics::field("particleEmittersLeftOut", emittersLeftOut_),
            diagnostics::field("particleEmittersHeld", emittersHeld_),
            diagnostics::field("particlesLeftOut", particlesLeftOut_),
            diagnostics::field("ribbons", ribbonsDrawn_),
            diagnostics::field("ribbonsLeftOut", ribbonsLeftOut_),
            diagnostics::field("ribbonsHeld", ribbonsHeld_)};
}

float secondsOn(const std::optional<double>& before, const std::optional<double>& shown, float elapsed) noexcept {
    if (!shown.has_value() || elapsed <= 0) {
        return elapsed;
    }
    return before.has_value() ? static_cast<float>(std::max(*shown - *before, 0.0)) : 0.0F;
}

Particles::Particles(Documents documents)
    : simulation_(std::make_unique<Simulation>()), playback_(std::make_unique<Playback>(std::move(documents))) {
}

Particles::Particles(Particles&&) noexcept = default;
Particles& Particles::operator=(Particles&&) noexcept = default;
Particles::~Particles() = default;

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
    frame.emittersLeftOut = 0;
    frame.emittersHeld = 0;
    frame.particlesLeftOut = 0;
    // The effects first, and the emitters in the room they leave.
    std::vector<Placed> drawn;
    Limits left = limits;
    left.maximumParticles =
        playback_->update(frame, drawn, effects, viewer, materials, limits, simulation_->flying(), clock_, kElapsed);
    simulation_->update(frame, drawn, emitters, viewer, materials, left, clock_, kElapsed);
    std::ranges::stable_sort(drawn, std::ranges::greater{}, &Placed::distance);
    frame.emitters.reserve(drawn.size());
    std::ranges::transform(drawn, std::back_inserter(frame.emitters), &Placed::draw);
    makeRibbons(frame, trails, beams, viewer, materials, limits);
}

} // namespace rawframe::particles
