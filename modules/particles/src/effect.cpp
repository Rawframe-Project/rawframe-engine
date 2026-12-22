#include "effect.h"

#include "rawframe/base/color.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <iterator>
#include <numbers>
#include <vector>

namespace rawframe::particles {

namespace {

/// A shape of Maul VFX stands along +Z, a document's along +Y: this takes
/// one to the other.
constexpr std::array<float, 4> kUpright = {-0.70710678F, 0, 0, 0.70710678F};

/// The shortest life a particle has: one tick of the simulation's clock.
constexpr float kTick = 1.0F / MVFX_TICKS_PER_SECOND;

/// The arrays a definition points into, kept until its effect is made.
struct Held {
    std::deque<std::vector<mvfxBurst>> bursts;
    std::deque<std::vector<mvfxForce>> forces;
    std::deque<std::vector<mvfxCollider>> colliders;
    std::deque<std::vector<mvfxCurveKey>> keys;
    std::deque<std::vector<mvfxColorKey>> colors;
    std::deque<std::vector<mvfxAlphaKey>> alphas;
};

mvfxSimulationSpace spaceOf(bool world) noexcept {
    return world ? mvfx_spaceWorld : mvfx_spaceLocal;
}

mvfxScalarSource sourceOf(const vfx::Drawn& drawn) noexcept {
    mvfxScalarSource made = mvfxMakeRangeSource(drawn.minimum, drawn.maximum);
    if (drawn.parameter.has_value()) {
        made.kind = mvfx_sourceParameter;
        made.parameter = static_cast<std::int32_t>(*drawn.parameter);
    }
    return made;
}

mvfxShape shapeOf(const vfx::Shape& shape, mvfxShape made) noexcept {
    constexpr std::array<mvfxShapeKind, 7> kKinds = {mvfx_shapePoint,
                                                     mvfx_shapeLine,
                                                     mvfx_shapeCircle,
                                                     mvfx_shapeSphere,
                                                     mvfx_shapeHemisphere,
                                                     mvfx_shapeBox,
                                                     mvfx_shapeCone};
    made.kind = kKinds.at(static_cast<std::size_t>(shape.kind));
    std::ranges::copy(shape.at, made.offset);
    // A line lies along +X in both, and a box has no way of its own.
    if (shape.kind != vfx::ShapeKind::Line && shape.kind != vfx::ShapeKind::Box) {
        std::ranges::copy(kUpright, made.rotation);
    }
    made.radius = shape.radius;
    made.length = shape.length;
    std::ranges::copy(shape.half, made.halfExtents);
    made.angle = shape.angle;
    made.thickness = shape.depth;
    return made;
}

mvfxForce forceOf(const vfx::Force& force) noexcept {
    mvfxForce made{};
    constexpr std::array<mvfxForceKind, 5> kKinds = {
        mvfx_forceWind, mvfx_forceHostWind, mvfx_forceAttractor, mvfx_forceVortex, mvfx_forceTurbulence};
    made.kind = kKinds.at(static_cast<std::size_t>(force.kind));
    made.space = spaceOf(force.world);
    std::ranges::copy(force.vector, made.vector);
    std::ranges::copy(force.at, made.point);
    made.strength =
        sourceOf({.minimum = force.strength, .maximum = force.strength, .parameter = force.strengthParameter});
    made.softening = std::max(force.radius, MVFX_MIN_SOFTENING);
    made.pull = force.pull;
    made.falloff.kind = force.reach > 0 ? mvfx_falloffSphere : mvfx_falloffNone;
    std::ranges::copy(force.at, made.falloff.center);
    made.falloff.axis[1] = 1;
    made.falloff.radius = force.reach;
    made.falloff.exponent = 1;
    made.falloff.rotation[3] = 1;
    made.fieldMode = mvfx_fieldAcceleration;
    made.noise = {.frequency = force.frequency,
                  .octaves = static_cast<std::int32_t>(force.octaves),
                  .lacunarity = 2,
                  .gain = 0.5F,
                  .scroll = {force.vector[0], force.vector[1], force.vector[2]},
                  .seed = 0,
                  .seedPerInstance = true};
    made.boxRotation[3] = 1;
    return made;
}

mvfxCollider colliderOf(const vfx::Collider& collider) noexcept {
    mvfxCollider made{};
    constexpr std::array<mvfxColliderKind, 3> kKinds = {mvfx_colliderPlane, mvfx_colliderSphere, mvfx_colliderBox};
    made.kind = kKinds.at(static_cast<std::size_t>(collider.kind));
    made.space = spaceOf(collider.world);
    made.inside = collider.inside;
    std::ranges::copy(collider.at, made.center);
    std::ranges::copy(collider.normal, made.normal);
    made.radius = collider.radius;
    std::ranges::copy(collider.half, made.halfExtents);
    made.rotation[3] = 1;
    return made;
}

mvfxVelocity velocityOf(const vfx::Emitter& emitter, mvfxVelocity made) noexcept {
    constexpr std::array<mvfxDirectionMode, 3> kModes = {
        mvfx_directionCone, mvfx_directionShapeNormal, mvfx_directionFromCenter};
    made.mode = kModes.at(static_cast<std::size_t>(emitter.heading));
    std::ranges::copy(emitter.way, made.direction);
    made.coneAngle = std::min(emitter.spread, std::numbers::pi_v<float>);
    made.speed = sourceOf(emitter.speed);
    return made;
}

/// A color's light times its brightness, and its opacity as it is.
std::array<float, 4> brightened(std::uint32_t color, float brightness) noexcept {
    std::array<float, 4> made = base::colorAndAlphaOf(color);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        made.at(channel) *= brightness;
    }
    return made;
}

/// How it shows: its size, color, angle, and flipbook.
void showOf(const vfx::Emitter& emitter, Held& held, mvfxEmitterDef& made) {
    const mvfxScalarSource kSize = sourceOf(emitter.size);
    made.size.kind = kSize.kind;
    made.size.parameter = kSize.parameter;
    std::ranges::fill(made.size.min, kSize.range.min);
    std::ranges::fill(made.size.max, kSize.range.max);
    made.size.uniform = true;
    if (!emitter.sizeOverLife.empty()) {
        std::vector<mvfxCurveKey>& keys = held.keys.emplace_back();
        for (const vfx::Key& kKey : emitter.sizeOverLife) {
            keys.push_back({.time = kKey.time,
                            .value = kKey.value,
                            .inTangent = 0,
                            .outTangent = 0,
                            .interpolation = mvfx_interpolationLinear});
        }
        made.overLife.size.enable = true;
        made.overLife.size.size[0] = {.value = 1,
                                      .curve = {.keys = keys.data(),
                                                .keyCount = static_cast<std::int32_t>(keys.size()),
                                                .tangents = mvfx_tangentsGiven}};
    }
    const std::array<float, 4> kColor = brightened(emitter.color, emitter.brightness);
    made.color.kind = mvfx_sourceRange;
    std::ranges::copy(kColor, made.color.min);
    std::ranges::copy(kColor, made.color.max);
    if (!emitter.colorOverLife.empty()) {
        std::vector<mvfxColorKey>& colors = held.colors.emplace_back();
        std::vector<mvfxAlphaKey>& alphas = held.alphas.emplace_back();
        for (const vfx::ColorKey& kKey : emitter.colorOverLife) {
            const std::array<float, 4> kAt = brightened(kKey.color, kKey.brightness);
            colors.push_back({.time = kKey.time, .red = kAt[0], .green = kAt[1], .blue = kAt[2]});
            alphas.push_back({.time = kKey.time, .alpha = kAt[3]});
        }
        made.overLife.color.enable = true;
        made.overLife.color.gradient = {.colorKeys = colors.data(),
                                        .colorKeyCount = static_cast<std::int32_t>(colors.size()),
                                        .alphaKeys = alphas.data(),
                                        .alphaKeyCount = static_cast<std::int32_t>(alphas.size())};
    }
    made.angle = sourceOf(emitter.angle);
    made.spin = sourceOf(emitter.turn);
    const std::uint32_t kCells = emitter.columns * emitter.rows;
    if (kCells > 1) {
        const auto kFrames = static_cast<std::int32_t>(std::min<std::uint32_t>(kCells, MVFX_MAX_FRAMES));
        if (emitter.cycles == 0) {
            // Each keeps one of them, so no two need look alike.
            made.frame = {.mode = mvfx_frameRandom, .first = 0, .last = kFrames - 1};
            return;
        }
        made.frame = {.mode = mvfx_frameFixed, .first = 0, .last = 0};
        made.overLife.frame = {.animation = mvfx_frameOverLife,
                               .frameCount = kFrames,
                               .cycles = emitter.cycles,
                               .frameRate = 0,
                               // Held at its last cell where it runs through once.
                               .loop = emitter.cycles > 1};
    }
}

mvfxEmitterDef emitterOf(const vfx::Emitter& emitter, bool sorted, Held& held) {
    mvfxEmitterDef made = mvfxDefaultEmitterDef();
    made.capacity = static_cast<std::int32_t>(emitter.capacity);
    made.rate = emitter.rate;
    made.ratePerDistance = emitter.ratePerMeter;
    if (emitter.rateParameter.has_value()) {
        made.rateParameter = static_cast<std::int32_t>(*emitter.rateParameter);
    }
    std::vector<mvfxBurst>& bursts = held.bursts.emplace_back();
    for (const vfx::Burst& kBurst : emitter.bursts) {
        bursts.push_back({.time = kBurst.time,
                          .minCount = static_cast<std::int32_t>(kBurst.minimum),
                          .maxCount = static_cast<std::int32_t>(kBurst.maximum),
                          .cycles = static_cast<std::int32_t>(kBurst.cycles),
                          .interval = kBurst.interval,
                          .probability = 1});
    }
    made.bursts = bursts.data();
    made.burstCount = static_cast<std::int32_t>(bursts.size());
    made.startDelay = emitter.delay;
    made.duration = emitter.duration;
    made.loops = static_cast<std::int32_t>(emitter.loops);
    made.space = spaceOf(!emitter.attached);
    // One that moves with the effect has no velocity of its to take.
    made.inheritVelocity = emitter.attached ? 0 : emitter.inherit;
    made.lifetime = sourceOf(emitter.lifetime);
    made.lifetime.range.min = std::max(made.lifetime.range.min, kTick);
    made.lifetime.range.max = std::max(made.lifetime.range.max, kTick);
    made.shape = shapeOf(emitter.shape, made.shape);
    made.velocity = velocityOf(emitter, made.velocity);
    std::ranges::copy(emitter.gravity, made.motion.gravity);
    made.motion.gravitySpace = mvfx_spaceWorld;
    made.motion.drag = emitter.drag;
    std::vector<mvfxForce>& forces = held.forces.emplace_back();
    std::ranges::transform(emitter.forces, std::back_inserter(forces), forceOf);
    made.forces = forces.data();
    made.forceCount = static_cast<std::int32_t>(forces.size());
    if (emitter.collision.has_value()) {
        const vfx::Collision& kCollision = *emitter.collision;
        std::vector<mvfxCollider>& colliders = held.colliders.emplace_back();
        std::ranges::transform(kCollision.colliders, std::back_inserter(colliders), colliderOf);
        made.collision.enable = true;
        made.collision.restitution = kCollision.bounce;
        made.collision.friction = kCollision.friction;
        made.collision.lifeLoss = kCollision.lifeLoss;
        made.collision.radius = kCollision.radius;
        made.colliders = colliders.data();
        made.colliderCount = static_cast<std::int32_t>(colliders.size());
    }
    if (emitter.from.has_value()) {
        const vfx::From& kFrom = *emitter.from;
        constexpr std::array<mvfxEventKind, 3> kEvents = {mvfx_eventBirth, mvfx_eventDeath, mvfx_eventCollision};
        made.eventSpawn = {.enable = true,
                           .source = static_cast<std::int32_t>(kFrom.emitter),
                           .kind = kEvents.at(static_cast<std::size_t>(kFrom.event)),
                           .minCount = static_cast<std::int32_t>(kFrom.minimum),
                           .maxCount = static_cast<std::int32_t>(kFrom.maximum),
                           .inheritVelocity = kFrom.inherit,
                           .inheritColor = kFrom.color,
                           .inheritSize = false,
                           .capacity = made.capacity};
    }
    showOf(emitter, held, made);
    made.sortMode = sorted ? mvfx_sortBackToFront : mvfx_sortNone;
    made.sortMeasure = mvfx_sortByDepth;
    return made;
}

} // namespace

