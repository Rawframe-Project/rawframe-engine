#include "rawframe/render_scene/scene.h"

#include "bounded.h"
#include "camera.h"
#include "cascades.h"
#include "decals.h"
#include "gizmo.h"
#include "lights.h"
#include "lines.h"
#include "mirror.h"
#include "pieces.h"
#include "probes.h"
#include "rawframe/base/steps.h"
#include "rawframe/material/material.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/errors.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/layer.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/layouts.h"
#include "scene_state.h"
#include "skinning.h"
#include "skyline.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <numbers>
#include <optional>
#include <span>
#include <tuple>

namespace rawframe::render_scene {

using particles::Beam;
using particles::ParticleEmitter;
using particles::Trail;

namespace {

/// Whether the sun has any light.
bool shines(const SceneLights& lights) noexcept {
    return std::ranges::any_of(lights.sun, [](float channel) {
        return channel > 0;
    });
}

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, RenderSceneError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kRenderSceneDomain, code(error), why).error()};
}

/// How large a sphere is from an eye `away` from its middle, near or in it no
/// larger than at the near plane: nought where any of it is no number.
float sizeAt(float away, float radius, float near) noexcept {
    const float kSize = radius / std::max(near, away - radius);
    return std::isfinite(kSize) ? kSize : 0;
}

/// A clear sky's color, sRGB: the sky's default.
constexpr std::uint32_t kClearSky = 0x8FB8EBFF;
/// The default ground's albedo, sRGB: a fifth, near the Earth's land's.
constexpr std::uint32_t kGround = 0x7C7C7CFF;
/// The angle the Sun's disc spans seen from the Earth, in radians, the
/// default sun's; and the most a sun's may, twenty degrees.
constexpr float kSunAngle = 0.0093F;
constexpr float kMostSunAngle = 0.35F;
/// How bright the sun's disc is on the average beside its middle, dimming to
/// its edge as 0.4 + 0.6 cos (sky.slang); and the most its middle is times as
/// bright, in candela per square meter, as its light is in lux: a disc of a
/// thousandth the sun's width.
constexpr float kLimb = 0.8F;
constexpr float kMostDisc = 1.9e10F;

/// Where the identities a ground's chunks take begin: far from those the
/// engine's meshes have, and stepped past any a game gives.
constexpr std::uint64_t kFirstChunk = 0xC400'0000'0000'0000;
/// Where the identities of the grounds' textures begin, apart from any a
/// game gives.
constexpr std::uint64_t kFirstGroundTexture = 0xC401'0000'0000'0000;

} // namespace

bool wellFormed(const ModelInstance& instance) noexcept {
    const Model& kModel = instance.model;
    return std::isfinite(kModel.scaleX) && std::isfinite(kModel.scaleY) && std::isfinite(kModel.scaleZ) &&
           std::ranges::all_of(instance.position,
                               [](double value) {
                                   return std::isfinite(value);
                               }) &&
           std::ranges::all_of(instance.rotation, [](float value) {
               return std::isfinite(value);
           });
}

void Scene::State::postProcessesOf(const SceneCamera& camera) {
    frame.postProcesses.clear();
    frame.postProcessesLeftOut = 0;
    for (const PostProcess& kAsked : camera.postProcesses) {
        // Material nought, or a weight of nought or less, runs nothing.
        if (std::isfinite(kAsked.weight) && (kAsked.material == 0 || kAsked.weight <= 0)) {
            continue;
        }
        const auto kMaterial =
            std::ranges::find(settings.postProcesses, kAsked.material, &ScenePostProcessMaterial::id);
        if (!std::isfinite(kAsked.weight) || kMaterial == settings.postProcesses.end()) {
            ++frame.postProcessesLeftOut;
            continue;
        }
        if (frame.postProcesses.size() == settings.limits.maximumPostProcesses) {
            ++frame.postProcessesLeftOut;
            continue;
        }
        frame.postProcesses.push_back(ScenePostProcess{.insertion = kMaterial->insertion,
                                                       .blob = kMaterial->blob,
                                                       .texture = kMaterial->texture,
                                                       .weight = std::min(kAsked.weight, 1.0F)});
    }
}

void Scene::State::lights() {
    const Sun kSun = sunNow.value_or(Sun{.directionX = -0.3F,
                                         .directionY = -1.0F,
                                         .directionZ = -0.4F,
                                         .illuminance = 100000,
                                         .color = 0xFFFFFFFF,
                                         .angle = kSunAngle});
    // A clear day's sky: its light, and its blue.
    const Sky kSky = skyNow.value_or(Sky{.luminance = 5000, .color = kClearSky, .ground = kGround});
    const Vector kToSun = normalized({-kSun.directionX, -kSun.directionY, -kSun.directionZ});
    const Vector kSunColor = colorOf(kSun.color);
    const Vector kSkyColor = colorOf(kSky.color);
    // Named above the air, it comes to the ground as the air and the ground let it.
    const float kAboveAir = std::isfinite(kSun.above) ? std::clamp(kSun.above, 0.0F, 1e6F) : 0.0F;
    const Vector kArrives = kAboveAir > 0 ? sunArriving(0, kToSun) : Vector{1, 1, 1};
    const float kNamed = kAboveAir > 0 ? kAboveAir : kSun.illuminance;
    const float kIlluminance = std::isfinite(kNamed) ? std::max(kNamed, 0.0F) : 0.0F;
    const float kLuminance = std::isfinite(kSky.luminance) ? std::max(kSky.luminance, 0.0F) : 0.0F;
    frame.lights = SceneLights{
        .toSun = kToSun,
        .sun = {kSunColor[0] * kIlluminance * kArrives[0],
                kSunColor[1] * kIlluminance * kArrives[1],
                kSunColor[2] * kIlluminance * kArrives[2]},
        .sky = {kSkyColor[0] * kLuminance, kSkyColor[1] * kLuminance, kSkyColor[2] * kLuminance},
        .sunWidth = 2 * std::tan(std::clamp(std::isfinite(kSun.angle) ? kSun.angle : 0.0F, 0.0F, kMostSunAngle) / 2),
        .sunAbove = {kSunColor[0] * kAboveAir, kSunColor[1] * kAboveAir, kSunColor[2] * kAboveAir},
        .environment = kSky.environment,
        .graded = gradedSky};
    // The ground, level and unshadowed: what reaches it, the sun's at
    // its height and the whole upper sky's (π times its luminance),
    // given back evenly by its albedo.
    const Vector kAlbedo = colorOf(kSky.ground);
    const float kSunOnGround = std::max(kToSun[1], 0.0F) / std::numbers::pi_v<float>;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        frame.lights.ground[channel] =
            kAlbedo[channel] * ((frame.lights.sun[channel] * kSunOnGround) + frame.lights.sky[channel]);
    }
    // A light is finite and not below nought, or none.
    const auto kSound = [](float value) {
        return std::isfinite(value) ? std::max(value, 0.0F) : 0.0F;
    };
    if (skyLightNow.has_value()) {
        frame.lights.skyShare = kSound(skyLightNow->share);
        const float kGiven = kSound(skyLightNow->luminance);
        const Vector kAbove = colorOf(skyLightNow->above);
        const Vector kBelow = colorOf(skyLightNow->below);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            frame.lights.above[channel] = kAbove[channel] * kGiven;
            frame.lights.below[channel] = kBelow[channel] * kGiven;
        }
    }
    if (skyChangeNow.has_value() && skyChangeNow->environment != 0) {
        frame.lights.nextEnvironment = skyChangeNow->environment;
        frame.lights.nextShare = std::min(kSound(skyChangeNow->share), 1.0F);
    }
    if (sunDiscNow.has_value()) {
        const float kSpread = kSound(sunDiscNow->spread);
        // The disc's middle, whose light over all the disc is the sun's: that
        // over the disc's solid angle, and over the four fifths of the middle
        // that a disc dimming to its edge has on the average. One as wide as
        // nothing is not seen.
        const float kHalf = frame.lights.sunWidth / 2;
        const float kDisc = std::numbers::pi_v<float> * kHalf * kHalf * kLimb;
        const float kShare = kDisc > 0 ? std::min(kSound(sunDiscNow->share) / kDisc, kMostDisc) : 0;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            frame.lights.disc[channel] = frame.lights.sun[channel] * kShare;
            // A glow no wider than nought is none. It comes through the air as the sun does.
            frame.lights.halo[channel] =
                kSpread > 0 ? kSunColor[channel] * kArrives[channel] * kSound(sunDiscNow->halo) : 0;
        }
        frame.lights.haloSpread = kSpread;
    }
}

