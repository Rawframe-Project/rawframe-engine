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

/// The keys what wear leaves is told by, beside a document's own.
constexpr int kWearKeys = 16;

/// The opacity its document gives a particle over its life at `time`, straight
/// between its keys, times what wear leaves of it.
float opacityAt(const vfx::Emitter& emitter, float time) noexcept {
    const std::vector<vfx::ColorKey>& kKeys = emitter.colorOverLife;
    const auto kAlpha = [](const vfx::ColorKey& key) {
        return base::colorAndAlphaOf(key.color)[3];
    };
    float made = 1;
    if (!kKeys.empty()) {
        const auto kNext = std::ranges::upper_bound(kKeys, time, {}, &vfx::ColorKey::time);
        if (kNext == kKeys.begin() || kNext == kKeys.end()) {
            made = kAlpha(kNext == kKeys.begin() ? kKeys.front() : kKeys.back());
        } else {
            const vfx::ColorKey& kLast = *std::prev(kNext);
            made = std::lerp(kAlpha(kLast), kAlpha(*kNext), (time - kLast.time) / (kNext->time - kLast.time));
        }
    }
    return made * wornTo(emitter.wear->at(time));
}

/// Straight from key to key; without keys, no curve.
mvfxCurve curveOf(std::span<const vfx::Key> keys, Held& held) {
    std::vector<mvfxCurveKey>& made = held.keys.emplace_back();
    for (const vfx::Key& kKey : keys) {
        made.push_back({.time = kKey.time,
                        .value = kKey.value,
                        .inTangent = 0,
                        .outTangent = 0,
                        .interpolation = mvfx_interpolationLinear});
    }
    return {.keys = made.data(), .keyCount = static_cast<std::int32_t>(made.size()), .tangents = mvfx_tangentsGiven};
}

