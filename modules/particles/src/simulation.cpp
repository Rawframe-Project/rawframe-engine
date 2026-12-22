#include "simulation.h"

#include "rawframe/base/color.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <maul-vfx/context.h>
#include <maul-vfx/effect.h>
#include <numbers>
#include <set>

namespace rawframe::particles {

namespace {

constexpr double kTicksPerSecond = MVFX_TICKS_PER_SECOND;

/// The farthest from the World's origin Maul VFX places an instance.
constexpr double kFarthest = 4503599627370496.0;

/// The instances an emitter plays at once: values that change every frame
/// start one each.
constexpr std::size_t kMostStages = 256;

/// The most seconds toward its next birth a new instance is taken through.
constexpr double kMostWaited = 1000;

/// The most columns or rows a flipbook has: the device reads both in one
/// word.
constexpr std::uint32_t kMostCells = 0xFFFF;

/// Room for bursts beside the particles of the last: a burst past it plays
/// in an instance of its own.
constexpr std::uint32_t kBurstsHeld = 2;

/// The turn that takes +Y to `way`, as a unit quaternion.
std::array<float, 4> turnTo(const Vector& way) noexcept {
    const float kLength = std::hypot(way[0], way[1], way[2]);
    if (!(kLength > 0)) {
        return {0, 0, 0, 1};
    }
    const std::array<float, 4> kTurn = {way[2] / kLength, 0, -way[0] / kLength, 1 + (way[1] / kLength)};
    const float kSize = std::hypot(kTurn[0], kTurn[2], kTurn[3]);
    // Straight down is half a turn about any level axis.
    if (kSize < 1e-3F) {
        return {1, 0, 0, 0};
    }
    return {kTurn[0] / kSize, 0, kTurn[2] / kSize, kTurn[3] / kSize};
}

/// An emitter's seed when it names none: its identity, mixed.
std::uint32_t seedOf(world::EntityHandle entity, std::uint32_t component) noexcept {
    const std::uint64_t kKey = (std::uint64_t{entity.slot} << 32U) |
                               ((std::uint64_t{entity.generation} & 0xFFFFFFU) << 8U) | (component & 0xFFU);
    std::uint64_t mixed = kKey + 0x9e3779b97f4a7c15ULL;
    mixed = (mixed ^ (mixed >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    mixed = (mixed ^ (mixed >> 27U)) * 0x94d049bb133111ebULL;
    return static_cast<std::uint32_t>(mixed ^ (mixed >> 31U)) | 1U;
}

/// O'Neill's PCG hash of one word.
std::uint32_t hashed(std::uint32_t value) noexcept {
    const std::uint32_t kState = (value * 747796405U) + 2891336453U;
    const std::uint32_t kWord = ((kState >> ((kState >> 28U) + 4U)) ^ kState) * 277803737U;
    return (kWord >> 22U) ^ kWord;
}

/// A number from nought to one.
double fractionOf(std::uint32_t word) noexcept {
    return static_cast<double>(word >> 8U) * (1.0 / 16777216.0);
}

std::uint32_t firstOf(const std::map<std::uint64_t, std::uint32_t>& materials, std::uint64_t material) noexcept {
    const auto kFound = materials.find(material);
    return kFound != materials.end() ? kFound->second : 0;
}

/// Whether every value of an emitter is a number its simulation takes.
bool sound(const EmitterInstance& instance) noexcept {
    const ParticleEmitter& kEmitter = instance.emitter;
    return std::ranges::all_of(std::array{kEmitter.rate,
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
           std::ranges::all_of(instance.position,
                               [](double value) {
                                   return std::abs(value) <= kFarthest;
                               }) &&
           std::ranges::all_of(instance.way, [](float value) {
               return std::isfinite(value);
           });
}

} // namespace

Particles::Simulation::~Simulation() {
    mvfxDestroyContext(context_);
}

bool Particles::Simulation::open() {
    if (context_ != nullptr) {
        return true;
    }
    mvfxContextDef def = mvfxDefaultContextDef();
    // Every emitter's stages, bounded here by the emitters a view keeps.
    def.limits.effects = 65536;
    def.limits.instances = 65536;
    def.limits.layouts = 1;
    if (mvfxCreateContext(&def, &context_) != mvfx_success) {
        context_ = nullptr;
        return false;
    }
    const std::array<mvfxLayoutField, 4> kFields = {mvfxLayoutField{.field = mvfx_recordPosition,
                                                                    .format = mvfx_formatFloat32,
                                                                    .components = 3,
                                                                    .custom = 0,
                                                                    .srgb = false,
                                                                    .offset = offsetof(ParticleRecord, place)},
                                                    mvfxLayoutField{.field = mvfx_recordSize,
                                                                    .format = mvfx_formatFloat32,
                                                                    .components = 1,
                                                                    .custom = 0,
                                                                    .srgb = false,
                                                                    .offset = offsetof(ParticleRecord, size)},
                                                    mvfxLayoutField{.field = mvfx_recordVelocity,
                                                                    .format = mvfx_formatFloat32,
                                                                    .components = 3,
                                                                    .custom = 0,
                                                                    .srgb = false,
                                                                    .offset = offsetof(ParticleRecord, velocity)},
                                                    mvfxLayoutField{.field = mvfx_recordAge,
                                                                    .format = mvfx_formatFloat32,
                                                                    .components = 1,
                                                                    .custom = 0,
                                                                    .srgb = false,
                                                                    .offset = offsetof(ParticleRecord, through)}};
    mvfxLayoutDef layout = mvfxDefaultLayoutDef();
    layout.fields = kFields.data();
    layout.fieldCount = static_cast<std::int32_t>(kFields.size());
    layout.stride = sizeof(ParticleRecord);
    if (mvfxCreateLayout(context_, &layout, &layout_) != mvfx_success) {
        mvfxDestroyContext(context_);
        context_ = nullptr;
        return false;
    }
    return true;
}

std::uint32_t Particles::Simulation::alive(const Stage& stage) {
    mvfxEmitterStats stats{};
    return mvfxInstance_GetEmitterStats(context_, stage.instance, 0, &stats) == mvfx_success
               ? static_cast<std::uint32_t>(stats.live)
               : 0;
}

bool Particles::Simulation::showsParticles(const Emitter& emitter, float widest, const Viewer& viewer) {
    return std::ranges::any_of(emitter.stages, [&](const Stage& stage) {
        mvfxBounds bounds{};
        if (mvfxInstance_GetBounds(context_, stage.instance, 0, &bounds) != mvfx_success || bounds.empty) {
            return false;
        }
        Vector middle{};
        std::array<double, 3> half{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            middle.at(axis) = static_cast<float>(((bounds.min[axis] + bounds.max[axis]) / 2) - viewer.eye.at(axis));
            half.at(axis) = (bounds.max[axis] - bounds.min[axis]) / 2;
        }
        return viewer.sees(middle, static_cast<float>(std::hypot(half[0], half[1], half[2])) + widest);
    });
}

std::vector<Particles::Simulation::Kept> Particles::Simulation::keep(Frame& frame,
                                                                     std::span<const EmitterInstance> emitters,
                                                                     const Viewer& viewer,
                                                                     const Limits& limits,
                                                                     double elapsed) {
    std::vector<Kept> kept;
    for (const EmitterInstance& kInstance : emitters) {
        const ParticleEmitter& kEmitter = kInstance.emitter;
        if (!sound(kInstance)) {
            ++frame.emittersLeftOut;
            continue;
        }
        // Nothing to show: no particles, no life, or no size.
        const float kVariation = std::clamp(kEmitter.variation, 0.0F, 1.0F);
        const float kRate = std::clamp(kEmitter.rate, 0.0F, limits.maximumParticleRate);
        const float kLifetime = std::min(kEmitter.lifetime, limits.maximumParticleLifetime);
        const std::uint32_t kMost = limits.maximumParticlesPerEmitter;
        if ((kRate <= 0 && kEmitter.burstCount == 0) || kLifetime <= 0 || kMost == 0 ||
            (kEmitter.sizeStart <= 0 && kEmitter.sizeEnd <= 0)) {
            continue;
        }
        bool held = kEmitter.rate > limits.maximumParticleRate || kEmitter.lifetime > limits.maximumParticleLifetime;
        // Its steady particles have half its room at least. Where they need
        // more than there is, fewer are born, evenly, so it never runs dry.
        const std::uint32_t kBurst = std::min(kEmitter.burstCount, kMost);
        held = held || kEmitter.burstCount > kMost;
        const double kLongest = double{kLifetime} * (1 + kVariation);
        const double kSteadyRoom = kRate > 0 ? std::max(kMost - kBurst, (kMost + 1) / 2) : 0;
        const double kWanted = kRate > 0 ? std::ceil(kRate * kLongest) + 1 : 0;
        const bool kThinned = kWanted > kSteadyRoom;
        held = held || kThinned;
        const double kSteady = std::min(kWanted, kSteadyRoom);
        const auto kCapacity = static_cast<std::uint32_t>(
            std::min(kSteady + (static_cast<double>(kBurst) * kBurstsHeld), static_cast<double>(kMost)));
        const auto kKnown = emitters_.find(Key{kInstance.entity, kInstance.component});
        // How fast it went since the frame before; nothing where it was not
        // kept then.
        std::array<double, 3> velocity{};
        const bool kStill = !(elapsed > 0);
        bool jumped = false;
        if (kKnown != emitters_.end() && !kStill) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                velocity.at(axis) = (kInstance.position.at(axis) - kKnown->second.position.at(axis)) / elapsed;
            }
            jumped = std::hypot(velocity[0], velocity[1], velocity[2]) > limits.maximumInheritedSpeed;
        }
        const float kInherit = std::clamp(kEmitter.inherit, 0.0F, 1.0F);
        held = held || (jumped && kInherit > 0);
        const double kInherited = jumped ? 0 : std::hypot(velocity[0], velocity[1], velocity[2]) * kInherit;
        // How far its particles may reach from where it is: its sphere,
        // the farthest they travel, and their size.
        const float kAcceleration = std::hypot(kEmitter.accelerationX, kEmitter.accelerationY, kEmitter.accelerationZ);
        const float kWidest = std::max(kEmitter.sizeStart, kEmitter.sizeEnd) * (1 + kVariation);
        const auto kReach =
            static_cast<float>(std::max(kEmitter.radius, 0.0F) +
                               (((std::abs(kEmitter.speed) * (1 + kVariation)) + kInherited) * kLongest) +
                               (0.5 * kAcceleration * kLongest * kLongest) + kWidest);
        const Vector kCenter = {static_cast<float>(kInstance.position[0] - viewer.eye[0]),
                                static_cast<float>(kInstance.position[1] - viewer.eye[1]),
                                static_cast<float>(kInstance.position[2] - viewer.eye[2])};
        // Seen where it is, or by the particles it left behind.
        if (!viewer.sees(kCenter, kReach) &&
            (kKnown == emitters_.end() || !showsParticles(kKnown->second, kWidest, viewer))) {
            continue;
        }
        const float kExtent = MVFX_MAX_EXTENT;
        kept.push_back(Kept{
            .instance = &kInstance,
            .distance = std::hypot(kCenter[0], kCenter[1], kCenter[2]),
            .motion = {.rate = kThinned ? static_cast<float>(kSteadyRoom / kLongest) : kRate,
                       .lifetime = kLifetime,
                       .speed = std::clamp(kEmitter.speed, -kExtent / 2, kExtent / 2),
                       .spread = std::clamp(kEmitter.spread, 0.0F, std::numbers::pi_v<float>),
                       .radius = std::clamp(kEmitter.radius, 0.0F, kExtent),
                       .acceleration = {std::clamp(kEmitter.accelerationX, -kExtent, kExtent),
                                        std::clamp(kEmitter.accelerationY, -kExtent, kExtent),
                                        std::clamp(kEmitter.accelerationZ, -kExtent, kExtent)},
                       .drag = std::clamp(kEmitter.drag, 0.0F, MVFX_MAX_DRAG),
                       .variation = kVariation,
                       .inherit = kInherit,
                       .capacity = std::max(kCapacity, 1U),
                       .bursts = kBurst > 0,
                       .sorted = viewer.forward.has_value()},
            // In no time it can only have jumped.
            .jumped = jumped || kStill,
            .held = held,
        });
    }
    // The nearest up to the limit, drawn farthest first.
    std::ranges::stable_sort(kept, {}, &Kept::distance);
    if (kept.size() > limits.maximumEmitters) {
        frame.emittersLeftOut += kept.size() - limits.maximumEmitters;
        kept.resize(limits.maximumEmitters);
    }
    std::ranges::reverse(kept);
    frame.emittersHeld = static_cast<std::size_t>(std::ranges::count(kept, true, &Kept::held));
    return kept;
}

void Particles::Simulation::end(const Stage& stage) {
    static_cast<void>(mvfxDestroyInstance(context_, stage.instance));
    if (--stage.effect->second.players == 0) {
        static_cast<void>(mvfxDestroyEffect(context_, stage.effect->second.id));
        effects_.erase(stage.effect);
    }
}

void Particles::Simulation::trim(Emitter& emitter, std::uint32_t room) {
    std::uint32_t held = 0;
    for (const Stage& kStage : emitter.stages) {
        held += alive(kStage);
    }
    while (!emitter.stages.empty() && (held > room || emitter.stages.size() >= kMostStages)) {
        held -= std::min(held, alive(emitter.stages.front()));
        end(emitter.stages.front());
        emitter.stages.erase(emitter.stages.begin());
    }
}

bool Particles::Simulation::start(Emitter& emitter,
                                  const Motion& motion,
                                  const Kept& kept,
                                  const std::array<double, 3>& at) {
    if (!emitter.stages.empty()) {
        static_cast<void>(mvfxInstance_Stop(context_, emitter.stages.back().instance, mvfx_stopEmitting));
    }
    const auto [kEffect, kNew] = effects_.try_emplace(motion);
    if (kNew) {
        mvfxEmitterDef def = mvfxDefaultEmitterDef();
        def.capacity = static_cast<std::int32_t>(motion.capacity);
        def.hostSpawnCapacity = motion.bursts ? def.capacity : 0;
        def.rate = motion.rate;
        def.inheritVelocity = motion.inherit;
        constexpr float kTick = 1.0F / MVFX_TICKS_PER_SECOND;
        def.lifetime = mvfxMakeRangeSource(std::max(motion.lifetime * (1 - motion.variation), kTick),
                                           std::max(motion.lifetime * (1 + motion.variation), kTick));
        // Its particles set off about the instance's +Y, which is turned the
        // way the emitter emits; a negative speed goes the other way.
        const float kSpeed = std::abs(motion.speed);
        def.velocity.mode = mvfx_directionCone;
        def.velocity.direction[0] = 0;
        def.velocity.direction[1] = motion.speed < 0 ? -1.0F : 1.0F;
        def.velocity.direction[2] = 0;
        def.velocity.coneAngle = motion.spread;
        def.velocity.speed = {.min = kSpeed * (1 - motion.variation), .max = kSpeed * (1 + motion.variation)};
        if (motion.radius > 0) {
            def.shape.kind = mvfx_shapeSphere;
            def.shape.radius = motion.radius;
            def.shape.thickness = 1;
        }
        std::ranges::copy(motion.acceleration, def.motion.gravity);
        def.motion.drag = motion.drag;
        // The scale on its size; the size itself is the frame's.
        def.size.kind = mvfx_sourceRange;
        std::ranges::fill(def.size.min, 1 - motion.variation);
        std::ranges::fill(def.size.max, 1 + motion.variation);
        def.size.uniform = true;
        def.sortMode = motion.sorted ? mvfx_sortBackToFront : mvfx_sortNone;
        def.sortMeasure = mvfx_sortByDepth;
        mvfxEffectDef effect = mvfxDefaultEffectDef();
        effect.emitters = &def;
        effect.emitterCount = 1;
        if (mvfxCreateEffect(context_, &effect, &kEffect->second.id, nullptr) != mvfx_success) {
            effects_.erase(kEffect);
            return false;
        }
    }
    mvfxInstanceDef def = mvfxDefaultInstanceDef();
    def.effect = kEffect->second.id;
    std::ranges::copy(at, def.origin);
    std::ranges::copy(turnTo(kept.instance->way), def.rotation);
    // Each stage draws numbers of its own.
    def.seed = std::max(hashed(emitter.seed + emitter.started), 1U);
    mvfxInstanceId instance{};
    if (mvfxCreateInstance(context_, &def, &instance) != mvfx_success) {
        if (kEffect->second.players == 0) {
            static_cast<void>(mvfxDestroyEffect(context_, kEffect->second.id));
            effects_.erase(kEffect);
        }
        return false;
    }
    ++emitter.started;
    ++kEffect->second.players;
    emitter.stages.push_back(Stage{.instance = instance, .effect = kEffect});
    // The birth it was on its way to comes when it would have, however
    // often its values change.
    if (motion.rate > 0 && emitter.owed > 0) {
        double left = emitter.owed / motion.rate;
        const auto kSteps = static_cast<std::int32_t>(std::min(std::ceil(left), kMostWaited)) + 1;
        static_cast<void>(mvfxInstance_Prewarm(context_, instance, left, MVFX_MAX_STEP_SECONDS, kSteps, &left));
    }
    return true;
}

void Particles::Simulation::prepare(Frame& frame, std::vector<Kept>& kept) {
    std::set<Key> present;
    for (const Kept& kKept : kept) {
        present.insert({kKept.instance->entity, kKept.instance->component});
    }
    for (auto each = emitters_.begin(); each != emitters_.end();) {
        if (present.contains(each->first)) {
            ++each;
            continue;
        }
        for (const Stage& kStage : each->second.stages) {
            end(kStage);
        }
        each = emitters_.erase(each);
    }
    for (Kept& each : kept) {
        const EmitterInstance& kInstance = *each.instance;
        const auto [kAt, kNew] = emitters_.try_emplace(Key{kInstance.entity, kInstance.component});
        Emitter& emitter = kAt->second;
        if (kNew) {
            emitter.position = kInstance.position;
            emitter.bursts = kInstance.emitter.bursts;
            emitter.seed =
                kInstance.emitter.seed != 0 ? kInstance.emitter.seed : seedOf(kInstance.entity, kInstance.component);
        }
        each.emitter = &emitter;
        // The stages before its last whose particles all died.
        for (std::size_t at = 0; at + 1 < emitter.stages.size();) {
            if (mvfxInstance_IsFinished(context_, emitter.stages[at].instance)) {
                end(emitter.stages[at]);
                emitter.stages.erase(emitter.stages.begin() + static_cast<std::ptrdiff_t>(at));
            } else {
                ++at;
            }
        }
        if (emitter.stages.empty() || emitter.stages.back().effect->first != each.motion) {
            trim(emitter, UINT32_MAX);
            if (!start(emitter, each.motion, each, each.jumped ? kInstance.position : emitter.position)) {
                ++frame.emittersLeftOut;
            }
        }
        const std::uint64_t kBurst =
            std::uint64_t{kInstance.emitter.bursts - emitter.bursts} * std::uint64_t{kInstance.emitter.burstCount};
        emitter.bursts = kInstance.emitter.bursts;
        each.burst = static_cast<std::uint32_t>(std::min<std::uint64_t>(kBurst, each.motion.capacity));
        frame.particlesLeftOut += static_cast<std::size_t>(kBurst - each.burst);
    }
}

std::array<double, 3> Particles::Simulation::along(const Kept& kept, double through) {
    std::array<double, 3> at = kept.instance->position;
    if (!kept.jumped) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            at.at(axis) = std::lerp(kept.emitter->position.at(axis), at.at(axis), through);
        }
    }
    return at;
}

void Particles::Simulation::step(std::span<const Kept> kept, double through, std::int64_t ticks) {
    for (const Kept& kKept : kept) {
        const Emitter& kEmitter = *kKept.emitter;
        if (kEmitter.stages.empty()) {
            continue;
        }
        const std::array<double, 3> kAt = along(kKept, through);
        const std::array<float, 4> kTurn = turnTo(kKept.instance->way);
        static_cast<void>(mvfxInstance_SetTransform(
            context_, kEmitter.stages.back().instance, kAt.data(), kTurn.data(), 1, kKept.jumped));
    }
    static_cast<void>(mvfxContext_StepTicks(context_, ticks));
}

void Particles::Simulation::burst(Frame& frame, const Kept& kept, const Limits& limits, double through) {
    Emitter& emitter = *kept.emitter;
    if (kept.burst == 0 || emitter.stages.empty()) {
        return;
    }
    // With no room beside those alive, in an instance of its own.
    if (alive(emitter.stages.back()) + kept.burst > kept.motion.capacity) {
        trim(emitter, limits.maximumParticlesPerEmitter - std::min(limits.maximumParticlesPerEmitter, kept.burst));
        if (!start(emitter, kept.motion, kept, along(kept, through))) {
            frame.particlesLeftOut += kept.burst;
            return;
        }
    }
    // Within the sphere, evenly through it.
    std::vector<double> places;
    places.reserve(std::size_t{kept.burst} * 3);
    const auto kNext = [&emitter] {
        return fractionOf(hashed(emitter.seed ^ hashed(emitter.drawn++)));
    };
    for (std::uint32_t at = 0; at < kept.burst; ++at) {
        const double kHeight = (2 * kNext()) - 1;
        const double kAround = 2 * std::numbers::pi * kNext();
        const double kRadius = kept.motion.radius * std::cbrt(kNext());
        const double kFlat = std::sqrt(std::max(1 - (kHeight * kHeight), 0.0));
        places.push_back(kept.instance->position[0] + (kRadius * kFlat * std::cos(kAround)));
        places.push_back(kept.instance->position[1] + (kRadius * kHeight));
        places.push_back(kept.instance->position[2] + (kRadius * kFlat * std::sin(kAround)));
    }
    mvfxSpawnRequest request{};
    request.count = static_cast<std::int32_t>(kept.burst);
    request.positions = places.data();
    if (mvfxInstance_Spawn(context_, emitter.stages.back().instance, 0, &request) != mvfx_success) {
        frame.particlesLeftOut += kept.burst;
    }
}

void Particles::Simulation::draw(Frame& frame,
                                 std::span<Kept> kept,
                                 const Viewer& viewer,
                                 const std::map<std::uint64_t, std::uint32_t>& materials,
                                 const Limits& limits) {
    // The nearest are given their room first.
    std::uint32_t room = limits.maximumParticles;
    for (auto each = kept.rbegin(); each != kept.rend(); ++each) {
        std::uint32_t held = 0;
        for (const Stage& kStage : each->emitter->stages) {
            held += alive(kStage);
        }
        each->count = std::min(held, room);
        room -= each->count;
        frame.particlesLeftOut += held - each->count;
    }
    frame.records.reserve(limits.maximumParticles - room);
    mvfxView view{};
    std::ranges::copy(viewer.eye, view.origin);
    std::ranges::copy(viewer.eye, view.eye);
    const Vector kForward = viewer.forward.value_or(Vector{0, 0, -1});
    std::ranges::copy(kForward, view.forward);
    // Any way across will do: no particle is expanded here.
    view.up[std::abs(kForward[1]) < std::abs(kForward[0]) ? 1 : 0] = 1;
    for (const Kept& kKept : kept) {
        if (kKept.count == 0) {
            continue;
        }
        const ParticleEmitter& kEmitter = kKept.instance->emitter;
        const std::size_t kFirst = frame.records.size();
        std::size_t stages = 0;
        for (const Stage& kStage : kKept.emitter->stages) {
            const std::size_t kAt = frame.records.size();
            const std::uint32_t kCount =
                std::min(alive(kStage), kKept.count - static_cast<std::uint32_t>(kAt - kFirst));
            if (kCount == 0) {
                continue;
            }
            frame.records.resize(kAt + kCount);
            scratch_.resize(std::max(scratch_.size(), std::size_t{kStage.effect->first.capacity} * 4));
            std::int64_t written = 0;
            if (mvfxInstance_WriteParticles(context_,
                                            kStage.instance,
                                            0,
                                            layout_,
                                            &view,
                                            scratch_.data(),
                                            static_cast<std::int64_t>(scratch_.size() * sizeof(std::uint32_t)),
                                            frame.records.data() + kAt,
                                            kCount,
                                            &written) != mvfx_success) {
                frame.records.resize(kAt);
                continue;
            }
            ++stages;
        }
        const std::span<ParticleRecord> kMade{frame.records.begin() + static_cast<std::ptrdiff_t>(kFirst),
                                              frame.records.end()};
        if (kMade.empty()) {
            continue;
        }
        if (stages > 1 && viewer.forward.has_value()) {
            std::ranges::stable_sort(kMade, std::ranges::greater{}, [&kForward](const ParticleRecord& record) {
                return (record.place[0] * kForward[0]) + (record.place[1] * kForward[1]) +
                       (record.place[2] * kForward[2]);
            });
        }
        // What the emitter shows its particles as.
        const std::array<float, 4> kStart = base::colorAndAlphaOf(kEmitter.colorStart);
        const std::array<float, 4> kEnd = base::colorAndAlphaOf(kEmitter.colorEnd);
        const float kSizeStart = std::max(kEmitter.sizeStart, 0.0F);
        const float kSizeEnd = std::max(kEmitter.sizeEnd, 0.0F);
        const std::uint32_t kColumns = std::clamp(kEmitter.columns, 1U, kMostCells);
        const std::uint32_t kRows = std::clamp(kEmitter.rows, 1U, kMostCells);
        const std::uint32_t kCells = kColumns * kRows;
        for (ParticleRecord& record : kMade) {
            const float kThrough = record.through;
            record.size *= kSizeStart + ((kSizeEnd - kSizeStart) * kThrough);
            record.color = {kStart[0] + ((kEnd[0] - kStart[0]) * kThrough),
                            kStart[1] + ((kEnd[1] - kStart[1]) * kThrough),
                            kStart[2] + ((kEnd[2] - kStart[2]) * kThrough),
                            kStart[3] + ((kEnd[3] - kStart[3]) * kThrough)};
            record.cell = std::min(static_cast<std::uint32_t>(kThrough * static_cast<float>(kCells)), kCells - 1);
        }
        const Motion& kMotion = kKept.motion;
        frame.emitters.push_back(EmitterDraw{.material = firstOf(materials, kEmitter.material),
                                             .first = static_cast<std::uint32_t>(kFirst),
                                             .count = static_cast<std::uint32_t>(kMade.size()),
                                             .columns = kColumns,
                                             .rows = kRows,
                                             .streak = std::clamp(kEmitter.streak, 0.0F, kMotion.lifetime),
                                             .lifetime = kMotion.lifetime * (1 - kMotion.variation),
                                             .acceleration = kMotion.acceleration,
                                             .drag = kMotion.drag});
    }
}

void Particles::Simulation::update(Frame& frame,
                                   std::span<const EmitterInstance> emitters,
                                   const Viewer& viewer,
                                   const std::map<std::uint64_t, std::uint32_t>& materials,
                                   const Limits& limits,
                                   double clock,
                                   double elapsed) {
    frame.emitters.clear();
    frame.records.clear();
    frame.emittersLeftOut = 0;
    frame.emittersHeld = 0;
    frame.particlesLeftOut = 0;
    // Ticks counted from the clock, so frames' roundings never add up.
    const auto kNow = static_cast<std::int64_t>(std::llround(clock * kTicksPerSecond));
    const std::int64_t kFrame = std::max<std::int64_t>(kNow - ticks_, 0);
    ticks_ = kNow;
    if (emitters.empty() && emitters_.empty()) {
        return;
    }
    if (!open()) {
        frame.emittersLeftOut = emitters.size();
        return;
    }
    std::vector<Kept> kept = keep(frame, emitters, viewer, limits, elapsed);
    prepare(frame, kept);
    if (kept.empty()) {
        return;
    }
    // Past twice the longest life every particle is one born since, so a
    // longer frame shows what this much of it does.
    const auto kMost = static_cast<std::int64_t>((2 * double{limits.maximumParticleLifetime} + 1) * kTicksPerSecond);
    const std::int64_t kTicks = std::min(kFrame, kMost);
    const bool kBursting = std::ranges::any_of(kept, [](const Kept& each) {
        return each.burst > 0;
    });
    // Bursts are born at the frame's end: a tick before it, so what they
    // inherit is the way the emitter goes.
    const std::int64_t kSteady = kBursting ? std::max<std::int64_t>(kTicks - 1, 0) : kTicks;
    constexpr auto kLongest = static_cast<std::int64_t>(MVFX_MAX_STEP_SECONDS * kTicksPerSecond);
    for (std::int64_t done = 0; done < kSteady;) {
        const std::int64_t kStep = std::min(kSteady - done, kLongest);
        done += kStep;
        step(kept, static_cast<double>(done) / static_cast<double>(kTicks), kStep);
    }
    for (Kept& each : kept) {
        each.emitter->owed += each.motion.rate * (static_cast<double>(kTicks) / kTicksPerSecond);
        each.emitter->owed -= std::floor(each.emitter->owed);
    }
    if (kBursting) {
        for (const Kept& kKept : kept) {
            burst(frame, kKept, limits, kTicks > 0 ? static_cast<double>(kSteady) / static_cast<double>(kTicks) : 1);
        }
        step(kept, 1, 1);
    }
    // In no time none was moved: the way to where it is now is the next
    // frame's to go.
    if (kTicks > 0 || kBursting) {
        for (Kept& each : kept) {
            each.emitter->position = each.instance->position;
        }
    }
    draw(frame, kept, viewer, materials, limits);
}

} // namespace rawframe::particles