const SceneFrame& Scene::State::queue(const SceneCamera& camera, const HeadsEyes& eyes) {
    frame.eye = camera.eye;
    frame.headset = camera.head.has_value();
    frame.air = airOf(fogNow, camera.eye[1]);
    // The frame queued last is the one before this, unless it was not drawn:
    // the picture kept is then still the one's before it.
    // Its jitter is then this one's too, so the pictures kept go through all
    // of them.
    unmetered = undrawn ? unmetered + latest.elapsed : 0;
    if (undrawn) {
        --frames;
    } else {
        std::swap(before, latest);
    }
    undrawn = false;
    latest.placed.clear();
    latest.elapsed = camera.elapsed;
    frame.time = {seconds, before.seconds.value_or(seconds)};
    // One that stands is nothing to measure the next from.
    latest.seconds = running;
    frame.wind = {blowing, before.wind.value_or(blowing)};
    latest.wind = blowing;
    // A mirror has the view's: the same air moves what both show.
    if (!behind.has_value()) {
        frame.movedLeftOut = 0;
        frame.moved[0] = packedAir(blowing.moved, camera.eye, frame.movedLeftOut);
        frame.moved[1] = before.wind.has_value() ? before.moved : frame.moved[0];
        latest.moved = frame.moved[0];
    }
    frame.stars = starsOf(starsNow);
    frame.draws.clear();
    frame.named.clear();
    frame.palette.clear();
    figures.clear();
    frame.skinned = 0;
    frame.paletteOverLimit = 0;
    frame.drawn = 0;
    frame.placed = 0;
    frame.tracked = 0;
    frame.culled = 0;
    frame.chunks = 0;
    frame.chunksCulled = 0;
    frame.grounds.clear();
    frame.groundsAskew = 0;
    frame.covers.clear();
    frame.unknownCovers = 0;
    frame.coversOverLimit = 0;
    frame.clearedOverLimit = 0;
    frame.stands.clear();
    frame.unknownStands = 0;
    frame.standsOverLimit = 0;
    frame.hidden = modelsWithoutMesh;
    frame.malformed = 0;
    frame.unknownCasting.reset();
    frame.unknownMeshes = 0;
    frame.unknownMaterials = 0;
    frame.overLimit = 0;
    frame.shadows.count = 0;
    frame.shadows.filter = settings.shadows.filter;
    frame.shadows.casters.clear();
    frame.shadows.overLimit = 0;
    frame.lights3d.clear();
    frame.lightsCulled = 0;
    frame.lightsOverLimit = 0;
    frame.clusterOverflow = 0;
    lights();
    frame.clouds = cloudsOf(cloudsNow, camera.eye, cloudsDrift, frame.lights);
    lightUnder(frame.lights, frame.clouds);
    candidates.clear();
    sunCandidates.clear();
    frame.shadows.beside.clear();
    glass.clear();
    const bool kLightShadows =
        settings.lightShadows.side > 0 && std::ranges::any_of(punctual, [](const LightInstance& light) {
            return light.light.shadows && light.light.lumens > 0;
        });
    covers.into(materials, settings.limits, frame);
    stands.into(materials, settings.limits, frame);
    if (!behind.has_value()) {
        namePlants();
    }
    // What the particles ask is there by now, and nothing below asks them or
    // changes it: the light, the wind and the materials.
    const bool kBeside = beside != nullptr && beside->any() && eyes.first == nullptr;
    if (kBeside) {
        beside->beside([this, &camera, &eyes] {
            playParticles(camera, eyes);
        });
    }
    // A mirror has the view's.
    if (!behind.has_value()) {
        order.clear();
        for (const ModelInstance& instance : extracted) {
            order.push_back(&instance);
        }
        std::ranges::sort(order, [](const ModelInstance* left, const ModelInstance* right) {
            return std::tuple{left->model.mesh, left->entity, left->component} <
                   std::tuple{right->model.mesh, right->entity, right->component};
        });
    }
    // A camera that sees nothing culls everything.
    const bool kSees = seesOf(camera);
    const auto [kRight, kUp, kForward] = kSees ? axesOf(camera) : axesOf(0, 0);
    const float kHalf = kSees ? camera.fovY / 2 : 0.5F;
    const float kAspect = kSees ? camera.aspect : 1.0F;
    const float kNear = kSees ? camera.near : 0.1F;
    const CameraMatrices kMatrices = matricesOf(SceneCamera{.yaw = kSees ? camera.yaw : 0,
                                                            .pitch = kSees ? camera.pitch : 0,
                                                            .fovY = kHalf * 2,
                                                            .near = kNear,
                                                            .aspect = kAspect,
                                                            .orientation = kSees ? camera.orientation : std::nullopt});
    frame.view = kMatrices.view;
    frame.projection = behind.has_value()
                           ? clippedAt(kMatrices.projection, kMatrices.view, behind->normal, behind->offset)
                           : kMatrices.projection;
    frame.exposure = std::isfinite(camera.exposure) ? camera.exposure : 15.0F;
    frame.elapsed = std::isfinite(camera.elapsed) ? std::clamp(camera.elapsed, 0.0F, 0.25F) : 0.0F;
    frame.metering = meteringOf(camera, unmetered);
    frame.grading = gradingOf(camera.grading);
    postProcessesOf(camera);
    frame.occlusion = occlusionOf(camera.occlusion);
    frame.bloom = bloomOf(camera.bloom);
    frame.localExposure = localExposureOf(camera.localExposure);
    frame.reflections = reflectionsOf(camera.reflections);
    frame.motionBlur = motionBlurOf(camera.motionBlur);
    frame.depthOfField = depthOfFieldOf(camera.depthOfField);
    frame.contactShadows = contactShadowsOf(camera.contactShadows);
    frame.tonemapper = camera.tonemapper <= static_cast<std::uint32_t>(Tonemapper::Aces)
                           ? static_cast<Tonemapper>(camera.tonemapper)
                           : Tonemapper::Agx;
    frame.forward = kForward;
    const ShadowSettings kAsked = shadowsOf(sunShadowsNow, settings.shadows);
    const bool kShadows =
        kSees && kAsked.cascades > 0 && kAsked.side > 0 && kAsked.distance > kNear && shines(frame.lights);
    if (kShadows) {
        const float kTo = behind.value_or(Behind{}).ahead;
        fitCascades(
            kAsked, frame.lights.toSun, camera, {kRight, kUp, kForward}, kHalf, kAspect, kNear, kTo, frame.shadows);
    }
    // The view's side planes in the eye's axes, their normals outward: past one by
    // more than its radius is out of view. A mirror's is a part of its picture.
    const float kTall = std::tan(kHalf);
    // Half a line of the picture, a meter ahead: how far a level may be off
    // there. Of two surfaces, one seen past the edge of the other, each may be.
    const float kHalfLine = kTall / std::max(camera.lines, 1.0F);
    frame.halfLine = kHalfLine;
    const std::array<float, 4> kWindow = behind.has_value() ? behind->window : std::array<float, 4>{-1, -1, 1, 1};
    const float kLeft = std::atan(-kWindow[0] * kTall * kAspect);
    const float kDown = std::atan(-kWindow[1] * kTall);
    const float kRightward = std::atan(kWindow[2] * kTall * kAspect);
    const float kHigh = std::atan(kWindow[3] * kTall);
    const std::array<Vector, 4> kPlanes = {{{0, std::cos(kHigh), std::sin(kHigh)},
                                            {0, -std::cos(kDown), std::sin(kDown)},
                                            {std::cos(kRightward), 0, std::sin(kRightward)},
                                            {-std::cos(kLeft), 0, std::sin(kLeft)}}};
    bool full = false;
    // The mesh and the material looked for last.
    auto lastMesh = meshes.end();
    auto lastMaterial = materials.end();
    Skyline skyline{frame.skyline, camera.eye, behind.has_value() ? std::span<const ProbeInstance>{} : probes};
    for (const ModelInstance* instance : order) {
        const Model& kModel = instance->model;
        // A view to come wants what casts into it, though it is not in it.
        const float kCastsFrom = kShadows && instance->casts != Casts::Nothing ? kAsked.distance : 0;
        // A mirror shows what is before it, not itself.
        if (behind.has_value() && (behind->surface == instance->entity ||
                                   (behind->withoutLayer != 0 && behind->withoutLayer == instance->layer))) {
            continue;
        }
        if (!wellFormed(*instance)) {
            ++frame.malformed;
            continue;
        }
        if (!instance->casts.has_value()) {
            ++frame.malformed;
            if (!frame.unknownCasting.has_value()) {
                frame.unknownCasting.emplace(instance->entity, kModel.mesh);
            }
            continue;
        }
        if (instance->casts == Casts::Hidden || (kModel.color & 0xFFU) == 0 || kModel.scaleX == 0 ||
            kModel.scaleY == 0 || kModel.scaleZ == 0) {
            ++frame.hidden;
            // It may be shown the next moment: named after all that is drawn.
            if (const auto kHidden = meshes.find(kModel.mesh); !behind.has_value() && kHidden != meshes.end()) {
                nameHidden(kHidden->second, *instance, camera.eye, kAspect, kNear, kCastsFrom);
            }
            continue;
        }
        // The order is by mesh, so it is mostly the one before's.
        if (lastMesh == meshes.end() || lastMesh->first != kModel.mesh) {
            lastMesh = meshes.find(kModel.mesh);
        }
        const auto kMesh = lastMesh;
        if (kMesh == meshes.end()) {
            ++frame.unknownMeshes;
            continue;
        }
        // Relative to the eye in doubles, then floats: far from the
        // origin, a float would lose the model's place before it is small.
        const Vector kPlace = {static_cast<float>(instance->position[0] - camera.eye[0]),
                               static_cast<float>(instance->position[1] - camera.eye[1]),
                               static_cast<float>(instance->position[2] - camera.eye[2])};
        const bool kTurned = std::ranges::any_of(instance->rotation, [](float value) {
            return value != 0;
        });
        const std::array<Vector, 3> kTurn = turnOf(kTurned ? instance->rotation : std::array<float, 4>{0, 0, 0, 1});
        const Vector kScale = {kModel.scaleX, kModel.scaleY, kModel.scaleZ};
        const Bounded& kBounds = kMesh->second;
        if (kBounds.ground.has_value()) {
            // Turned by nothing, or by the unit quaternion either way.
            const bool kLevel =
                !kTurned || (instance->rotation[0] == 0 && instance->rotation[1] == 0 && instance->rotation[2] == 0);
            if (kLevel && kScale == Vector{1, 1, 1}) {
                SceneGround& shown = frame.grounds.emplace_back(*kBounds.ground);
                shown.entity = instance->entity;
                shown.position = {instance->position[0], instance->position[1], instance->position[2]};
                shown.casts = instance->casts != Casts::Nothing;
                // Nothing grows on a ground that is drawn nowhere.
                if (instance->casts == Casts::Unseen) {
                    shown.weights = {};
                }
            } else {
                ++frame.groundsAskew;
            }
        }
        const float kLargest = std::max({std::abs(kScale[0]), std::abs(kScale[1]), std::abs(kScale[2])});
        // Where a point of the mesh's space is, relative to the eye.
        const auto kPlaced = [&](const Vector& point) {
            Vector at = kPlace;
            for (std::size_t column = 0; column < 3; ++column) {
                for (std::size_t row = 0; row < 3; ++row) {
                    at[row] += kTurn[column][row] * kScale[column] * point[column];
                }
            }
            return at;
        };
        // Whether a sphere lies wholly before the near plane, beside the view,
        // or behind the glass of a mirror.
        const auto kOutside = [&](const Vector& center, float radius) {
            const Vector kSeen = {(kRight[0] * center[0]) + (kRight[1] * center[1]) + (kRight[2] * center[2]),
                                  (kUp[0] * center[0]) + (kUp[1] * center[1]) + (kUp[2] * center[2]),
                                  -((kForward[0] * center[0]) + (kForward[1] * center[1]) + (kForward[2] * center[2]))};
            return kSeen[2] - radius > -kNear ||
                   (behind.has_value() && (behind->normal[0] * center[0]) + (behind->normal[1] * center[1]) +
                                                  (behind->normal[2] * center[2]) + behind->offset <
                                              -radius) ||
                   std::ranges::any_of(kPlanes, [&](const Vector& plane) {
                       return (plane[0] * kSeen[0]) + (plane[1] * kSeen[1]) + (plane[2] * kSeen[2]) > radius;
                   });
        };
        // Whether a mirror leaves such a sphere out: farther than it shows, from
        // the eye or for a pane from the pane, or too small.
        const auto kLeftOut = [&](const Vector& center, float radius) {
            const float kAway = std::sqrt((center[0] * center[0]) + (center[1] * center[1]) + (center[2] * center[2]));
            const float kFrom = behind->pane ? (behind->normal[0] * center[0]) + (behind->normal[1] * center[1]) +
                                                   (behind->normal[2] * center[2]) + behind->offset
                                             : kAway;
            return (behind->reach > 0 && kFrom - radius > behind->reach) || radius < behind->smallest * kTall * kAway;
        };
        // Nothing of a mirror's is named, and one without shadows of its own needs
        // no more of what it does not show.
        if (behind.has_value() && frame.shadows.count == 0 && kBounds.chunks.empty() && instance->joints == 0) {
            const Vector kCenter = kPlaced(kBounds.center);
            const float kRadius = reachOf(kBounds, false, kLargest);
            if (!kSees || kOutside(kCenter, kRadius) || kLeftOut(kCenter, kRadius)) {
                ++frame.culled;
                continue;
            }
        }
        SceneDraw draw{
            .mesh = kModel.mesh, .castsNothing = instance->casts == Casts::Nothing, .entity = instance->entity};
        for (std::size_t column = 0; column < 3; ++column) {
            for (std::size_t row = 0; row < 3; ++row) {
                draw.model[(column * 4) + row] = kTurn[column][row] * kScale[column];
            }
        }
        draw.model[12] = kPlace[0];
        draw.model[13] = kPlace[1];
        draw.model[14] = kPlace[2];
        draw.model[15] = 1;
        // Where it was: the frame before's turn and place, relative to
        // this frame's eye.
        draw.previous = draw.model;
        const Placements::Placement* kWas = before.placed.find(instance->entity, instance->component);
        if (kWas != nullptr) {
            for (std::size_t column = 0; column < 3; ++column) {
                for (std::size_t row = 0; row < 3; ++row) {
                    draw.previous[(column * 4) + row] = kWas->turned[(column * 3) + row];
                }
                draw.previous[12 + column] = static_cast<float>(kWas->position[column] - camera.eye[column]);
            }
        }
        const Vector kColor = colorOf(kModel.color);
        draw.color = {kColor[0], kColor[1], kColor[2], static_cast<float>(kModel.color & 0xFFU) / 255.0F};
        // A draw for each run of parts of one material: the Model's for
        // all when it names one, else each part's own; runs that
        // come to one material are one draw.
        const auto kPlaceOf = [&](std::uint64_t id) -> std::uint32_t {
            if (id == 0) {
                return 0;
            }
            if (lastMaterial == materials.end() || lastMaterial->first != id) {
                lastMaterial = materials.find(id);
            }
            if (lastMaterial == materials.end()) {
                ++frame.unknownMaterials;
                return 0;
            }
            return lastMaterial->second;
        };
        // Posed once it is known to be drawn, or to cast.
        if (instance->joints != 0) {
            draw.joints = instance->joints;
            draw.palette = static_cast<std::uint32_t>(figures.size());
            figures.push_back({.model = static_cast<std::size_t>(instance - extracted.data()), .was = kWas});
        }
        seen.clear();
        const std::uint32_t kOwn = kPlaceOf(kModel.material);
        // A draw of each of `runs` into `into`, the next joined to one of the
        // same material, and the pieces that stand for it into `piecesOf`.
        const auto kJoin = [&](std::span<const Run> runs, std::vector<SceneDraw>& into) {
            into.clear();
            piecesOf.clear();
            for (const Run& kRun : runs) {
                const std::uint32_t kAt = kModel.material != 0 ? kOwn : kPlaceOf(kRun.material);
                if (!into.empty() && into.back().material == kAt) {
                    into.back().indexCount += kRun.indexCount;
                    if (!kRun.pieces.empty()) {
                        piecesOf.back() = {piecesOf.back().data(), piecesOf.back().size() + kRun.pieces.size()};
                    }
                    continue;
                }
                piecesOf.push_back(kRun.pieces);
                draw.firstIndex = kRun.firstIndex;
                draw.indexCount = kRun.indexCount;
                draw.material = kAt;
                into.push_back(draw);
            }
        };
        // Whether the material a run is drawn with moves its vertices.
        const auto kIsMoved = [&](const Run& run) {
            const auto kFound = materials.find(kModel.material != 0 ? kModel.material : run.material);
            const auto* const kProgram = kFound != materials.end() ? frame.programs[kFound->second].get() : nullptr;
            return kProgram != nullptr && kProgram->moves;
        };
        bool hidden = instance->casts == Casts::Unseen;
        // Draws `runs` of what lies within a sphere: into the shadows
        // whether seen or not, or `casts` in their place where given, and
        // among what is seen where it is in view. By their pieces where it is
        // `cut`.
        const auto kDraw = [&](std::span<const Run> runs,
                               std::span<const Run> casts,
                               const Vector& center,
                               float radius,
                               const std::array<Vector, 3>& half,
                               bool cut) {
            if (!casts.empty()) {
                // A material no one knows is counted among the runs.
                const std::size_t kUnknown = frame.unknownMaterials;
                kJoin(casts, casting);
                frame.unknownMaterials = kUnknown;
            }
            kJoin(runs, whole);
            std::span<const SceneDraw> casters = casts.empty() ? whole : casting;
            const auto kPiecesOf = [&](std::size_t at) {
                return cut && casts.empty() ? piecesOf[at] : std::span<const mesh::Piece>{};
            };
            // A model near enough casts into the shadows, seen or not: a
            // caster behind the eye still shades what is before it.
            const float kAway = std::sqrt((center[0] * center[0]) + (center[1] * center[1]) + (center[2] * center[2]));
            if (instance->casts == Casts::Nothing) {
                casters = {};
            }
            if (!hidden && !kBounds.ground.has_value()) {
                skyline.stand(center, radius, half, kBounds.fills);
            }
            for (std::size_t at = 0; at < casters.size(); ++at) {
                const SceneDraw& kRun = casters[at];
                if (kLightShadows) {
                    const auto* const kProgram =
                        kRun.material < frame.programs.size() ? frame.programs[kRun.material].get() : nullptr;
                    candidates.push_back({.draw = kRun,
                                          .center = center,
                                          .radius = radius,
                                          .half = half,
                                          .moves = instance->joints != 0 || castsWithTime(kProgram),
                                          .pieces = kPiecesOf(at),
                                          .scale = kLargest,
                                          .shown = kHalfLine});
                }
                if (frame.shadows.count > 0 && kAway - radius <= frame.shadows.distance) {
                    sunCandidates.push_back({.draw = kRun,
                                             .center = center,
                                             .radius = radius,
                                             .half = half,
                                             .pieces = kPiecesOf(at),
                                             .scale = kLargest,
                                             .shown = kHalfLine});
                }
            }
            bool outside = !kSees || hidden || kOutside(center, radius);
            if (behind.has_value()) {
                outside = outside || kLeftOut(center, radius);
            } else {
                const std::pair<NamedFor, float> kWanted =
                    outside ? wantedAt(center, radius, camera.eye, kAspect, kNear, kCastsFrom)
                            : std::pair{NamedFor::View, sizeAt(kAway, radius, kNear)};
                for (const SceneDraw& kRun : whole) {
                    name(kRun.mesh, kRun.material, kWanted.second, kWanted.first);
                }
            }
            if (!outside && frame.shadows.count > 0 && std::ranges::any_of(whole, [this](const SceneDraw& run) {
                    return run.material < translucent.size() && translucent[run.material];
                })) {
                ShadowAsking& box = glass.emplace_back(ShadowAsking{.least = center, .most = center});
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const float kReach = std::abs(half[0][axis]) + std::abs(half[1][axis]) + std::abs(half[2][axis]);
                    box.least[axis] -= kReach;
                    box.most[axis] += kReach;
                }
            }
            for (std::size_t at = 0; at < whole.size() && !outside; ++at) {
                if (!cut || piecesOf[at].empty()) {
                    seen.push_back(whole[at]);
                    continue;
                }
                choosePieces(
                    piecesOf[at],
                    draw.model,
                    kLargest,
                    kOutside,
                    [&](const Vector& middle, float wide) {
                        return shownOff(middle, wide, kHalfLine);
                    },
                    [&](const Range& range) {
                        SceneDraw& piece = seen.emplace_back(whole[at]);
                        piece.firstIndex = range.firstIndex;
                        piece.indexCount = range.indexCount;
                    });
            }
            return !outside;
        };
        std::size_t chunks = 0;
        // What lies wholly under a mirror's surface is not in it, though its
        // sphere may reach over it: another water as level, or a river's bed.
        const auto kUnder = [&] {
            float above = behind->offset;
            const Vector kMiddle = kPlaced({(kBounds.low[0] + kBounds.high[0]) / 2,
                                            (kBounds.low[1] + kBounds.high[1]) / 2,
                                            (kBounds.low[2] + kBounds.high[2]) / 2});
            for (std::size_t axis = 0; axis < 3; ++axis) {
                above += behind->normal[axis] * kMiddle[axis];
                float along = 0;
                for (std::size_t row = 0; row < 3; ++row) {
                    along += kTurn[axis][row] * behind->normal[row];
                }
                above += std::abs(along * kScale[axis]) * (kBounds.high[axis] - kBounds.low[axis]) / 2;
            }
            return above < 1e-3F;
        };
        if (behind.has_value() && kBounds.chunks.empty() && instance->joints == 0 && kUnder()) {
            // The sun may still stand behind it: a wall shades the room its
            // glass hangs in.
            if (frame.shadows.count == 0) {
                ++frame.culled;
                continue;
            }
            hidden = true;
        }
        // The box about a sphere, where no closer one is known.
        const auto kAbout = [](float radius) {
            return std::array<Vector, 3>{{{radius, 0, 0}, {0, radius, 0}, {0, 0, radius}}};
        };
        if (kBounds.chunks.empty()) {
            const Vector kCenter = kPlaced(kBounds.center);
            const float kRadius = reachOf(kBounds, instance->joints != 0, kLargest);
            // What a material moves is drawn whole: a flat flag needs all its
            // vertices to wave, and no piece's error tells of that.
            const bool kMoves = std::ranges::any_of(kBounds.runs, kIsMoved);
            // A pose, and a material that moves its vertices, may take them past the
            // box they rest in.
            std::array<Vector, 3> half = kAbout(kRadius);
            for (std::size_t axis = 0; axis < 3 && instance->joints == 0 && !kMoves; ++axis) {
                const float kSide = kScale[axis] * (kBounds.high[axis] - kBounds.low[axis]) / 2;
                half[axis] = {kTurn[axis][0] * kSide, kTurn[axis][1] * kSide, kTurn[axis][2] * kSide};
            }
            static_cast<void>(kDraw(kBounds.runs, {}, kCenter, kRadius, half, !kMoves));
        }
        for (const Chunked& kChunk : kBounds.chunks) {
            const Vector kCenter = kPlaced(kChunk.center);
            const float kRadius = kChunk.radius * kLargest;
            draw.mesh = kChunk.mesh;
            const DrawnLevel& kLevel = levelSeen(kChunk.levels, kCenter, kRadius, kLargest, kHalfLine);
            const bool kIn = kDraw(kLevel.runs, kLevel.casts, kCenter, kRadius, kAbout(kRadius), false);
            chunks += kIn ? 1 : 0;
            frame.chunksCulled += kIn ? 0 : 1;
        }
        if (seen.empty()) {
            ++(instance->casts == Casts::Unseen ? frame.hidden : frame.culled);
            continue;
        }
        // Past the limit, this model and every one after it are left
        // out, so what is drawn is a prefix of the order.
        full = full || frame.drawn == settings.limits.maximumModels;
        if (full) {
            ++frame.overLimit;
            continue;
        }
        Placements::Placement now{.entity = instance->entity, .component = instance->component};
        for (std::size_t column = 0; column < 3; ++column) {
            for (std::size_t row = 0; row < 3; ++row) {
                now.turned[(column * 3) + row] = draw.model[(column * 4) + row];
            }
        }
        now.position = instance->position;
        poseDraw(draw);
        for (SceneDraw& each : seen) {
            each.palette = draw.palette;
            each.previousPalette = draw.previousPalette;
            each.joints = draw.joints;
        }
        latest.placed.add(now, std::span{frame.palette}.subspan(draw.palette, draw.joints));
        frame.skinned += draw.joints != 0 ? 1 : 0;
        frame.draws.insert(frame.draws.end(), seen.begin(), seen.end());
        frame.chunks += chunks;
        ++frame.drawn;
        frame.placed += instance->placed ? 1 : 0;
        frame.tracked += instance->tracked ? 1 : 0;
    }
    skyline.land(frame.grounds);
    skyline.wood(frame.stands);
    // The translucent after the opaque, farthest first, so each blends
    // over what is behind it; the opaque keep their order.
    const auto kTranslucent = std::ranges::stable_partition(frame.draws, [this](const SceneDraw& draw) {
        return draw.material >= translucent.size() || !translucent[draw.material];
    });
    frame.translucent = kTranslucent.size();
    const auto kAway = [](const SceneDraw& draw) {
        return (draw.model[12] * draw.model[12]) + (draw.model[13] * draw.model[13]) +
               (draw.model[14] * draw.model[14]);
    };
    std::ranges::stable_sort(kTranslucent, [&kAway](const SceneDraw& left, const SceneDraw& right) {
        return kAway(left) > kAway(right);
    });
    // The opaque by their material's program, so a device sets each
    // once, then by its texture, so it binds each once;
    // within one, by mesh as they were.
    const auto kTextureOf = [this](const SceneDraw& draw) {
        return draw.material < frame.textures.size() ? frame.textures[draw.material] : SceneTextures{};
    };
    // A program is its material's alone, so it is known by the
    // material's place; the engine's own program, nought, first.
    const auto kProgramOf = [this](const SceneDraw& draw) {
        return draw.material < frame.programs.size() && frame.programs[draw.material] != nullptr ? draw.material : 0U;
    };
    std::ranges::stable_sort(std::ranges::subrange(frame.draws.begin(), kTranslucent.begin()),
                             [&kTextureOf, &kProgramOf](const SceneDraw& left, const SceneDraw& right) {
                                 const std::uint32_t kLeftProgram = kProgramOf(left);
                                 const std::uint32_t kRightProgram = kProgramOf(right);
                                 return kLeftProgram != kRightProgram ? kLeftProgram < kRightProgram
                                                                      : kTextureOf(left) < kTextureOf(right);
                             });
    temporal(camera, kSees);
    frame.cut = !continuous;
    frame.metering.snap = frame.metering.enabled && (!before.metered || !continuous);
    latest.metered = frame.metering.enabled;
    // After a cut, or for a picture that follows none, as a light bake's are,
    // nothing is as it is because of the frame before.
    if (!continuous || !(camera.elapsed > 0)) {
        shadowed.clear();
        mirrorBefore.reset();
        mirrorsResting.clear();
        mirrorSights.clear();
        mirrorsAskedIn.clear();
        shadowedAlone = false;
    }
    // The probes, the lights and the decals in one clustered structure: first the
    // rooms, since a lamp is of the one it stands in. All are named in slices cut from
    // this picture's near distance, as the shaders read them.
    frame.clusters.near = kNear;
    named.clear();
    clusterProbes(frame,
                  probes,
                  volumes,
                  camera,
                  {kRight, kUp, kForward},
                  {.sees = kSees, .half = kHalf, .aspect = kAspect, .near = kNear},
                  settings.limits,
                  named,
                  rooms);
    nameComingRooms(frame, probes, comings, kAspect, kNear);
    clusterLights(frame,
                  punctual,
                  camera,
                  {kRight, kUp, kForward},
                  {.sees = kSees, .half = kHalf, .aspect = kAspect, .near = kNear},
                  settings.limits,
                  rooms,
                  shadowed,
                  named);
    partRooms(
        frame, rooms, {kRight, kUp, kForward}, {.sees = kSees, .half = kHalf, .aspect = kAspect, .near = kNear}, named);
    clusterDecals(frame,
                  decals,
                  camera,
                  {kRight, kUp, kForward},
                  {.sees = kSees, .half = kHalf, .aspect = kAspect, .near = kNear},
                  settings.limits,
                  named);
    packClusters(frame, named, settings.limits);
    shadowLights(frame, shadowed, candidates, settings.lightShadows, settings.limits, resting);
    std::ranges::for_each(frame.lightShadows.casters, [this](SceneDraw& caster) {
        poseDraw(caster);
    });
    if (kBeside) {
        beside->finishBeside();
    } else {
        playParticles(camera, eyes);
    }
    // The lines shown, on the material after the frame's own.
    addLines(frame, lines, camera.eye);
    // The gizmo over the picture, at its size on the screen.
    frame.overlay.clear();
    if (gizmo.has_value() && kSees) {
        addGizmo(frame, *gizmo, gizmoLit, camera.eye, camera.fovY);
    }
    frame.ground = ground && kSees;
    return frame;
}

