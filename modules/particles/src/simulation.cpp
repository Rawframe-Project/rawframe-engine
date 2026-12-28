#include "simulation.h"

#include "rawframe/base/color.h"
#include "rawframe/base/pcg.h"
#include "seeds.h"

#include <algorithm>
#include <array>
#include <bit>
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

/// The instances an emitter plays at once. With as many, it keeps the motion
/// it has until one of them is empty.
constexpr std::size_t kMostStages = 256;

/// The fewest seconds between the motions an emitter takes (its spread,
/// radius, acceleration, drag, variation and inheritance): each starts an
/// instance, so those that change every frame are taken thirty times a
/// second. Everything else is taken every frame.
constexpr double kBetweenChanges = 1.0 / 30;

/// An instance's parameters, by their places.
constexpr std::int32_t kRateGiven = 0;
constexpr std::int32_t kLifetimeGiven = 1;
constexpr std::int32_t kSpeedGiven = 2;
constexpr std::int32_t kGiven = 3;

/// Births a rate may owe past its mean: what is due at a frame's start and at
/// its end, and what a change of values carries over.
constexpr std::uint32_t kOwed = 4;

/// What an emitter held back waits for: room for this part of what it holds
/// in the long run, so that it does not stop and start every frame.
constexpr std::uint32_t kWaitsFor = 8;

/// The fewest particles an instance is given room for.
constexpr std::uint32_t kLeastRoom = 16;

/// What a view's instances have room for at once, for each particle it may
/// hold: an emitter that waits to burst holds its room, and one whose values
/// change has at most four times the room its particles need.
constexpr std::int64_t kRoomsHeld = 16;

/// The most seconds toward its next birth a new instance is taken through.
constexpr double kMostWaited = 1000;

/// What emitters that come back into view are caught up on in one frame, their
/// particles times the steps they go through: one that takes more does so alone.
constexpr double kMostCaughtUp = 65536;

/// The seconds between the places noted of an emitter out of the view, and of a
/// step along them as it is caught up.
constexpr double kWayStep = 0.25;

/// The most cells of a flipbook, as of a document's: the device reads a
/// particle's in half a word.
constexpr std::uint32_t kMostCells = 0x10000;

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

std::uint32_t firstOf(const std::map<std::uint64_t, std::uint32_t>& materials, std::uint64_t material) noexcept {
    const auto kFound = materials.find(material);
    return kFound != materials.end() ? kFound->second : 0;
}