mvfxResult createEffect(
    mvfxContext* context, const vfx::Vfx& effect, bool sorted, mvfxEffectId& made, mvfxEffectRefusal& refusal) {
    Held held;
    std::vector<mvfxEmitterDef> emitters;
    for (const vfx::Emitter& kEmitter : effect.emitters) {
        emitters.push_back(emitterOf(kEmitter, sorted, held));
    }
    // An emitter tells what others are born of.
    for (const vfx::Emitter& kEmitter : effect.emitters) {
        if (kEmitter.from.has_value()) {
            mvfxEmitterDef& source = emitters[kEmitter.from->emitter];
            constexpr std::array<mvfxEventMask, 3> kMasks = {
                mvfx_eventMaskBirth, mvfx_eventMaskDeath, mvfx_eventMaskCollision};
            source.events |= kMasks.at(static_cast<std::size_t>(kEmitter.from->event));
            source.eventCapacity = std::min(source.capacity, MVFX_MAX_EVENTS);
        }
    }
    std::vector<float> parameters;
    for (const vfx::Parameter& kParameter : effect.parameters) {
        parameters.insert(parameters.end(), {kParameter.value, 0, 0, 0});
    }
    mvfxEffectDef def = mvfxDefaultEffectDef();
    def.emitters = emitters.data();
    def.emitterCount = static_cast<std::int32_t>(emitters.size());
    def.parameters = parameters.data();
    def.parameterCount = static_cast<std::int32_t>(effect.parameters.size());
    return mvfxCreateEffect(context, &def, &made, &refusal);
}

} // namespace rawframe::particles