void Scene::State::playParticles(const SceneCamera& camera, const HeadsEyes& eyes) {
    const auto kFrom = [this, &camera](const State& by) {
        frame.particles = by.played;
        std::array<double, 3> offset{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            offset.at(axis) = camera.eye.at(axis) - by.playedFrom.at(axis);
        }
        particles::moveEye(frame.particles, offset);
    };
    if (eyes.first != nullptr) {
        kFrom(*eyes.first->state_);
        return;
    }
    // Each eye that looks: from where it is played, its axes and its shape.
    struct Eye {
        Vector at{};
        std::array<Vector, 3> axes{};
        ViewShape shape;
    };
    const std::array<double, 3> kHead = eyes.cameras.empty() ? camera.eye : camera.head.value_or(camera.eye);
    std::vector<Eye> seeing;
    Vector forward{};
    for (const SceneCamera& kEye : eyes.cameras.empty() ? std::span{&camera, 1} : eyes.cameras) {
        const bool kSees = seesOf(kEye);
        Eye& made = seeing.emplace_back(Eye{.axes = kSees ? axesOf(kEye) : axesOf(0, 0),
                                            .shape = {.sees = kSees,
                                                      .half = kSees ? kEye.fovY / 2 : 0.5F,
                                                      .aspect = kSees ? kEye.aspect : 1.0F,
                                                      .near = kSees ? kEye.near : 0.1F}});
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made.at.at(axis) = static_cast<float>(kEye.eye.at(axis) - kHead.at(axis));
            forward.at(axis) += made.axes[2].at(axis);
        }
    }
    const float kLong = std::hypot(forward[0], forward[1], forward[2]);
    for (float& each : forward) {
        each /= kLong > 0 ? kLong : 1;
    }
    // On a clock the Host's timeline moves.
    particles.update(
        eyes.cameras.empty() ? frame.particles : played,
        emitters,
        trails,
        beams,
        effects,
        {.eye = kHead,
         .sees =
             [&seeing](const Vector& center, float radius) {
                 return std::ranges::any_of(seeing, [&](const Eye& eye) {
                     const Vector kFromIt = {center[0] - eye.at[0], center[1] - eye.at[1], center[2] - eye.at[2]};
                     return !outsideView(eye.axes, eye.shape, kFromIt, radius);
                 });
             },
         .forward = eyes.cameras.empty() ? seeing.front().axes[2] : forward,
         .wind =
             [this](const std::array<double, 3>& place) {
                 // Without what sources move: every effect feels the one
                 // wind asked here, so a fan would blow smoke far from it.
                 const std::array<float, 2> kWind = windAt(blowing, place[0], place[2]);
                 return Vector{kWind[0], 0, kWind[1]};
             },
         .sun = frame.lights.toSun,
         .sunShines = shines(frame.lights),
         // Light falls on what a game's material does not say
         // is unlit; one with no material is its color. A masked
         // one is there or it is not, as a leaf and a stone are. What has
         // no opacity hides nothing, as a spark.
         .lit =
             [this](std::uint32_t material) {
                 if (material == 0 || material >= frame.materials.size() ||
                     (static_cast<std::uint32_t>(frame.materials[material][kFlagsAt]) & kUnlitFlag) != 0) {
                     return particles::Falls::Nothing;
                 }
                 if (frame.materials[material][kCutoffAt] > 0) {
                     return particles::Falls::Surface;
                 }
                 return frame.materials[material][kOpacityAt] > 0 ? particles::Falls::Haze : particles::Falls::Glow;
             }},
        materials,
        settings.limits.particles,
        static_cast<float>(base::secondsOn(flownTo, running, camera.elapsed)));
    flownTo = running;
    playedFrom = kHead;
    if (!eyes.cameras.empty()) {
        kFrom(*this);
    }
}