/// A size as a particle has it: as far as a document's may go, as an emitter's
/// other lengths are held to.
float heldSize(float size) noexcept {
    return std::clamp(size, 0.0F, MVFX_MAX_EXTENT);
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

bool Particles::Simulation::open(const Limits& limits) {
    if (context_ != nullptr) {
        return true;
    }
    mvfxContextDef def = mvfxDefaultContextDef();
    // Every emitter's stages, bounded here by the emitters a view keeps.
    def.limits.effects = 65536;
    def.limits.instances = 65536;
    def.limits.layouts = 1;
    def.limits.particles = std::max<std::int64_t>(limits.maximumParticles, 1) * kRoomsHeld;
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

std::uint32_t Particles::Simulation::alive(const Emitter& emitter) {
    std::uint32_t all = 0;
    for (const Stage& kStage : emitter.stages) {
        all += alive(kStage);
    }
    return all;
}

std::uint32_t Particles::Simulation::flying() {
    std::uint32_t all = 0;
    for (const auto& [key, emitter] : emitters_) {
        all += emitter.left.has_value() ? 0 : alive(emitter);
    }
    return all;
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
    away_.clear();
    for (const EmitterInstance& kInstance : emitters) {
        const ParticleEmitter& kEmitter = kInstance.emitter;
        if (!sound(kInstance)) {
            frame.leaveOut({.entity = kInstance.entity, .component = kInstance.component, .why = LeftOut::Unsound});
            continue;
        }
        // Nothing to show: no particles, no life, or no size.
        const float kVariation = std::clamp(kEmitter.variation, 0.0F, 1.0F);
        const float kRate = std::clamp(kEmitter.rate, 0.0F, limits.maximumParticleRate);
        const float kLifetime = std::min(kEmitter.lifetime, limits.maximumParticleLifetime);
        const auto kKnown = emitters_.find(Key{kInstance.entity, kInstance.component});
        const bool kFlying = kKnown != emitters_.end() && alive(kKnown->second) > 0;
        // Turned off, it still shows what it has in the air.
        const bool kOff = (kRate <= 0 && kEmitter.burstCount == 0) || kLifetime <= 0;
        if ((kOff && !kFlying) || (kEmitter.sizeStart <= 0 && kEmitter.sizeEnd <= 0)) {
            continue;
        }
        bool held = kEmitter.rate > limits.maximumParticleRate || kEmitter.lifetime > limits.maximumParticleLifetime;
        const double kLongest = double{std::max(kLifetime, 0.0F)} * (1 + kVariation);
        // How fast it went since the frame before; nothing where it was not
        // known then.
        std::array<double, 3> velocity{};
        const bool kStill = !(elapsed > 0);
        bool jumped = false;
        if (kKnown != emitters_.end() && !kStill) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                velocity.at(axis) = (kInstance.position.at(axis) - kKnown->second.position.at(axis)) / elapsed;
            }
            jumped = std::hypot(velocity[0], velocity[1], velocity[2]) > limits.maximumInheritedSpeed;
        }
        if (rested_ && kKnown != emitters_.end() && !kKnown->second.left.has_value()) {
            stand(kKnown->first, kInstance, jumped || kStill, limits, elapsed);
        }
        const float kInherit = std::clamp(kEmitter.inherit, 0.0F, 1.0F);
        held = held || (jumped && kInherit > 0);
        const double kInherited = jumped ? 0 : std::hypot(velocity[0], velocity[1], velocity[2]) * kInherit;
        // How far its particles may reach from where it is: its sphere,
        // the farthest they travel, and their size.
        const float kAcceleration = std::hypot(kEmitter.accelerationX, kEmitter.accelerationY, kEmitter.accelerationZ);
        const float kWidest = std::max(heldSize(kEmitter.sizeStart), heldSize(kEmitter.sizeEnd)) * (1 + kVariation);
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
            // It stands until it is seen again. One turned off goes with its
            // last particle.
            if (kKnown != emitters_.end() &&
                (!kOff || passed(kKnown->second, elapsed) <= std::max(lasts(kKnown->second), elapsed))) {
                stand(kKnown->first, kInstance, jumped || kStill, limits, elapsed);
            }
            continue;
        }
        const float kExtent = MVFX_MAX_EXTENT;
        kept.push_back(Kept{
            .instance = &kInstance,
            .distance = std::hypot(kCenter[0], kCenter[1], kCenter[2]),
            .motion = {.spread = std::clamp(kEmitter.spread, 0.0F, std::numbers::pi_v<float>),
                       .radius = std::clamp(kEmitter.radius, 0.0F, kExtent),
                       .acceleration = {std::clamp(kEmitter.accelerationX, -kExtent, kExtent),
                                        std::clamp(kEmitter.accelerationY, -kExtent, kExtent),
                                        std::clamp(kEmitter.accelerationZ, -kExtent, kExtent)},
                       .drag = std::clamp(kEmitter.drag, 0.0F, MVFX_MAX_DRAG),
                       .variation = kVariation,
                       .inherit = kInherit,
                       .bursts = kEmitter.burstCount > 0,
                       .sorted = viewer.forward.has_value()},
            .flow = {.rate = kRate,
                     .lifetime = std::max(kLifetime, 0.0F),
                     .speed = std::clamp(kEmitter.speed, -kExtent / 2, kExtent / 2)},
            // In no time it can only have jumped.
            .jumped = jumped || kStill,
            .held = held,
            .drains = kOff,
        });
    }
    rested_ = false;
    // The nearest up to the limit, drawn farthest first.
    std::ranges::stable_sort(kept, {}, &Kept::distance);
    bound(kept, limits, elapsed);
    share(frame, kept, limits, elapsed);
    std::ranges::reverse(kept);
    frame.emittersHeld = static_cast<std::size_t>(std::ranges::count(kept, true, &Kept::held));
    return kept;
}

double Particles::Simulation::passed(const Emitter& emitter, double elapsed) const noexcept {
    return emitter.left.has_value() ? now_ - *emitter.left : elapsed;
}

double Particles::Simulation::lasts(const Emitter& emitter) noexcept {
    double last = 0;
    const double kLeft = emitter.left.value_or(0);
    for (const Poured& kPoured : emitter.poured) {
        last = std::max(last, std::min(kPoured.ended, kLeft) + kPoured.longest - kLeft);
    }
    for (const Burst& kBurst : emitter.flying) {
        last = std::max(last, kBurst.until - kLeft);
    }
    return last;
}

double Particles::Simulation::strideOf(const Emitter& emitter, double particles, double seconds) noexcept {
    const bool kMoved = std::ranges::any_of(emitter.way, [&](const Point& point) {
        return point.at != emitter.way.front().at;
    });
    return kMoved ? std::clamp(particles * seconds / kMostCaughtUp, kWayStep, MVFX_MAX_STEP_SECONDS)
                  : MVFX_MAX_STEP_SECONDS;
}