/// How it shows: its size, color, angle, and flipbook.
void showOf(const vfx::Emitter& emitter, bool apart, Held& held, mvfxEmitterDef& made) {
    const mvfxScalarSource kSize = sourceOf(emitter.size);
    made.size.kind = kSize.kind;
    made.size.parameter = kSize.parameter;
    std::ranges::fill(made.size.min, kSize.range.min);
    std::ranges::fill(made.size.max, kSize.range.max);
    made.size.uniform = true;
    if (!emitter.sizeOverLife.empty()) {
        made.overLife.size.enable = true;
        made.overLife.size.size[0] = {.value = 1, .curve = curveOf(emitter.sizeOverLife, held)};
    }
    const std::array<float, 4> kColor = brightened(emitter.color, emitter.brightness);
    made.color.kind = mvfx_sourceRange;
    if (emitter.brightnessParameter.has_value()) {
        made.color.kind = mvfx_sourceParameter;
        made.color.parameter = static_cast<std::int32_t>(*emitter.brightnessParameter);
    }
    std::ranges::copy(kColor, made.color.min);
    std::ranges::copy(kColor, made.color.max);
    const bool kWorn = emitter.wear.has_value() && !apart;
    if (!emitter.colorOverLife.empty() || kWorn) {
        std::vector<mvfxColorKey>& colors = held.colors.emplace_back();
        std::vector<mvfxAlphaKey>& alphas = held.alphas.emplace_back();
        for (const vfx::ColorKey& kKey : emitter.colorOverLife) {
            const std::array<float, 4> kAt = brightened(kKey.color, kKey.brightness);
            colors.push_back({.time = kKey.time, .red = kAt[0], .green = kAt[1], .blue = kAt[2]});
            alphas.push_back({.time = kKey.time, .alpha = kAt[3]});
        }
        // A body is shaded by what its particles hide, so what the air has
        // eaten of them is in their opacity; the shader, which eats it where
        // the noise is thin, takes this mean out again.
        if (kWorn) {
            if (colors.empty()) {
                colors.push_back({.time = 0, .red = 1, .green = 1, .blue = 1});
            }
            // Closer together where it is worn, from where that begins.
            alphas.push_back({.time = 0, .alpha = 0});
            for (int at = 0; at <= kWearKeys; ++at) {
                alphas.push_back(
                    {.time = std::lerp(emitter.wear->after, 1.0F, static_cast<float>(at) / kWearKeys), .alpha = 0});
            }
            std::ranges::sort(alphas, {}, &mvfxAlphaKey::time);
            const auto kSame = std::ranges::unique(alphas, {}, &mvfxAlphaKey::time);
            alphas.erase(kSame.begin(), kSame.end());
            for (mvfxAlphaKey& key : alphas) {
                key.alpha = opacityAt(emitter, key.time);
            }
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

/// How much of the light at its middle a lit particle's shape hides, of what
/// its alpha would: the rest is its texture's soft edges and folds.
constexpr float kCovers = 0.6F;

/// A cover's cells a side, and its slices along the light.
struct CoverSize {
    std::int32_t side = 0;
    std::int32_t slices = 0;
};

/// The sizes of an effect's covers: smaller for one of few particles, whose
/// cells would cost far more than they do, and for one of so many that all of
/// them drawn into large ones would take the whole of a view's. The sky's
/// light is even enough for a coarse one. Of the sun's only the shadow on what is
/// behind the body is read, its whole depth and the place it has on the mean,
/// which the fewest slices tell as well as many.
std::array<CoverSize, kCoverCount> coversOf(const vfx::Vfx& effect) noexcept {
    constexpr std::uint64_t kFew = 128;
    constexpr std::uint64_t kMany = 1536;
    std::uint64_t capacity = 0;
    for (const vfx::Emitter& kEmitter : effect.emitters) {
        capacity += kEmitter.capacity;
    }
    const bool kSmall = capacity <= kFew || capacity > kMany;
    std::array<CoverSize, kCoverCount> made{};
    made.at(kSunsCover) = {.side = kSmall ? 32 : 64, .slices = MVFX_MIN_COVER_SLICES};
    made.at(kSkysCover) = kSmall ? CoverSize{.side = 16, .slices = 8} : CoverSize{.side = 32, .slices = 16};
    made.at(kSunsCoarseCover) = {.side = made.at(kSkysCover).side, .slices = MVFX_MIN_COVER_SLICES};
    return made;
}

mvfxEmitterDef emitterOf(const vfx::Emitter& emitter, bool apart, bool sorted, Held& held) {
    mvfxEmitterDef made = mvfxDefaultEmitterDef();
    made.capacity = static_cast<std::int32_t>(emitter.capacity);
    made.rate = emitter.rate;
    made.rateCurve = curveOf(emitter.rateOverLoop, held);
    made.ratePerDistance = emitter.ratePerMeter;
    made.distanceCurve = curveOf(emitter.rateOverStretch, held);
    made.distancePeriod = emitter.stretch;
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
    showOf(emitter, apart, held, made);
    made.sortMode = sorted ? mvfx_sortBackToFront : mvfx_sortNone;
    made.sortMeasure = mvfx_sortByDepth;
    return made;
}

} // namespace

float wornTo(float wear) noexcept {
    return std::pow(std::max(1 - (wear * wear), 0.0F), 1.8F);
}

bool wearsApart(const vfx::Vfx& effect, std::size_t emitter) noexcept {
    return effect.emitters[emitter].wear.has_value() &&
           std::ranges::any_of(effect.emitters, [emitter](const vfx::Emitter& each) {
               return each.from.has_value() && each.from->color && each.from->emitter == emitter;
           });
}

std::int32_t coversParameterOf(const vfx::Vfx& effect) noexcept {
    return static_cast<std::int32_t>(effect.parameters.size());
}

std::uint64_t cellsOf(const vfx::Vfx& effect, const Seen& seen, Shading shading) noexcept {
    if (shading == Shading::None) {
        return 0;
    }
    // What a particle costs beside the cells it is drawn into, and a cell it
    // is drawn into, in cells cleared and summed: as measured.
    constexpr double kAParticle = 350;
    constexpr double kACell = 0.6;
    // And one that only reads the sky's.
    constexpr double kAReader = 100;
    // The cells of a cover's side no body reaches (Maul VFX's border).
    constexpr std::int32_t kFree = 7;
    const std::array<CoverSize, kCoverCount> kSizes = coversOf(effect);
    double cells = 0;
    double each = kAParticle;
    for (const std::int32_t kAt : {shading == Shading::Fine ? kSunsCover : kSunsCoarseCover, kSkysCover}) {
        const auto [side, slices] = kSizes.at(static_cast<std::size_t>(kAt));
        cells += double{1} * side * side * slices;
        each += kACell * (side - kFree) * (side - kFree);
    }
    for (std::size_t at = 0; at < effect.emitters.size(); ++at) {
        const bool kClear = (seen.clear >> at & 1U) != 0;
        const double kEach = kClear ? kAReader : (seen.lit >> at & 1U) != 0 ? each : 0;
        cells += kEach * effect.emitters[at].capacity;
    }
    return static_cast<std::uint64_t>(cells);
}

double reachOf(const vfx::Vfx& effect, const Seen& seen) noexcept {
    const auto kMost = [&effect](const vfx::Drawn& drawn) {
        const double kGiven = drawn.parameter ? std::abs(effect.parameters[*drawn.parameter].value) : 1;
        return std::max(std::abs(drawn.minimum), std::abs(drawn.maximum)) * kGiven;
    };
    // No smaller than this, so one that shows nothing is not far away.
    double reach = 0.01;
    for (std::size_t at = 0; at < effect.emitters.size(); ++at) {
        const vfx::Emitter& kEmitter = effect.emitters[at];
        if ((seen.lit >> at & 1U) == 0) {
            continue;
        }
        const vfx::Shape& kShape = kEmitter.shape;
        const double kBorn = std::hypot(kShape.at[0], kShape.at[1], kShape.at[2]) + kShape.radius + kShape.length +
                             std::hypot(kShape.half[0], kShape.half[1], kShape.half[2]);
        const double kLife = kMost(kEmitter.lifetime);
        const double kDrag = kEmitter.drag;
        const double kGoes = kMost(kEmitter.speed) * (kDrag > 0 ? (1 - std::exp(-kDrag * kLife)) / kDrag : kLife);
        double grows = kEmitter.sizeOverLife.empty() ? 1 : 0;
        for (const vfx::Key& kKey : kEmitter.sizeOverLife) {
            grows = std::max(grows, double{kKey.value});
        }
        reach = std::max(reach, kBorn + kGoes + (kMost(kEmitter.size) * grows / 2));
    }
    return reach;
}

mvfxResult createEffect(
    mvfxContext* context, const vfx::Vfx& effect, const Seen& seen, mvfxEffectId& made, mvfxEffectRefusal& refusal) {
    Held held;
    std::vector<mvfxEmitterDef> emitters;
    for (std::size_t at = 0; at < effect.emitters.size(); ++at) {
        emitters.push_back(emitterOf(effect.emitters[at], wearsApart(effect, at), seen.sorted, held));
    }
    for (std::size_t at = 0; at < emitters.size(); ++at) {
        if ((seen.clear >> at & 1U) != 0) {
            emitters[at].cover = {.covers = 1U << kSkysCover, .opacity = 0};
        } else if ((seen.lit >> at & 1U) != 0) {
            emitters[at].cover = {.covers = (1U << kCoverCount) - 1, .opacity = kCovers};
        }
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
        // A size and a color's light take one for each of their three; a
        // color's opacity is left as it is.
        parameters.insert(parameters.end(), 3, kParameter.value);
        parameters.push_back(1);
    }
    mvfxEffectDef def = mvfxDefaultEffectDef();
    def.emitters = emitters.data();
    def.emitterCount = static_cast<std::int32_t>(emitters.size());
    const std::array<CoverSize, kCoverCount> kSizes = coversOf(effect);
    std::array<mvfxCoverDef, kCoverCount> covers{};
    for (std::size_t at = 0; at < covers.size(); ++at) {
        covers.at(at) = mvfxDefaultCoverDef();
        covers.at(at).directionParameter = coversParameterOf(effect) + static_cast<std::int32_t>(at);
        covers.at(at).size = kSizes.at(at).side;
        covers.at(at).slices = kSizes.at(at).slices;
    }
    if (seen.lit != 0) {
        parameters.insert(parameters.end(), covers.size() * 4, 0.0F);
        def.covers = covers.data();
        def.coverCount = static_cast<std::int32_t>(covers.size());
    }
    def.parameters = parameters.data();
    def.parameterCount = static_cast<std::int32_t>(parameters.size() / 4);
    return mvfxCreateEffect(context, &def, &made, &refusal);
}

} // namespace rawframe::particles