std::pair<NamedFor, float> Scene::State::wantedAt(const Vector& center,
                                                  float radius,
                                                  const std::array<double, 3>& eye,
                                                  float aspect,
                                                  float near,
                                                  float shadows) const {
    const auto kAwayOf = [](const Vector& at) {
        return std::sqrt((at[0] * at[0]) + (at[1] * at[1]) + (at[2] * at[2]));
    };
    std::optional<float> coming;
    for (const ComingView& kView : comings) {
        Vector at = center;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            at[axis] += static_cast<float>(eye[axis] - kView.eye[axis]);
        }
        const float kAway = kAwayOf(at);
        const ViewShape kShape{.sees = true, .half = kView.half, .aspect = aspect, .near = near};
        // What is near enough to cast into it counts as in it.
        if (kAway - radius <= shadows || !outsideView(kView.axes, kShape, at, radius)) {
            coming = std::max(coming.value_or(0), sizeAt(kAway, radius, near));
        }
    }
    return coming.has_value() ? std::pair{NamedFor::Coming, *coming}
                              : std::pair{NamedFor::World, sizeAt(kAwayOf(center), radius, near)};
}

void Scene::State::name(std::uint64_t mesh, std::uint32_t material, float size, NamedFor why) {
    // Models come by mesh, so what one draws was named where its material was
    // last, if at all. The places of frames before are told by what is there.
    if (material >= namedAt.size()) {
        namedAt.resize(std::size_t{material} + 1);
    }
    std::size_t& at = namedAt[material];
    if (at >= frame.named.size() || frame.named[at].mesh != mesh || frame.named[at].material != material) {
        at = frame.named.size();
        frame.named.push_back({.mesh = mesh, .material = material, .why = why, .size = size});
        return;
    }
    SceneNamed& known = frame.named[at];
    if (std::tie(known.why, known.size) < std::tie(why, size)) {
        // The largest in view, before any that is not.
        known.size = size;
        known.why = why;
    }
}