void Particles::Simulation::stand(
    const Key& key, const EmitterInstance& instance, bool jumped, const Limits& limits, double elapsed) {
    Emitter& emitter = emitters_.at(key);
    away_.insert(key);
    if (!emitter.left.has_value()) {
        emitter.left = now_ - elapsed;
        emitter.way = {{.when = *emitter.left, .at = emitter.position}};
        for (const Stage& kStage : emitter.stages) {
            static_cast<void>(mvfxInstance_SetVisible(context_, kStage.instance, false));
        }
    }
    std::vector<Point>& way = emitter.way;
    if (jumped && emitter.position != instance.position) {
        way.clear();
    }
    if (way.size() > 1 && now_ - way[way.size() - 2].when < kWayStep) {
        way.pop_back();
    }
    way.push_back({.when = now_, .at = instance.position});
    // The longest a particle lives, its variation counted, whatever its life is
    // now: it may be another by the time it is seen.
    const double kLongest = 2.0 * limits.maximumParticleLifetime;
    while (way.size() > 2 && way[1].when <= now_ - kLongest) {
        way.erase(way.begin());
    }
    emitter.position = instance.position;
    emitter.bursts.take(instance.emitter.bursts, elapsed);
}

void Particles::Simulation::bound(std::vector<Kept>& kept, const Limits& limits, double elapsed) {
    double caught = 0;
    std::erase_if(kept, [&](const Kept& each) {
        const Key kKey{each.instance->entity, each.instance->component};
        const auto kKnown = emitters_.find(kKey);
        if (kKnown == emitters_.end() || !kKnown->second.left.has_value()) {
            return false;
        }
        const double kLongest = longestOf(each.motion, each.flow);
        const double kGone = passed(kKnown->second, elapsed);
        const double kNew = std::min(kGone, kLongest);
        const bool kLives = kGone < lasts(kKnown->second);
        const double kParticles = (each.flow.rate * kNew) + (kLives ? alive(kKnown->second) : 0);
        const double kSeconds = kLives ? kGone : kNew;
        const double kTakes = kParticles * kSeconds / strideOf(kKnown->second, kParticles, kSeconds);
        const bool kWaits = caught > 0 && caught + kTakes > kMostCaughtUp;
        if (kWaits) {
            stand(kKey, *each.instance, each.jumped, limits, elapsed);
        } else {
            caught += kTakes;
        }
        return kWaits;
    });
}

double Particles::Simulation::longestOf(const Motion& motion, const Flow& flow) noexcept {
    return double{flow.lifetime} * (1 + motion.variation);
}

double Particles::Simulation::between(double longest) noexcept {
    // Those of its longest life are half as many as it may play.
    return std::max(kBetweenChanges, longest * 2 / static_cast<double>(kMostStages));
}

std::uint32_t Particles::Simulation::staying(Emitter& emitter, std::uint32_t held, double elapsed) const {
    std::erase_if(emitter.flying, [this](const Burst& burst) {
        return burst.until <= now_;
    });
    std::erase_if(emitter.poured, [this](const Poured& poured) {
        return poured.ended + poured.longest <= now_;
    });
    double most = 1;
    for (const Poured& kPoured : emitter.poured) {
        const double kFrom = std::max(kPoured.began, now_ - kPoured.longest);
        most += kPoured.rate * std::max(std::min(kPoured.ended, now_ - elapsed) - kFrom, 0.0);
    }
    for (const Burst& kBurst : emitter.flying) {
        most += kBurst.count;
    }
    return static_cast<std::uint32_t>(std::min(std::ceil(most), static_cast<double>(held)));
}

