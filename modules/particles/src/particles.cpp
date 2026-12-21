#include "rawframe/particles/particles.h"

#include "rawframe/base/color.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <set>
#include <vector>

namespace rawframe::particles {

namespace {

/// A time on the particle clock, wrapped into its period.
float wrapped(double seconds) noexcept {
    const double kWrapped = std::fmod(seconds, double{kClockPeriod});
    return static_cast<float>(kWrapped < 0 ? kWrapped + kClockPeriod : kWrapped);
}

/// `a` made a meter long; straight up if it has no length.
Vector normalized(const Vector& a) noexcept {
    const float kLength = std::hypot(a[0], a[1], a[2]);
    return kLength > 0 ? Vector{a[0] / kLength, a[1] / kLength, a[2] / kLength} : Vector{0, 1, 0};
}

/// An emitter's seed when it names none: its identity, mixed.
std::uint32_t seedOf(std::uint64_t key) noexcept {
    std::uint64_t mixed = key + 0x9e3779b97f4a7c15ULL;
    mixed = (mixed ^ (mixed >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    mixed = (mixed ^ (mixed >> 27U)) * 0x94d049bb133111ebULL;
    return static_cast<std::uint32_t>(mixed ^ (mixed >> 31U)) | 1U;
}

/// The most columns or rows a flipbook has: a device reads both in one
/// word.
constexpr std::uint32_t kMostCells = 0xFFFF;

/// An emitter kept for the view: what it is, how far it is, and its values
/// held to the limit points.
struct Kept {
    const EmitterInstance* instance = nullptr;
    float distance = 0;
    float rate = 0;
    float lifetime = 0;
    std::uint32_t capacity = 0;
    Vector inherited{};
};

} // namespace

void Particles::spawn(Frame& frame,
                      std::span<const EmitterInstance> emitters,
                      const Viewer& viewer,
                      const std::map<std::uint64_t, std::uint32_t>& materials,
                      const Limits& limits,
                      float elapsed) {
    frame.emitters.clear();
    frame.emittersLeftOut = 0;
    frame.emittersHeld = 0;
    frame.particlesLeftOut = 0;
    frame.clock = wrapped(clock_);
    std::vector<Kept> kept;
    std::set<Key> present;
    for (const EmitterInstance& kInstance : emitters) {
        const ParticleEmitter& kEmitter = kInstance.emitter;
        present.insert({kInstance.entity, kInstance.component});
        const bool kFinite = std::ranges::all_of(std::array{kEmitter.rate,
                                                            kEmitter.lifetime,
                                                            kEmitter.speed,
                                                            kEmitter.spread,
                                                            kEmitter.radius,
                                                            kEmitter.sizeStart,
                                                            kEmitter.sizeEnd,
                                                            kEmitter.accelerationX,
                                                            kEmitter.accelerationY,
                                                            kEmitter.accelerationZ,
                                                            kEmitter.drag,
                                                            kEmitter.variation,
                                                            kEmitter.inherit,
                                                            kEmitter.streak},
                                                 [](float value) {
                                                     return std::isfinite(value);
                                                 }) &&
                             std::ranges::all_of(kInstance.position,
                                                 [](double value) {
                                                     return std::isfinite(value);
                                                 }) &&
                             std::ranges::all_of(kInstance.way, [](float value) {
                                 return std::isfinite(value);
                             });
        if (!kFinite) {
            ++frame.emittersLeftOut;
            continue;
        }
        // Nothing to show: no particles, no life, or no size.
        const float kVariation = std::clamp(kEmitter.variation, 0.0F, 1.0F);
        const float kRate = std::clamp(kEmitter.rate, 0.0F, limits.maximumParticleRate);
        const float kLifetime = std::min(kEmitter.lifetime, limits.maximumParticleLifetime);
        if ((kRate <= 0 && kEmitter.burstCount == 0) || kLifetime <= 0 ||
            (kEmitter.sizeStart <= 0 && kEmitter.sizeEnd <= 0)) {
            continue;
        }
        bool held = kEmitter.rate > limits.maximumParticleRate || kEmitter.lifetime > limits.maximumParticleLifetime;
        const double kWanted =
            std::ceil(double{kRate} * kLifetime * (1 + kVariation)) + static_cast<double>(kEmitter.burstCount);
        held = held || kWanted > limits.maximumParticlesPerEmitter;
        const auto kCapacity =
            static_cast<std::uint32_t>(std::min(kWanted, static_cast<double>(limits.maximumParticlesPerEmitter)));
        // What its particles inherit of its velocity: where it was
        // drawn the frame before to where it is, held to the limit point;
        // nothing where it was not drawn then.
        Vector inherited{};
        if (const auto kBefore = emitters_.find(Key{kInstance.entity, kInstance.component});
            kBefore != emitters_.end() && kBefore->second.drawn + 1 == frames_ && elapsed > 0) {
            const float kShare = std::clamp(kEmitter.inherit, 0.0F, 1.0F);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                inherited.at(axis) = static_cast<float>(
                    (kInstance.position.at(axis) - kBefore->second.position.at(axis)) / elapsed * kShare);
            }
            const float kSpeed = std::hypot(inherited[0], inherited[1], inherited[2]);
            if (kSpeed > limits.maximumInheritedSpeed) {
                held = true;
                for (float& axis : inherited) {
                    axis *= limits.maximumInheritedSpeed / kSpeed;
                }
            }
        }
        // How far its particles may reach from where it is: its sphere,
        // the farthest they travel, and their size.
        const float kAcceleration = std::hypot(kEmitter.accelerationX, kEmitter.accelerationY, kEmitter.accelerationZ);
        const float kLongest = kLifetime * (1 + kVariation);
        const float kReach =
            std::max(kEmitter.radius, 0.0F) +
            (((std::abs(kEmitter.speed) * (1 + kVariation)) + std::hypot(inherited[0], inherited[1], inherited[2])) *
             kLongest) +
            (0.5F * kAcceleration * kLongest * kLongest) +
            (std::max(kEmitter.sizeStart, kEmitter.sizeEnd) * (1 + kVariation));
        const Vector kCenter = {static_cast<float>(kInstance.position[0] - viewer.eye[0]),
                                static_cast<float>(kInstance.position[1] - viewer.eye[1]),
                                static_cast<float>(kInstance.position[2] - viewer.eye[2])};
        if (kCapacity == 0 || !viewer.sees(kCenter, kReach)) {
            continue;
        }
        frame.emittersHeld += held ? 1 : 0;
        kept.push_back(Kept{.instance = &kInstance,
                            .distance = std::hypot(kCenter[0], kCenter[1], kCenter[2]),
                            .rate = kRate,
                            .lifetime = kLifetime,
                            .capacity = kCapacity,
                            .inherited = inherited});
    }
    // An emitter gone keeps nothing.
    std::erase_if(emitters_, [&present](const auto& each) {
        return !present.contains(each.first);
    });
    // The nearest up to the limit, drawn farthest first.
    std::ranges::stable_sort(kept, {}, &Kept::distance);
    if (kept.size() > limits.maximumEmitters) {
        frame.emittersLeftOut += kept.size() - limits.maximumEmitters;
        kept.resize(limits.maximumEmitters);
    }
    std::ranges::reverse(kept);
    const float kElapsed = std::isfinite(elapsed) ? std::clamp(elapsed, 0.0F, 0.25F) : 0.0F;
    for (const Kept& kKept : kept) {
        const EmitterInstance& kInstance = *kKept.instance;
        const ParticleEmitter& kEmitter = kInstance.emitter;
        auto [history, fresh] = emitters_.try_emplace(Key{kInstance.entity, kInstance.component});
        EmitterHistory& remembered = history->second;
        const double kAway = std::hypot(kInstance.position[0] - remembered.anchor[0],
                                        kInstance.position[1] - remembered.anchor[1],
                                        kInstance.position[2] - remembered.anchor[2]);
        // A new ring where it is new, its ring's size changes, or it has
        // gone a kilometer from its anchor.
        if (fresh || remembered.capacity != kKept.capacity || kAway > 1000) {
            remembered = EmitterHistory{.anchor = kInstance.position,
                                        .position = fresh ? kInstance.position : remembered.position,
                                        .bursts = kEmitter.bursts,
                                        .capacity = kKept.capacity,
                                        .drawn = remembered.drawn,
                                        .ring = remembered.ring + 1};
        }
        // After its new ring, which an undrawn frame keeps with the bursts
        // it started from: the game may move them before the next frame.
        before_.push_back(Before{.key = history->first, .history = remembered});
        if (remembered.drawn + 1 != frames_) {
            remembered.owed = 0;
        }
        remembered.owed += double{kKept.rate} * kElapsed;
        auto steady = static_cast<std::uint64_t>(std::floor(remembered.owed));
        remembered.owed -= static_cast<double>(steady);
        const std::uint64_t kBurst =
            std::uint64_t{kEmitter.bursts - remembered.bursts} * std::uint64_t{kEmitter.burstCount};
        remembered.bursts = kEmitter.bursts;
        const std::uint64_t kWanted = steady + kBurst;
        if (kWanted > kKept.capacity) {
            frame.particlesLeftOut += static_cast<std::size_t>(kWanted - kKept.capacity);
        }
        steady = std::min<std::uint64_t>(steady, kKept.capacity);
        const std::uint64_t kSpawned = std::min<std::uint64_t>(kWanted, kKept.capacity);
        const std::uint64_t kKey = (std::uint64_t{kInstance.entity.slot} << 32U) |
                                   ((std::uint64_t{kInstance.entity.generation} & 0xFFFFFFU) << 8U) |
                                   (kInstance.component & 0xFFU);
        const auto kMaterial = materials.find(kEmitter.material);
        const float kVariation = std::clamp(kEmitter.variation, 0.0F, 1.0F);
        EmitterDraw made{.key = kKey,
                         .material = kMaterial != materials.end() ? kMaterial->second : 0,
                         .anchor = {static_cast<float>(remembered.anchor[0] - viewer.eye[0]),
                                    static_cast<float>(remembered.anchor[1] - viewer.eye[1]),
                                    static_cast<float>(remembered.anchor[2] - viewer.eye[2])},
                         .origin = {static_cast<float>(kInstance.position[0] - remembered.anchor[0]),
                                    static_cast<float>(kInstance.position[1] - remembered.anchor[1]),
                                    static_cast<float>(kInstance.position[2] - remembered.anchor[2])},
                         .direction = normalized(kInstance.way),
                         .lifetime = kKept.lifetime,
                         .speed = kEmitter.speed,
                         .spread = std::clamp(kEmitter.spread, 0.0F, std::numbers::pi_v<float>),
                         .radius = std::max(kEmitter.radius, 0.0F),
                         .sizeStart = std::max(kEmitter.sizeStart, 0.0F),
                         .sizeEnd = std::max(kEmitter.sizeEnd, 0.0F),
                         .colorStart = base::colorAndAlphaOf(kEmitter.colorStart),
                         .colorEnd = base::colorAndAlphaOf(kEmitter.colorEnd),
                         .acceleration = {kEmitter.accelerationX, kEmitter.accelerationY, kEmitter.accelerationZ},
                         .drag = std::max(kEmitter.drag, 0.0F),
                         .variation = kVariation,
                         .capacity = kKept.capacity,
                         .first = remembered.next,
                         .spawned = static_cast<std::uint32_t>(kSpawned),
                         .steady = static_cast<std::uint32_t>(steady),
                         .born = wrapped(clock_ - kElapsed),
                         .step = steady > 0 ? kElapsed / static_cast<float>(steady) : 0.0F,
                         .seed = kEmitter.seed != 0 ? kEmitter.seed : seedOf(kKey),
                         .ring = remembered.ring,
                         .inherited = kKept.inherited,
                         .columns = std::clamp(kEmitter.columns, 1U, kMostCells),
                         .rows = std::clamp(kEmitter.rows, 1U, kMostCells),
                         .streak = std::clamp(kEmitter.streak, 0.0F, kKept.lifetime)};
        remembered.next = static_cast<std::uint32_t>((remembered.next + kSpawned) % kKept.capacity);
        remembered.drawn = frames_;
        remembered.position = kInstance.position;
        frame.emitters.push_back(made);
    }
}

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

void Particles::update(Frame& frame,
                       std::span<const EmitterInstance> emitters,
                       std::span<const TrailInstance> trails,
                       std::span<const BeamInstance> beams,
                       const Viewer& viewer,
                       const std::map<std::uint64_t, std::uint32_t>& materials,
                       const Limits& limits,
                       float elapsed) {
    const float kElapsed = std::isfinite(elapsed) ? std::clamp(elapsed, 0.0F, 0.25F) : 0.0F;
    clock_ += kElapsed;
    ++frames_;
    // What frames not drawn owe is spawned with this frame's own.
    spawned_ = owed_ + kElapsed;
    owed_ = 0;
    before_.clear();
    undoable_ = true;
    spawn(frame, emitters, viewer, materials, limits, spawned_);
    makeRibbons(frame, trails, beams, viewer, materials, limits);
}

void Particles::undrawn() noexcept {
    if (!undoable_) {
        return;
    }
    undoable_ = false;
    // Past the most owed, what the frames not drawn spawned is let go: the
    // emitters stay as the update left them, so the next frame follows on.
    if (spawned_ > kMostUndrawn) {
        before_.clear();
        return;
    }
    // Latest first, so an emitter the update changed twice ends as it was
    // before the first.
    for (auto each = before_.rbegin(); each != before_.rend(); ++each) {
        if (const auto kAt = emitters_.find(each->key); kAt != emitters_.end()) {
            kAt->second = each->history;
        }
    }
    before_.clear();
    owed_ = spawned_;
    // The frame not drawn is not counted, so an emitter drawn the frame
    // before it is drawn the frame before the next.
    --frames_;
}

} // namespace rawframe::particles