void Scene::State::nameHidden(const Bounded& bounds,
                              const ModelInstance& instance,
                              const std::array<double, 3>& eye,
                              float aspect,
                              float near,
                              float shadows) {
    const Model& model = instance.model;
    const bool kTurned = std::ranges::any_of(instance.rotation, [](float value) {
        return value != 0;
    });
    const std::array<Vector, 3> kTurn = turnOf(kTurned ? instance.rotation : std::array<float, 4>{0, 0, 0, 1});
    // One scaled to nothing is as large as its mesh once it is shown.
    Vector scale = {model.scaleX, model.scaleY, model.scaleZ};
    for (float& axis : scale) {
        axis = axis == 0 ? 1 : axis;
    }
    const float kLargest = std::max({std::abs(scale[0]), std::abs(scale[1]), std::abs(scale[2])});
    const auto kName = [&](std::uint64_t mesh, std::span<const Run> runs, const Vector& center, float radius) {
        std::pair<NamedFor, float> wanted{NamedFor::World, 0};
        if (!comings.empty()) {
            Vector at{};
            for (std::size_t row = 0; row < 3; ++row) {
                at[row] = static_cast<float>(instance.position[row] - eye[row]);
                for (std::size_t column = 0; column < 3; ++column) {
                    at[row] += kTurn[column][row] * scale[column] * center[column];
                }
            }
            wanted = wantedAt(at, radius * kLargest, eye, aspect, near, shadows);
            // After all that is drawn, where no view to come wants it.
            wanted.second = wanted.first == NamedFor::Coming ? wanted.second : 0;
        }
        for (const Run& kRun : runs) {
            const auto kMaterial = materials.find(model.material != 0 ? model.material : kRun.material);
            name(mesh, kMaterial != materials.end() ? kMaterial->second : 0, wanted.second, wanted.first);
        }
    };
    if (bounds.chunks.empty()) {
        kName(model.mesh, bounds.runs, bounds.center, bounds.radius);
    }
    for (const Chunked& kChunk : bounds.chunks) {
        kName(kChunk.mesh, kChunk.levels.front().runs, kChunk.center, kChunk.radius);
    }
}