void Particles::Simulation::share(Frame& frame, std::vector<Kept>& kept, const Limits& limits, double elapsed) {
    const std::uint32_t kMost = limits.maximumParticlesPerEmitter;
    // What is in the air stays: only the room beside it is given.
    std::vector<std::uint32_t> held(kept.size());
    std::vector<std::uint32_t> stays(kept.size());
    std::uint32_t open = limits.maximumParticles;
    for (std::size_t at = 0; at < kept.size(); ++at) {
        const auto kKnown = emitters_.find(Key{kept[at].instance->entity, kept[at].instance->component});
        if (kKnown != emitters_.end()) {
            held[at] = alive(kKnown->second);
            stays[at] = staying(kKnown->second, held[at], passed(kKnown->second, elapsed));
            open -= std::min(open, stays[at]);
        }
    }
    // What the emitters hold in the long run: the nearest first.
    std::uint32_t left = limits.maximumParticles;
    std::vector<bool> goes(kept.size());
    for (std::size_t at = 0; at < kept.size(); ++at) {
        Kept& each = kept[at];
        const std::uint32_t kRoom = std::min(kMost, left);
        const bool kPast = at >= limits.maximumEmitters || kRoom == 0;
        if (kPast || each.drains) {
            // Of those past the limit, as many drain as the limit.
            goes[at] = held[at] == 0 || at >= 2 * limits.maximumEmitters;
            if (goes[at] && !each.drains) {
                frame.leaveOut({.entity = each.instance->entity,
                                .component = each.instance->component,
                                .why = at >= limits.maximumEmitters ? LeftOut::PastTheLimit : LeftOut::NoRoom});
            }
            each.held = kPast && !each.drains;
            each.drains = true;
            left -= std::min(left, stays[at]);
            continue;
        }
        const ParticleEmitter& kEmitter = each.instance->emitter;
        const auto kKnown = emitters_.find(Key{each.instance->entity, each.instance->component});
        const bool kNew = kKnown == emitters_.end();
        Flow& flow = each.flow;
        // Its steady particles have half its room at least. Where they need
        // more than there is, fewer are born, evenly, so it never runs dry.
        // Room other emitters leave goes by halves, so that its rate does
        // not follow their every particle.
        each.stays = stays[at];
        const std::uint32_t kBurst = std::min(kEmitter.burstCount, kMost);
        std::uint32_t steadyRoom = std::max(kMost - kBurst, (kMost + 1) / 2);
        if (kRoom < kMost) {
            const std::uint32_t kBeside = std::max(kRoom - std::min(kBurst, kRoom), (kRoom + 1) / 2);
            steadyRoom = std::min(steadyRoom, std::bit_floor(kBeside));
        }
        const double kLongest = longestOf(each.motion, flow);
        const double kWanted = flow.rate > 0 ? std::ceil(flow.rate * kLongest) + kOwed : 0;
        const bool kThinned = kWanted > steadyRoom;
        each.held = each.held || kThinned || kEmitter.burstCount > kMost;
        if (kThinned) {
            flow.rate = static_cast<float>((steadyRoom > 2 * kOwed ? steadyRoom - kOwed : steadyRoom) / kLongest);
        }
        const auto kSteady = static_cast<std::uint32_t>(std::min(kWanted, static_cast<double>(steadyRoom)));
        // Its steady births, where there is room for them all; one held back
        // waits for some more.
        const double kPassed = kNew ? elapsed : passed(kKnown->second, elapsed);
        const auto kBirths =
            static_cast<std::uint32_t>(flow.rate > 0 ? std::min(std::ceil(flow.rate * std::min(kPassed, kLongest)) + 1,
                                                                static_cast<double>(kSteady))
                                                     : 0);
        const std::uint32_t kAsks = kBirths + (!kNew && kKnown->second.waits ? kSteady / kWaitsFor : 0);
        each.drains = kBirths > 0 && (kAsks > open || stays[at] + kAsks > kMost);
        // Bursts leave its steady particles the room they come to need.
        const std::uint64_t kBursting = kNew ? 0
                                             : std::uint64_t{kKnown->second.bursts.to(kEmitter.bursts, elapsed)} *
                                                   std::uint64_t{kEmitter.burstCount};
        if (!each.drains) {
            open -= kBirths;
            std::uint32_t flying = 0;
            if (!kNew) {
                for (const Burst& kFlying : kKnown->second.flying) {
                    flying += kFlying.count;
                }
            }
            const std::uint32_t kTaken = std::max(stays[at] + kBirths, flying + kSteady);
            each.burst = static_cast<std::uint32_t>(
                std::min<std::uint64_t>(kBursting, std::min(open, kMost - std::min(kMost, kTaken))));
            open -= each.burst;
            each.births = kBirths + each.burst;
        }
        // Room for its steady particles, and for its bursts of one frame
        // twice over.
        each.motion.capacity = static_cast<std::uint32_t>(
            std::clamp<std::uint64_t>(kSteady + (std::uint64_t{std::max(kBurst, each.burst)} * kBurstsHeld), 1, kMost));
        frame.particlesLeftOut += static_cast<std::size_t>(kBursting - each.burst);
        // What it holds now, or comes to hold, is not another's.
        left -= std::min(kRoom, std::max(stays[at], kSteady) + each.burst);
    }
    std::size_t at = 0;
    std::erase_if(kept, [&](const Kept&) {
        return goes[at++];
    });
}

bool Particles::Simulation::poursOtherwise(const Emitter& emitter, const Flow& flow, double longest) {
    return std::ranges::any_of(emitter.poured, [&](const Poured& poured) {
        return poured.rate != flow.rate || poured.longest != longest + (1 / kTicksPerSecond);
    });
}

void Particles::Simulation::pour(Emitter& emitter, double rate, double longest, double when) {
    if (!emitter.poured.empty() && std::isinf(emitter.poured.back().ended)) {
        Poured& last = emitter.poured.back();
        // A tick longer, as its particles are born and die on ticks.
        if (last.rate == rate && last.longest == longest + (1 / kTicksPerSecond)) {
            return;
        }
        last.ended = when;
    }
    if (rate > 0) {
        emitter.poured.push_back({.rate = rate, .longest = longest + (1 / kTicksPerSecond), .began = when});
    }
}

void Particles::Simulation::set(Stage& stage, const Flow& flow) {
    if (flow == stage.flow) {
        return;
    }
    stage.flow = flow;
    for (const auto& [kPlace, kValue] : {std::pair{kRateGiven, flow.rate},
                                         std::pair{kLifetimeGiven, flow.lifetime},
                                         std::pair{kSpeedGiven, flow.speed}}) {
        const std::array<float, 4> kFour = {kValue, 0, 0, 0};
        static_cast<void>(mvfxInstance_SetParameter(context_, stage.instance, kPlace, kFour.data()));
    }
}

void Particles::Simulation::stop(Emitter& emitter) {
    if (emitter.stages.empty()) {
        return;
    }
    const Stage& kLast = emitter.stages.back();
    // What its rate came to, less what it bore of it: the birth it is on
    // its way to, which the next stage bears when it would have.
    mvfxEmitterStats stats{};
    if (mvfxInstance_GetEmitterStats(context_, kLast.instance, 0, &stats) == mvfx_success) {
        const auto kBorn = static_cast<double>(stats.owed - std::min(stats.owed, kLast.bursted));
        emitter.owed = std::clamp(kLast.came - kBorn, 0.0, 1.0);
    }
    static_cast<void>(mvfxInstance_Stop(context_, kLast.instance, mvfx_stopEmitting));
}

void Particles::Simulation::end(const Stage& stage) {
    static_cast<void>(mvfxDestroyInstance(context_, stage.instance));
    if (--stage.effect->second.players == 0) {
        static_cast<void>(mvfxDestroyEffect(context_, stage.effect->second.id));
        effects_.erase(stage.effect);
    }
}

bool Particles::Simulation::start(const Kept& kept, const std::array<double, 3>& at, double when) {
    Emitter& emitter = *kept.emitter;
    if (emitter.stages.size() >= kMostStages) {
        return false;
    }
    Motion motion = kept.motion;
    if (!emitter.stages.empty()) {
        // Room for what it has to hold until it may take another motion,
        // twice over, and for twice what the one before had where its motion
        // stands: one that changes every frame takes little, and one that
        // stands soon has it all.
        const Stage& kBefore = emitter.stages.back();
        const std::uint32_t kStood = plays(kBefore, motion) ? kBefore.effect->first.capacity : 0;
        const auto kSoon = static_cast<std::uint32_t>(std::min(
            std::ceil(kept.flow.rate * between(longestOf(motion, kept.flow))), static_cast<double>(motion.capacity)));
        motion.capacity =
            std::min(motion.capacity, std::bit_ceil(std::max({kLeastRoom, (kept.births + kSoon) * 2, kStood * 2})));
    }
    const auto [kEffect, kNew] = effects_.try_emplace(motion);
    if (kNew) {
        mvfxEmitterDef def = mvfxDefaultEmitterDef();
        def.capacity = static_cast<std::int32_t>(motion.capacity);
        def.hostSpawnCapacity = motion.bursts ? def.capacity : 0;
        // One a second, one second and one meter a second, each times what
        // the instance is given.
        def.rate = 1;
        def.rateParameter = kRateGiven;
        def.inheritVelocity = motion.inherit;
        def.lifetime = {.kind = mvfx_sourceParameter,
                        .range = {.min = 1 - motion.variation, .max = 1 + motion.variation},
                        .curve = {},
                        .parameter = kLifetimeGiven};
        // Its particles set off about the instance's +Y, which is turned the
        // way the emitter emits; a negative speed goes the other way.
        def.velocity.mode = mvfx_directionCone;
        def.velocity.direction[0] = 0;
        def.velocity.direction[1] = 1;
        def.velocity.direction[2] = 0;
        def.velocity.coneAngle = motion.spread;
        def.velocity.speed = {.kind = mvfx_sourceParameter,
                              .range = {.min = 1 - motion.variation, .max = 1 + motion.variation},
                              .curve = {},
                              .parameter = kSpeedGiven};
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
        constexpr std::array<float, std::size_t{kGiven} * 4> kNone{};
        effect.parameters = kNone.data();
        effect.parameterCount = kGiven;
        if (mvfxCreateEffect(context_, &effect, &kEffect->second.id, nullptr) != mvfx_success) {
            effects_.erase(kEffect);
            return false;
        }
    }
    mvfxInstanceDef def = mvfxDefaultInstanceDef();
    def.effect = kEffect->second.id;
    std::ranges::copy(at, def.origin);
    std::ranges::copy(turnTo(kept.instance->way), def.rotation);
    // Out of the view it stands.
    def.offscreen = mvfx_offscreenPause;
    // Each stage draws numbers of its own.
    def.seed = std::max(base::pcg(emitter.seed + emitter.started), 1U);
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
    stop(emitter);
    if (emitter.stages.empty() || !plays(emitter.stages.back(), motion)) {
        emitter.changed = when;
    }
    emitter.stages.push_back(Stage{.instance = instance, .effect = kEffect});
    Stage& stage = emitter.stages.back();
    set(stage, kept.flow);
    // The birth it was on its way to comes when it would have, however
    // often its values change.
    if (stage.flow.rate > 0 && emitter.owed > 0) {
        stage.came = emitter.owed;
        double left = emitter.owed / stage.flow.rate;
        const auto kSteps = static_cast<std::int32_t>(std::min(std::ceil(left), kMostWaited)) + 1;
        static_cast<void>(mvfxInstance_Prewarm(context_, instance, left, MVFX_MAX_STEP_SECONDS, kSteps, &left));
    }
    return true;
}