void Scene::State::namePlants() {
    constexpr float kNear = 1;
    const auto kName = [this](std::uint64_t mesh, std::uint64_t material) {
        const auto kMaterial = materials.find(material);
        name(mesh, kMaterial != materials.end() ? kMaterial->second : 0, kNear, NamedFor::World);
    };
    for (const SceneCover& kCover : frame.covers) {
        for (const cover::Kind& kKind : kCover.cover->kinds) {
            for (const cover::Draw& kDraw : kKind.draws) {
                kName(kDraw.mesh, kDraw.material);
            }
        }
    }
    for (const SceneStand& kStand : frame.stands) {
        for (const stand::PackedKind& kKind : kStand.stand->kinds) {
            for (const auto& [kMesh, kMaterialId] : stand::drawnBy(kKind)) {
                kName(kMesh, kMaterialId);
            }
        }
    }
}

std::vector<ShadowAsking> Scene::State::litBoxes(const SceneCamera& camera) const {
    const Vector kForward = axesOf(camera)[2];
    const SceneShadows& kShadows = frame.shadows;
    std::vector<ShadowAsking> boxes;
    for (const particles::EmitterDraw& emitter : frame.particles.emitters) {
        // A streak shines and takes no light.
        if (!emitter.lit || emitter.streak > 0) {
            continue;
        }
        std::array<std::optional<ShadowAsking>, std::tuple_size_v<decltype(kShadows.cascades)>> about;
        for (const particles::ParticleRecord& record :
             std::span{frame.particles.records}.subspan(emitter.first, emitter.count)) {
            const float kAbout = particles::asksAbout(record);
            const float kAhead = dotOf(kForward, record.place);
            // The first cascade holds what is nearer than it, too.
            for (std::size_t at = 0; at < kShadows.count; ++at) {
                if ((at > 0 && kAhead + kAbout < kShadows.cascades[at - 1].far) ||
                    kAhead - kAbout > kShadows.cascades[at].far) {
                    continue;
                }
                ShadowAsking& box =
                    about[at].has_value()
                        ? *about[at]
                        : about[at].emplace(ShadowAsking{.cascade = at, .least = record.place, .most = record.place});
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    box.least[axis] = std::min(box.least[axis], record.place[axis] - kAbout);
                    box.most[axis] = std::max(box.most[axis], record.place[axis] + kAbout);
                }
            }
        }
        for (const std::optional<ShadowAsking>& each : about) {
            if (each.has_value()) {
                boxes.push_back(*each);
            }
        }
    }
    return boxes;
}

void Scene::State::castIntoCascades(const SceneCamera& camera) {
    SceneShadows& shadows = frame.shadows;
    const std::vector<ShadowAsking> kLit = litBoxes(camera);
    std::vector<ShadowedSlice> parts;
    float from = camera.near;
    for (std::size_t at = 0; at < shadows.count; ++at) {
        ShadowCascade& cascade = shadows.cascades[at];
        const auto kPartOf = [&](const SceneCamera& of) {
            return ShadowedSlice(
                frame.lights.toSun, of, camera.eye, from, cascade.far, cascade.texel * kTexelsAskedBeside);
        };
        parts.assign(1, kPartOf(camera));
        if (shadowedAlike.has_value()) {
            parts.push_back(kPartOf(*shadowedAlike));
        }
        for (const ShadowAsking& box : kLit) {
            if (box.cascade == at) {
                parts.emplace_back(frame.lights.toSun, box.least, box.most, cascade.texel * kTexelsAskedBeside);
            }
        }
        from = cascade.far;
        cascade.firstCaster = static_cast<std::uint32_t>(shadows.casters.size());
        for (const ShadowCandidate& kCandidate : sunCandidates) {
            castInto(cascade, parts, kCandidate, settings.limits.maximumModels, shadows);
        }
        cascade.casterCount = static_cast<std::uint32_t>(shadows.casters.size()) - cascade.firstCaster;
    }
    std::ranges::for_each(shadows.casters, [this](SceneDraw& caster) {
        poseDraw(caster);
    });
    // The models are chosen; the plants are by what asks cell by cell.
    shadows.beside = litPieces(camera);
    const Vector kForward = axesOf(camera)[2];
    for (ShadowAsking box : glass) {
        float middle = 0;
        float reach = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            middle += kForward[axis] * (box.least[axis] + box.most[axis]) / 2;
            reach += std::abs(kForward[axis]) * (box.most[axis] - box.least[axis]) / 2;
        }
        for (box.cascade = 0; box.cascade < shadows.count; ++box.cascade) {
            if ((box.cascade == 0 || middle + reach >= shadows.cascades[box.cascade - 1].far) &&
                middle - reach <= shadows.cascades[box.cascade].far) {
                shadows.beside.push_back(box);
            }
        }
    }
}

std::vector<ShadowAsking> Scene::State::litPieces(const SceneCamera& camera) const {
    const Vector kForward = axesOf(camera)[2];
    const SceneShadows& kShadows = frame.shadows;
    std::vector<ShadowAsking> pieces;
    for (const particles::EmitterDraw& emitter : frame.particles.emitters) {
        if (!emitter.lit || emitter.streak > 0) {
            continue;
        }
        for (std::size_t at = 0; at < kShadows.count; ++at) {
            const float kCell = kShadows.cascades[at].texel * static_cast<float>(kShadows.side) / kCellsAsked;
            bool begun = false;
            for (const particles::ParticleRecord& record :
                 std::span{frame.particles.records}.subspan(emitter.first, emitter.count)) {
                const float kAbout = particles::asksAbout(record);
                const float kAhead = dotOf(kForward, record.place);
                if ((at > 0 && kAhead + kAbout < kShadows.cascades[at - 1].far) ||
                    kAhead - kAbout > kShadows.cascades[at].far) {
                    continue;
                }
                ShadowAsking own{.cascade = at, .least = record.place, .most = record.place};
                bool joins = begun;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    own.least[axis] -= kAbout;
                    own.most[axis] += kAbout;
                    joins = joins && std::max(own.most[axis], pieces.back().most[axis]) -
                                             std::min(own.least[axis], pieces.back().least[axis]) <=
                                         std::max(kCell, 3 * kAbout);
                }
                if (!joins) {
                    pieces.push_back(own);
                    begun = true;
                    continue;
                }
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    pieces.back().least[axis] = std::min(pieces.back().least[axis], own.least[axis]);
                    pieces.back().most[axis] = std::max(pieces.back().most[axis], own.most[axis]);
                }
            }
        }
    }
    return pieces;
}