bool Particles::Simulation::plays(const Stage& stage, const Motion& motion) {
    Motion played = stage.effect->first;
    played.capacity = motion.capacity;
    return played == motion;
}

void Particles::Simulation::forget(std::map<Key, Emitter>::iterator emitter) {
    for (const Stage& kStage : emitter->second.stages) {
        end(kStage);
    }
    emitters_.erase(emitter);
}

void Particles::Simulation::rest(std::span<const Kept> kept, const Limits& limits) {
    std::set<Key> present;
    for (const Kept& kKept : kept) {
        present.insert({kKept.instance->entity, kKept.instance->component});
    }
    // By how long they are gone, the longest first.
    std::vector<std::pair<double, Key>> resting;
    std::uint64_t room = 0;
    for (auto each = emitters_.begin(); each != emitters_.end();) {
        const auto kAt = each++;
        auto& [key, emitter] = *kAt;
        if (present.contains(key)) {
            continue;
        }
        if (!away_.contains(key)) {
            forget(kAt);
            continue;
        }
        for (const Stage& kStage : emitter.stages) {
            room += kStage.effect->first.capacity;
        }
        resting.emplace_back(*emitter.left, key);
    }
    std::ranges::sort(resting);
    std::size_t count = resting.size();
    for (const auto& [kLeft, kKey] : resting) {
        if (count <= limits.maximumEmitters && room <= limits.maximumParticles) {
            break;
        }
        const auto kAt = emitters_.find(kKey);
        for (const Stage& kStage : kAt->second.stages) {
            room -= kStage.effect->first.capacity;
        }
        forget(kAt);
        --count;
    }
}

bool Particles::Simulation::needsStage(const Kept& kept, double when) {
    const Emitter& emitter = *kept.emitter;
    if (emitter.stages.empty()) {
        return true;
    }
    // Its motion changed, and the one it has it had long enough; or its last
    // has no room for what is born now, and another would: one with more, or
    // with none of what was born at a rate or of a life it has no more, which
    // stays there and lives on.
    const double kLongest = longestOf(kept.motion, kept.flow);
    const Stage& kLast = emitter.stages.back();
    const std::uint32_t kHas = kLast.effect->first.capacity;
    const std::uint32_t kAlive = alive(kLast);
    return (!plays(kLast, kept.motion) && when - emitter.changed >= between(kLongest)) ||
           (kHas < kept.motion.capacity && kAlive + kept.births > kHas) ||
           (std::min(kAlive, kept.stays) + kept.births > kHas && poursOtherwise(emitter, kept.flow, kLongest));
}