Scene::Scene(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Scene::~Scene() = default;

namespace {

/// The frame's materials: none's first, then the game's; a later line of
/// an identity replaces an earlier.
void placeMaterials(Scene::State& state, std::span<const SceneMaterial> materials) {
    state.materials.clear();
    state.frame.materials = {noMaterial()};
    state.frame.textures = {SceneTextures{}};
    state.frame.programs = {nullptr};
    state.frame.materialIds = {0};
    state.translucent = {false};
    for (const SceneMaterial& kMaterial : materials) {
        if (kMaterial.id == 0) {
            continue;
        }
        const auto [kAt, kNew] =
            state.materials.try_emplace(kMaterial.id, static_cast<std::uint32_t>(state.frame.materials.size()));
        if (kNew) {
            state.frame.materials.push_back(kMaterial.blob);
            state.frame.textures.push_back(kMaterial.textures);
            state.frame.programs.push_back(kMaterial.program);
            state.frame.materialIds.push_back(kMaterial.id);
            state.translucent.push_back(blends(kMaterial.blob));
        } else {
            state.frame.materials[kAt->second] = kMaterial.blob;
            state.frame.textures[kAt->second] = kMaterial.textures;
            state.frame.programs[kAt->second] = kMaterial.program;
            state.translucent[kAt->second] = blends(kMaterial.blob);
        }
    }
}

} // namespace

result::Result<std::unique_ptr<Scene>> Scene::create(const schema::SchemaRegistry& registry, SceneSettings settings) {
    auto state = std::make_unique<State>();
    const auto kQueryOf = [&registry](schema::ComponentTypeId id,
                                      std::size_t size) -> result::Result<world::ColumnQuery> {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kComponent, registry.find(id));
        if (registry.descriptor(kComponent).size != size) {
            return refuse(result::ErrorClass::InvalidArgument,
                          RenderSceneError::BadComponents,
                          "a rawframe.model component is not that module's size");
        }
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{kComponent, world::Access::Read}};
        return world::ColumnQuery::resolve(kTerms, registry);
    };
    for (const schema::ComponentTypeId kId : settings.models) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(Model)));
        state->models.push_back(std::move(query));
    }
    const auto kFound = [&registry](const std::vector<schema::ComponentTypeId>& ids,
                                    std::size_t size,
                                    std::vector<schema::ComponentRuntimeId>& into) -> result::Status {
        for (const schema::ComponentTypeId kId : ids) {
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kComponent, registry.find(kId));
            if (registry.descriptor(kComponent).size != size) {
                return refuse(result::ErrorClass::InvalidArgument,
                              RenderSceneError::BadComponents,
                              "a rawframe.model component is not that module's size");
            }
            into.push_back(kComponent);
        }
        return {};
    };
    RAWFRAME_TRY(kFound(settings.placements, sizeof(Placed), state->placements));
    RAWFRAME_TRY(kFound(settings.turnings, sizeof(Turned), state->turnings));
    RAWFRAME_TRY(kFound(settings.castings, sizeof(Casting), state->castings));
    RAWFRAME_TRY(kFound(settings.walls, sizeof(Walls), state->walls));
    RAWFRAME_TRY(kFound(settings.crossings, sizeof(Crossing), state->crossings));
    RAWFRAME_TRY(kFound(settings.tracking, sizeof(Tracked), state->tracking));
    if (settings.sun.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->sun, kQueryOf(*settings.sun, sizeof(Sun)));
    }
    if (settings.sky.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->sky, kQueryOf(*settings.sky, sizeof(Sky)));
    }
    if (settings.skyLight.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->skyLight, kQueryOf(*settings.skyLight, sizeof(SkyLight)));
    }
    if (settings.skyChange.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->skyChange, kQueryOf(*settings.skyChange, sizeof(SkyChange)));
    }
    if (settings.sunDisc.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->sunDisc, kQueryOf(*settings.sunDisc, sizeof(SunDisc)));
    }
    if (settings.sunShadows.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->sunShadows, kQueryOf(*settings.sunShadows, sizeof(SunShadows)));
    }
    if (settings.stars.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->stars, kQueryOf(*settings.stars, sizeof(Stars)));
    }
    if (settings.clouds.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->clouds, kQueryOf(*settings.clouds, sizeof(Clouds)));
    }
    if (settings.fog.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->fog, kQueryOf(*settings.fog, sizeof(Fog)));
    }
    if (settings.wind.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->wind, kQueryOf(*settings.wind, sizeof(Wind)));
    }
    for (const schema::ComponentTypeId kId : settings.windSources) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(WindSource)));
        state->sourceQueries.push_back(std::move(query));
    }
    for (const schema::ComponentTypeId kId : settings.points) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(PointLight)));
        state->lightQueries.emplace_back(std::move(query), false);
    }
    for (const schema::ComponentTypeId kId : settings.spots) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(SpotLight)));
        state->lightQueries.emplace_back(std::move(query), true);
    }
    for (const schema::ComponentTypeId kId : settings.probes) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(ReflectionProbe)));
        state->probeQueries.push_back(std::move(query));
    }
    for (const schema::ComponentTypeId kId : settings.volumes) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(LightVolume)));
        state->volumeQueries.push_back(std::move(query));
    }
    for (const SceneVolumeDocument& kDocument : settings.volumeDocuments) {
        state->volumes.insert_or_assign(kDocument.id, kDocument.volume);
    }
    if (settings.mirror.has_value()) {
        RAWFRAME_TRY_ASSIGN(state->mirror, kQueryOf(*settings.mirror, sizeof(Mirror)));
    }
    for (const schema::ComponentTypeId kId : settings.comings) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(Coming)));
        state->comingQueries.push_back(std::move(query));
    }
    for (const schema::ComponentTypeId kId : settings.decals) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(Decal)));
        state->decalQueries.push_back(std::move(query));
    }
    for (const schema::ComponentTypeId kId : settings.emitters) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(ParticleEmitter)));
        state->emitterQueries.push_back(std::move(query));
    }
    for (const schema::ComponentTypeId kId : settings.trails) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(Trail)));
        state->trailQueries.push_back(std::move(query));
    }
    for (const schema::ComponentTypeId kId : settings.beams) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(Beam)));
        state->beamQueries.push_back(std::move(query));
    }
    for (const schema::ComponentTypeId kId : settings.effects) {
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, kQueryOf(kId, sizeof(particles::VfxPlayer)));
        state->effectQueries.push_back(std::move(query));
    }
    state->particles = particles::Particles{settings.documents};
    RAWFRAME_TRY_ASSIGN(state->covers, CoverFeed::create(registry, settings));
    RAWFRAME_TRY_ASSIGN(state->stands, StandFeed::create(registry, settings));
    for (const std::uint64_t kId : {kBox, kSphere, kCylinder, kCapsule, kGrid}) {
        state->meshes.emplace(kId, bounded(engineMesh(kId)));
    }
    // A game's mesh of an engine mesh's identity is the game's.
    for (const SceneMesh& kMesh : settings.meshes) {
        if (kMesh.bounded != nullptr) {
            state->meshes.insert_or_assign(kMesh.id, *kMesh.bounded);
        } else if (kMesh.ground == nullptr && kMesh.mesh != nullptr && !kMesh.mesh->positions.empty()) {
            state->meshes.insert_or_assign(kMesh.id, bounded(kMesh.mesh));
        }
    }
    // A ground's chunks after every mesh a game names, each of its meshes by
    // an identity none of those has.
    std::uint64_t free = kFirstChunk;
    for (const SceneMesh& kMesh : settings.meshes) {
        if (kMesh.ground != nullptr) {
            state->meshes.insert_or_assign(kMesh.id, Bounded{});
        }
    }
    for (const SceneMesh& kMesh : settings.meshes) {
        if (kMesh.ground == nullptr) {
            continue;
        }
        std::shared_ptr<const GroundCut> cut = kMesh.cut;
        if (cut == nullptr) {
            RAWFRAME_TRY_ASSIGN(cut, cutOf(*kMesh.ground));
        }
        std::vector<std::uint64_t> ids;
        for (const Bounded& kPack : cut->packs) {
            while (state->meshes.contains(free)) {
                ++free;
            }
            ids.push_back(free);
            state->meshes.emplace(free, kPack);
        }
        std::vector<Chunked> chunks = cut->chunks;
        for (Chunked& chunk : chunks) {
            chunk.mesh = ids.at(chunk.mesh);
        }
        state->meshes.at(kMesh.id) = cut->whole;
        state->meshes.at(kMesh.id).chunks = std::move(chunks);
        const auto kHold = [&state](const std::shared_ptr<const texture::Texture>& picture) {
            const std::uint64_t kId = kFirstGroundTexture + state->groundTextures.size();
            state->groundTextures.push_back(picture);
            return kId;
        };
        SceneGround ground{.columns = cut->columns, .rows = cut->rows, .cell = cut->cell, .ground = kMesh.ground};
        ground.height = kHold(cut->height);
        for (std::size_t four = 0; four < std::min(cut->weights.size(), ground.weights.size()); ++four) {
            ground.weights[four] = kHold(cut->weights[four]);
        }
        ground.holes = cut->holes != nullptr ? kHold(cut->holes) : 0;
        state->meshes.at(kMesh.id).ground = ground;
    }
    placeMaterials(*state, settings.materials);
    if (settings.helpers.executor != nullptr) {
        state->beside = std::make_unique<execution::StepWorkers>(settings.helpers);
    }
    state->settings = std::move(settings);
    if (const auto kPose = registry.find(physics3d::Pose3D::kComponentTypeId)) {
        state->pose = *kPose;
    }
    if (const auto kVelocity = registry.find(physics3d::Velocity3D::kComponentTypeId)) {
        state->velocity = *kVelocity;
    }
    if (const auto kJumps = registry.find(world::Jumps::kComponentTypeId)) {
        state->jumps = *kJumps;
    }
    if (const auto kLayer = registry.find(world::Layer::kComponentTypeId)) {
        state->layer = *kLayer;
    }
    return std::unique_ptr<Scene>{new Scene{std::move(state)}};
}

void Scene::shownAt(double seconds, bool stands) noexcept {
    state_->seconds = std::isfinite(seconds) ? seconds : 0;
    state_->running = stands ? std::nullopt : std::optional{state_->seconds};
    if (stands) {
        // Another time may run after this one.
        state_->flownTo.reset();
        state_->latest.seconds.reset();
        state_->before.seconds.reset();
    }
}

const std::optional<Wind>& Scene::extractedWind() const noexcept {
    return state_->windNow;
}

void Scene::blow(const SceneWind& wind) {
    state_->blowing = wind;
}

std::span<const PlacedSource> Scene::extractedSources() const noexcept {
    return state_->sources;
}

const std::optional<Clouds>& Scene::extractedClouds() const noexcept {
    return state_->cloudsNow;
}

void Scene::carryClouds(const std::array<double, 2>& drift) noexcept {
    state_->cloudsDrift = drift;
}

void Scene::undrawn() noexcept {
    state_->undrawn = true;
}

void Scene::State::beginAnew() noexcept {
    before = {};
    // The one queued last does not become the one before.
    undrawn = frames > 0;
    if (reflecting != nullptr) {
        reflecting->beginAnew();
    }
}

void Scene::beginAnew() noexcept {
    state_->beginAnew();
}

void Scene::State::rested() noexcept {
    beginAnew();
    particles.rested();
    if (reflecting != nullptr) {
        reflecting->particles.rested();
    }
}

void Scene::rested() noexcept {
    state_->rested();
}

const SceneFrame& Scene::queue(const SceneCamera& camera) {
    const SceneFrame& kFrame = state_->queue(camera);
    state_->reflect(camera);
    state_->castIntoCascades(camera);
    return kFrame;
}

const SceneFrame& Scene::queueEye(const SceneCamera& camera, const HeadsEyes& eyes) {
    const SceneFrame& kFrame = state_->queue(camera, eyes);
    state_->reflect(camera);
    state_->castIntoCascades(camera);
    return kFrame;
}

void Scene::replaceMaterials(std::vector<SceneMaterial> materials,
                             std::vector<ScenePostProcessMaterial> postProcesses) {
    placeMaterials(*state_, materials);
    state_->settings.materials = std::move(materials);
    state_->settings.postProcesses = std::move(postProcesses);
}

void Scene::show(std::span<const SceneLine> lines) {
    state_->lines = soundLines(lines);
}

void Scene::showGizmo(const std::optional<view::GizmoMark>& mark, view::GizmoPart lit) {
    state_->gizmo = mark;
    state_->gizmoLit = lit;
}

void Scene::showGround(bool shown) noexcept {
    state_->ground = shown;
}

void Scene::gradeSky(bool graded) noexcept {
    state_->gradedSky = graded;
}

std::shared_ptr<const texture::Texture> Scene::texture(std::uint64_t id) const {
    const std::uint64_t kAt = id - kFirstGroundTexture;
    return id >= kFirstGroundTexture && kAt < state_->groundTextures.size() ? state_->groundTextures[kAt] : nullptr;
}

} // namespace rawframe::render_scene