void Particles::Simulation::catchUp(const Kept& kept, double elapsed) {
    Emitter& emitter = *kept.emitter;
    const double kBegins = now_ - elapsed;
    const double kLongest = longestOf(kept.motion, kept.flow);
    double from = *emitter.left;
    if (kBegins - from >= lasts(emitter)) {
        // All it left with is dead.
        for (const Stage& kStage : emitter.stages) {
            end(kStage);
        }
        emitter.stages.clear();
        emitter.poured.clear();
        emitter.flying.clear();
        emitter.owed = 0;
        from = std::max(from, kBegins - kLongest);
    }
    const auto kWas = [&way = emitter.way](double when) {
        const auto kNext = std::ranges::find_if(way, [when](const Point& point) {
            return point.when >= when;
        });
        if (kNext == way.begin() || kNext == way.end()) {
            return kNext == way.end() ? way.back().at : kNext->at;
        }
        const Point& kBefore = *(kNext - 1);
        std::array<double, 3> at{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            at.at(axis) = std::lerp(
                kBefore.at.at(axis), kNext->at.at(axis), (when - kBefore.when) / (kNext->when - kBefore.when));
        }
        return at;
    };
    for (const Stage& kStage : emitter.stages) {
        static_cast<void>(mvfxInstance_SetVisible(context_, kStage.instance, true));
    }
    // What it bears now it bore all the while.
    if (!kept.drains && needsStage(kept, kBegins)) {
        static_cast<void>(start(kept, kWas(from), kBegins));
    }
    Flow flow = kept.flow;
    flow.rate = kept.drains ? 0 : flow.rate;
    if (!emitter.stages.empty()) {
        Stage& last = emitter.stages.back();
        set(last, flow);
        pour(emitter, flow.rate, kLongest, from);
        const std::array<float, 4> kTurn = turnTo(kept.instance->way);
        const double kSeconds = kBegins - from;
        const double kParticles = (flow.rate * std::min(kSeconds, kLongest)) + alive(emitter);
        const double kStride = strideOf(emitter, kParticles, kSeconds);
        static_cast<void>(mvfxInstance_SetTransform(context_, last.instance, kWas(from).data(), kTurn.data(), 1, true));
        while (from < kBegins) {
            const double kStep = std::min(kBegins - from, kStride);
            from = kStep < kStride ? kBegins : from + kStep;
            static_cast<void>(
                mvfxInstance_SetTransform(context_, last.instance, kWas(from).data(), kTurn.data(), 1, false));
            for (const Stage& kStage : emitter.stages) {
                static_cast<void>(
                    mvfxInstance_Prewarm(context_, kStage.instance, kStep, MVFX_MAX_STEP_SECONDS, 1, nullptr));
            }
            last.came += flow.rate * kStep;
        }
    }
    emitter.left.reset();
    emitter.way.clear();
}

void Particles::Simulation::prepare(Frame& frame, std::vector<Kept>& kept, const Limits& limits, double elapsed) {
    const double kBegins = now_ - elapsed;
    rest(kept, limits);
    for (Kept& each : kept) {
        const EmitterInstance& kInstance = *each.instance;
        const auto [kAt, kNew] = emitters_.try_emplace(Key{kInstance.entity, kInstance.component});
        Emitter& emitter = kAt->second;
        if (kNew) {
            emitter.position = kInstance.position;
            emitter.bursts = base::Steps{kInstance.emitter.bursts};
            emitter.seed =
                kInstance.emitter.seed != 0 ? kInstance.emitter.seed : seedOf(kInstance.entity, kInstance.component);
        }
        each.emitter = &emitter;
        if (emitter.left.has_value()) {
            catchUp(each, elapsed);
            // Those it caught up on are in the air by now.
            const double kRate = each.drains ? 0 : each.flow.rate;
            each.births = each.burst + (kRate > 0 ? static_cast<std::uint32_t>(std::ceil(kRate * elapsed)) + 1 : 0);
        }
        // The stages before its last whose particles all died.
        for (std::size_t at = 0; at + 1 < emitter.stages.size();) {
            if (mvfxInstance_IsFinished(context_, emitter.stages[at].instance)) {
                end(emitter.stages[at]);
                emitter.stages.erase(emitter.stages.begin() + static_cast<std::ptrdiff_t>(at));
            } else {
                ++at;
            }
        }
        emitter.waits = each.drains;
        const double kLongest = longestOf(each.motion, each.flow);
        if (each.drains) {
            each.flow.rate = 0;
            if (!emitter.stages.empty()) {
                set(emitter.stages.back(), each.flow);
            }
            pour(emitter, 0, kLongest, kBegins);
            emitter.bursts.take(kInstance.emitter.bursts, elapsed);
            continue;
        }
        if (needsStage(each, kBegins) && !start(each, each.jumped ? kInstance.position : emitter.position, kBegins) &&
            emitter.stages.empty()) {
            frame.leaveOut({.entity = kInstance.entity, .component = kInstance.component, .why = LeftOut::NotStarted});
        }
        if (!emitter.stages.empty()) {
            set(emitter.stages.back(), each.flow);
            pour(emitter, each.flow.rate, kLongest, kBegins);
        }
        emitter.bursts.take(kInstance.emitter.bursts, elapsed);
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
        Emitter& emitter = *kKept.emitter;
        if (emitter.stages.empty()) {
            continue;
        }
        Stage& last = emitter.stages.back();
        last.came += last.flow.rate * (static_cast<double>(ticks) / kTicksPerSecond);
        const std::array<double, 3> kAt = along(kKept, through);
        const std::array<float, 4> kTurn = turnTo(kKept.instance->way);
        static_cast<void>(
            mvfxInstance_SetTransform(context_, last.instance, kAt.data(), kTurn.data(), 1, kKept.jumped));
    }
    static_cast<void>(mvfxContext_StepTicks(context_, ticks));
}

void Particles::Simulation::burst(Frame& frame, const Kept& kept, double through) {
    Emitter& emitter = *kept.emitter;
    if (kept.burst == 0) {
        return;
    }
    const auto kRoomNow = [&]() {
        return !emitter.stages.empty()
                   ? emitter.stages.back().effect->first.capacity -
                         std::min(emitter.stages.back().effect->first.capacity, alive(emitter.stages.back()))
                   : 0;
    };
    // With no room beside those alive, in an instance of its own; without
    // one, as many as there is room for.
    std::uint32_t count = kept.burst;
    if (kRoomNow() < count && !start(kept, along(kept, through), now_)) {
        count = kRoomNow();
        frame.particlesLeftOut += kept.burst - count;
        if (count == 0) {
            return;
        }
    }
    // From its shape and at its speed, as its steady births are.
    mvfxSpawnRequest request{};
    request.count = static_cast<std::int32_t>(count);
    if (mvfxInstance_Spawn(context_, emitter.stages.back().instance, 0, &request) != mvfx_success) {
        frame.particlesLeftOut += count;
        return;
    }
    emitter.stages.back().bursted += count;
    emitter.flying.push_back({.count = count, .until = now_ + longestOf(kept.motion, kept.flow)});
}

void Particles::Simulation::draw(Frame& frame,
                                 std::vector<Placed>& drawn,
                                 std::span<Kept> kept,
                                 const Viewer& viewer,
                                 const std::map<std::uint64_t, std::uint32_t>& materials,
                                 const Limits& limits) {
    // What found no room to be born.
    for (const Kept& kKept : kept) {
        for (Stage& stage : kKept.emitter->stages) {
            mvfxEmitterStats stats{};
            if (mvfxInstance_GetEmitterStats(context_, stage.instance, 0, &stats) == mvfx_success) {
                frame.particlesLeftOut += static_cast<std::size_t>(stats.birthsDropped - stage.dropped);
                stage.dropped = stats.birthsDropped;
            }
        }
    }
    // The nearest are given their room first.
    std::uint32_t room = limits.maximumParticles;
    for (auto each = kept.rbegin(); each != kept.rend(); ++each) {
        const std::uint32_t kHeld = alive(*each->emitter);
        each->count = std::min(kHeld, room);
        room -= each->count;
        frame.particlesLeftOut += kHeld - each->count;
    }
    frame.records.reserve(frame.records.size() + limits.maximumParticles - room);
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
        const float kSizeStart = heldSize(kEmitter.sizeStart);
        const float kSizeEnd = heldSize(kEmitter.sizeEnd);
        const std::uint32_t kColumns = std::clamp(kEmitter.columns, 1U, kMostCells);
        const std::uint32_t kRows = std::clamp(kEmitter.rows, 1U, kMostCells / kColumns);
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
        drawn.push_back(Placed{.distance = kKept.distance,
                               .body = bodyOf(kKept.instance->entity, kKept.instance->component, false),
                               .draw = {.material = firstOf(materials, kEmitter.material),
                                        .first = static_cast<std::uint32_t>(kFirst),
                                        .count = static_cast<std::uint32_t>(kMade.size()),
                                        .columns = kColumns,
                                        .rows = kRows,
                                        .streak = std::clamp(kEmitter.streak, 0.0F, kKept.flow.lifetime),
                                        .lifetime = kKept.flow.lifetime * (1 - kMotion.variation),
                                        .acceleration = kMotion.acceleration,
                                        .drag = kMotion.drag}});
    }
}

void Particles::Simulation::update(Frame& frame,
                                   std::vector<Placed>& drawn,
                                   std::span<const EmitterInstance> emitters,
                                   const Viewer& viewer,
                                   const std::map<std::uint64_t, std::uint32_t>& materials,
                                   const Limits& limits,
                                   double clock,
                                   double elapsed) {
    // Ticks counted from the clock, so frames' roundings never add up.
    const auto kNow = static_cast<std::int64_t>(std::llround(clock * kTicksPerSecond));
    const std::int64_t kFrame = std::max<std::int64_t>(kNow - ticks_, 0);
    ticks_ = kNow;
    if (emitters.empty() && emitters_.empty()) {
        return;
    }
    if (!open(limits)) {
        for (const EmitterInstance& each : emitters) {
            frame.leaveOut({.entity = each.entity, .component = each.component, .why = LeftOut::NotStarted});
        }
        return;
    }
    now_ = clock;
    std::vector<Kept> kept = keep(frame, emitters, viewer, limits, elapsed);
    prepare(frame, kept, limits, elapsed);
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
    if (kBursting) {
        for (const Kept& kKept : kept) {
            burst(frame, kKept, kTicks > 0 ? static_cast<double>(kSteady) / static_cast<double>(kTicks) : 1);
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
    draw(frame, drawn, kept, viewer, materials, limits);
}

} // namespace rawframe::particles
