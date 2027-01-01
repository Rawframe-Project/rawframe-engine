#include "rawframe/render_scene/game_scene.h"

#include "bounded.h"
#include "rawframe/light_volume/packed.h"
#include "rawframe/render_scene/errors.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/stand/stand.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/layouts.h"

#include <cstddef>

namespace rawframe::render_scene {

using particles::Beam;
using particles::ParticleEmitter;
using particles::Trail;

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, RenderSceneError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kRenderSceneDomain, code(error), why).error()};
}

} // namespace

namespace {

/// Whether a game has a mesh, or the engine, and a material: those a model
/// brings with it among them.
bool drawable(std::uint64_t mesh, std::uint64_t material, const world_kest::GameFiles& files) {
    return (engineMesh(mesh) != nullptr ||
            std::ranges::contains(files.description().meshes, mesh, &world_kest::GameMesh::id)) &&
           std::ranges::contains(files.materials(), material, &world_kest::GameMaterialResource::id);
}

/// Refuses a cover that names what the game has not, or what no client has:
/// it would grow over the road it is to keep clear of, or show nothing.
result::Status whole(const cover::Cover& cover, const world_kest::GameFiles& files) {
    const world_kest::GameDescription& game = files.description();
    const auto kReaches = [&game](const world_kest::GameComponent& component) {
        return std::ranges::contains(game.replicated, component.name) ||
               std::ranges::any_of(game.presentation, [&component](const world_kest::GamePresentation& each) {
                   return std::ranges::contains(each.components, component.name);
               });
    };
    const auto kRefused = [](std::string_view why, std::string_view name) {
        return std::unexpected<result::Error>{
            refuse(result::ErrorClass::InvalidArgument, RenderSceneError::BadCover, why)
                .error()
                .withContext("name", name)};
    };
    for (const cover::Clear& kClear : cover.clears) {
        const auto kSpline = std::ranges::find(game.components, kClear.spline, &world_kest::GameComponent::name);
        if (kSpline == game.components.end() || !world_kest::ofEngineType(*kSpline, "rawframe.spline.Spline")) {
            return kRefused("a cover keeps clear of a component of the game's of rawframe.spline.Spline",
                            kClear.spline);
        }
        if (!kReaches(*kSpline) || std::ranges::none_of(game.components, [&](const world_kest::GameComponent& each) {
                return world_kest::ofEngineType(each, "rawframe.spline.Point") && kReaches(each);
            })) {
            return kRefused("a cover keeps clear of a spline whose component and points reach a client", kClear.spline);
        }
    }
    for (const cover::Kind& kKind : cover.kinds) {
        for (const cover::Draw& kDraw : kKind.draws) {
            if (!drawable(kDraw.mesh, kDraw.material, files)) {
                return kRefused("a cover's kind draws a mesh and a material the game has", kKind.name);
            }
        }
    }
    return {};
}

} // namespace

result::Result<GameScene>
loadGameScene(const world_kest::GameFiles& game, const kest::Program& program, const execution::Helpers& helpers) {
    const world_kest::GameDescription& kDescription = game.description();
    GameScene loaded;
    const auto kOne = [](std::optional<schema::ComponentTypeId>& slot,
                         schema::ComponentTypeId id,
                         std::string_view why) -> result::Status {
        if (slot.has_value()) {
            return refuse(result::ErrorClass::InvalidArgument, RenderSceneError::BadComponents, why);
        }
        slot = id;
        return {};
    };
    RAWFRAME_TRY_ASSIGN(loaded.wind,
                        world_kest::oneComponentOf(kDescription, "rawframe.model.Wind", "a game has at most one wind"));
    for (const world_kest::GameComponent* source :
         world_kest::componentsOf(kDescription, "rawframe.model.WindSource")) {
        loaded.windSources.push_back(source->id);
    }
    for (const world_kest::GameComponent& component : kDescription.components) {
        if (world_kest::ofEngineType(component, "rawframe.model.Model")) {
            loaded.models.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Camera")) {
            loaded.cameras.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Coming")) {
            loaded.comings.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.View")) {
            RAWFRAME_TRY(kOne(loaded.view, component.id, "a game has at most one view component"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.AutoExposure")) {
            RAWFRAME_TRY(kOne(loaded.autoExposure, component.id, "a game has at most one auto-exposure: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Grading")) {
            RAWFRAME_TRY(kOne(loaded.grading, component.id, "a game has at most one grading: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.ScreenSpaceReflections")) {
            RAWFRAME_TRY(
                kOne(loaded.reflections, component.id, "a game has at most one screen-space reflections: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.ContactShadows")) {
            RAWFRAME_TRY(kOne(loaded.contactShadows, component.id, "a game has at most one contact shadows: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Clearance")) {
            RAWFRAME_TRY(kOne(loaded.clearance, component.id, "a game has at most one clearance: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.DepthOfField")) {
            RAWFRAME_TRY(kOne(loaded.depthOfField, component.id, "a game has at most one depth of field: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.MotionBlur")) {
            RAWFRAME_TRY(kOne(loaded.motionBlur, component.id, "a game has at most one motion blur: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Bloom")) {
            RAWFRAME_TRY(kOne(loaded.bloom, component.id, "a game has at most one bloom: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.LocalExposure")) {
            RAWFRAME_TRY(kOne(loaded.localExposure, component.id, "a game has at most one local exposure: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.AmbientOcclusion")) {
            RAWFRAME_TRY(kOne(loaded.occlusion, component.id, "a game has at most one ambient occlusion: one view"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Sun")) {
            RAWFRAME_TRY(kOne(loaded.sun, component.id, "a game has at most one sun"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Sky")) {
            RAWFRAME_TRY(kOne(loaded.sky, component.id, "a game has at most one sky"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.SkyLight")) {
            RAWFRAME_TRY(kOne(loaded.skyLight, component.id, "a game has at most one sky light"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.ClearSky")) {
            RAWFRAME_TRY(kOne(loaded.clearSky, component.id, "a game has at most one clear sky"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.SkyChange")) {
            RAWFRAME_TRY(kOne(loaded.skyChange, component.id, "a game has at most one sky change"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.SunDisc")) {
            RAWFRAME_TRY(kOne(loaded.sunDisc, component.id, "a game has at most one sun disc"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.SunShadows")) {
            RAWFRAME_TRY(
                kOne(loaded.sunShadows, component.id, "a game says at most once how far the sun's shadows reach"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Stars")) {
            RAWFRAME_TRY(kOne(loaded.stars, component.id, "a game has at most one of stars"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Clouds")) {
            RAWFRAME_TRY(kOne(loaded.clouds, component.id, "a game has at most one of clouds"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Fog")) {
            RAWFRAME_TRY(kOne(loaded.fog, component.id, "a game has at most one fog"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.Placed")) {
            loaded.placements.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Turned")) {
            loaded.turnings.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Casting")) {
            loaded.castings.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Walls")) {
            loaded.walls.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Crossing")) {
            loaded.crossings.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Tracked")) {
            loaded.tracking.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.PointLight")) {
            loaded.points.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.SpotLight")) {
            loaded.spots.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Mirror")) {
            RAWFRAME_TRY(kOne(loaded.mirror, component.id, "a game declares its mirrors as one component"));
        } else if (world_kest::ofEngineType(component, "rawframe.model.ReflectionProbe")) {
            loaded.probes.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Decal")) {
            loaded.decals.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Cover")) {
            loaded.covers.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.LightVolume")) {
            loaded.volumes.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.Stand")) {
            loaded.stands.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.spline.Spline")) {
            loaded.splines.emplace_back(component.name, component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.spline.Point")) {
            loaded.splinePoints.push_back(component.id);
        } else if (world_kest::ofEngineType(component, "rawframe.model.PostProcess")) {
            loaded.postProcesses.push_back(component.id);
        } else if (world_kest::ofEngineType(component, particles::kEmitterType)) {
            loaded.emitters.push_back(component.id);
        } else if (world_kest::ofEngineType(component, particles::kTrailType)) {
            loaded.trails.push_back(component.id);
        } else if (world_kest::ofEngineType(component, particles::kBeamType)) {
            loaded.beams.push_back(component.id);
        } else if (world_kest::ofEngineType(component, particles::kVfxType)) {
            loaded.effects.push_back(component.id);
        }
    }
    if (loaded.models.empty()) {
        return refuse(result::ErrorClass::NotFound, RenderSceneError::NoModels, "the game declares no models");
    }
    // By their full names: a game's own type called `Model` is not this one.
    const auto kLaidOut =
        [&program](bool declared,
                   std::string_view type,
                   std::size_t size,
                   std::initializer_list<std::pair<std::string_view, std::size_t>> fields) -> result::Status {
        if (declared && !world_kest::laidOutAs(program, type, size, fields)) {
            // A component line naming a type by the last part of an engine
            // type's name means the engine's: a game's own type of that
            // name is named by its module.
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::InvalidArgument,
                       RenderSceneError::BadComponents,
                       "the program lays out a rawframe.model type otherwise than this engine reads it")
                    .error()
                    .withContext("type", std::string{type})
                    .withContext("hint", "a game's own type of the same last name is named by its module")};
        }
        return {};
    };
    RAWFRAME_TRY(kLaidOut(true,
                          "rawframe.model.Model",
                          sizeof(Model),
                          {{"mesh", offsetof(Model, mesh)},
                           {"scaleX", offsetof(Model, scaleX)},
                           {"scaleY", offsetof(Model, scaleY)},
                           {"scaleZ", offsetof(Model, scaleZ)},
                           {"color", offsetof(Model, color)},
                           {"material", offsetof(Model, material)},
                           {"lift", offsetof(Model, lift)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.placements.empty(),
                          "rawframe.model.Placed",
                          sizeof(Placed),
                          {{"placed", offsetof(Placed, placed)},
                           {"x", offsetof(Placed, x)},
                           {"y", offsetof(Placed, y)},
                           {"z", offsetof(Placed, z)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.turnings.empty(),
                          "rawframe.model.Turned",
                          sizeof(Turned),
                          {{"x", offsetof(Turned, x)},
                           {"y", offsetof(Turned, y)},
                           {"z", offsetof(Turned, z)},
                           {"qx", offsetof(Turned, qx)},
                           {"qy", offsetof(Turned, qy)},
                           {"qz", offsetof(Turned, qz)},
                           {"qw", offsetof(Turned, qw)}}));
    RAWFRAME_TRY(kLaidOut(
        !loaded.castings.empty(), "rawframe.model.Casting", sizeof(Casting), {{"kind", offsetof(Casting, kind)}}));
    RAWFRAME_TRY(
        kLaidOut(!loaded.walls.empty(), "rawframe.model.Walls", sizeof(Walls), {{"closed", offsetof(Walls, closed)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.crossings.empty(),
                          "rawframe.model.Crossing",
                          sizeof(Crossing),
                          {{"crosses", offsetof(Crossing, crosses)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.tracking.empty(),
                          "rawframe.model.Tracked",
                          sizeof(Tracked),
                          {{"hand", offsetof(Tracked, hand)},
                           {"x", offsetof(Tracked, x)},
                           {"y", offsetof(Tracked, y)},
                           {"z", offsetof(Tracked, z)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.cameras.empty(),
                          "rawframe.model.Camera",
                          sizeof(Camera),
                          {{"offsetX", offsetof(Camera, offsetX)},
                           {"offsetY", offsetof(Camera, offsetY)},
                           {"offsetZ", offsetof(Camera, offsetZ)},
                           {"yaw", offsetof(Camera, yaw)},
                           {"pitch", offsetof(Camera, pitch)},
                           {"fovY", offsetof(Camera, fovY)},
                           {"near", offsetof(Camera, near)},
                           {"exposure", offsetof(Camera, exposure)},
                           {"tonemapper", offsetof(Camera, tonemapper)},
                           {"anchor", offsetof(Camera, anchor)},
                           {"roll", offsetof(Camera, roll)}}));
    RAWFRAME_TRY(kLaidOut(
        loaded.view.has_value(),
        "rawframe.model.View",
        sizeof(View),
        {{"target", offsetof(View, target)}, {"order", offsetof(View, order)}, {"request", offsetof(View, request)}}));
    RAWFRAME_TRY(kLaidOut(loaded.autoExposure.has_value(),
                          "rawframe.model.AutoExposure",
                          sizeof(AutoExposure),
                          {{"minimum", offsetof(AutoExposure, minimum)},
                           {"maximum", offsetof(AutoExposure, maximum)},
                           {"brighten", offsetof(AutoExposure, brighten)},
                           {"darken", offsetof(AutoExposure, darken)},
                           {"compensation", offsetof(AutoExposure, compensation)},
                           {"low", offsetof(AutoExposure, low)},
                           {"high", offsetof(AutoExposure, high)},
                           {"centered", offsetof(AutoExposure, centered)},
                           {"dark", offsetof(AutoExposure, dark)},
                           {"bright", offsetof(AutoExposure, bright)},
                           {"darkCompensation", offsetof(AutoExposure, darkCompensation)},
                           {"flat", offsetof(AutoExposure, flat)}}));
    RAWFRAME_TRY(
        kLaidOut(loaded.localExposure.has_value(),
                 "rawframe.model.LocalExposure",
                 sizeof(LocalExposure),
                 {{"shadows", offsetof(LocalExposure, shadows)}, {"highlights", offsetof(LocalExposure, highlights)}}));
    RAWFRAME_TRY(kLaidOut(loaded.bloom.has_value(),
                          "rawframe.model.Bloom",
                          sizeof(Bloom),
                          {{"intensity", offsetof(Bloom, intensity)}, {"threshold", offsetof(Bloom, threshold)}}));
    RAWFRAME_TRY(kLaidOut(loaded.reflections.has_value(),
                          "rawframe.model.ScreenSpaceReflections",
                          sizeof(ScreenSpaceReflections),
                          {{"distance", offsetof(ScreenSpaceReflections, distance)}}));
    RAWFRAME_TRY(kLaidOut(loaded.motionBlur.has_value(),
                          "rawframe.model.MotionBlur",
                          sizeof(MotionBlur),
                          {{"shutter", offsetof(MotionBlur, shutter)}}));
    RAWFRAME_TRY(kLaidOut(loaded.depthOfField.has_value(),
                          "rawframe.model.DepthOfField",
                          sizeof(DepthOfField),
                          {{"focus", offsetof(DepthOfField, focus)}, {"aperture", offsetof(DepthOfField, aperture)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.comings.empty(),
                          "rawframe.model.Coming",
                          sizeof(Coming),
                          {{"offsetX", offsetof(Coming, offsetX)},
                           {"offsetY", offsetof(Coming, offsetY)},
                           {"offsetZ", offsetof(Coming, offsetZ)},
                           {"yaw", offsetof(Coming, yaw)},
                           {"pitch", offsetof(Coming, pitch)},
                           {"fovY", offsetof(Coming, fovY)},
                           {"anchor", offsetof(Coming, anchor)},
                           {"roll", offsetof(Coming, roll)}}));
    RAWFRAME_TRY(kLaidOut(loaded.clearance.has_value(),
                          "rawframe.model.Clearance",
                          sizeof(Clearance),
                          {{"radius", offsetof(Clearance, radius)},
                           {"height", offsetof(Clearance, height)},
                           {"settle", offsetof(Clearance, settle)},
                           {"collisionClass", offsetof(Clearance, collisionClass)}}));
    RAWFRAME_TRY(kLaidOut(loaded.contactShadows.has_value(),
                          "rawframe.model.ContactShadows",
                          sizeof(ContactShadows),
                          {{"length", offsetof(ContactShadows, length)}}));
    RAWFRAME_TRY(kLaidOut(
        loaded.occlusion.has_value(),
        "rawframe.model.AmbientOcclusion",
        sizeof(AmbientOcclusion),
        {{"radius", offsetof(AmbientOcclusion, radius)}, {"intensity", offsetof(AmbientOcclusion, intensity)}}));
    RAWFRAME_TRY(kLaidOut(loaded.grading.has_value(),
                          "rawframe.model.Grading",
                          sizeof(Grading),
                          {{"slopeR", offsetof(Grading, slopeR)},
                           {"slopeG", offsetof(Grading, slopeG)},
                           {"slopeB", offsetof(Grading, slopeB)},
                           {"offsetR", offsetof(Grading, offsetR)},
                           {"offsetG", offsetof(Grading, offsetG)},
                           {"offsetB", offsetof(Grading, offsetB)},
                           {"powerR", offsetof(Grading, powerR)},
                           {"powerG", offsetof(Grading, powerG)},
                           {"powerB", offsetof(Grading, powerB)},
                           {"saturation", offsetof(Grading, saturation)},
                           {"contrast", offsetof(Grading, contrast)},
                           {"temperature", offsetof(Grading, temperature)},
                           {"tint", offsetof(Grading, tint)},
                           {"table", offsetof(Grading, table)}}));
    RAWFRAME_TRY(kLaidOut(loaded.sun.has_value(),
                          "rawframe.model.Sun",
                          sizeof(Sun),
                          {{"directionX", offsetof(Sun, directionX)},
                           {"directionY", offsetof(Sun, directionY)},
                           {"directionZ", offsetof(Sun, directionZ)},
                           {"illuminance", offsetof(Sun, illuminance)},
                           {"color", offsetof(Sun, color)},
                           {"angle", offsetof(Sun, angle)},
                           {"above", offsetof(Sun, above)}}));
    RAWFRAME_TRY(kLaidOut(loaded.sky.has_value(),
                          "rawframe.model.Sky",
                          sizeof(Sky),
                          {{"luminance", offsetof(Sky, luminance)},
                           {"color", offsetof(Sky, color)},
                           {"ground", offsetof(Sky, ground)},
                           {"environment", offsetof(Sky, environment)}}));
    RAWFRAME_TRY(kLaidOut(loaded.skyLight.has_value(),
                          "rawframe.model.SkyLight",
                          sizeof(SkyLight),
                          {{"share", offsetof(SkyLight, share)},
                           {"luminance", offsetof(SkyLight, luminance)},
                           {"above", offsetof(SkyLight, above)},
                           {"below", offsetof(SkyLight, below)}}));
    RAWFRAME_TRY(kLaidOut(loaded.skyChange.has_value(),
                          "rawframe.model.SkyChange",
                          sizeof(SkyChange),
                          {{"environment", offsetof(SkyChange, environment)}, {"share", offsetof(SkyChange, share)}}));
    RAWFRAME_TRY(kLaidOut(loaded.clearSky.has_value(),
                          "rawframe.model.ClearSky",
                          sizeof(ClearSky),
                          {{"haze", offsetof(ClearSky, haze)}}));
    RAWFRAME_TRY(kLaidOut(loaded.sunDisc.has_value(),
                          "rawframe.model.SunDisc",
                          sizeof(SunDisc),
                          {{"share", offsetof(SunDisc, share)},
                           {"halo", offsetof(SunDisc, halo)},
                           {"spread", offsetof(SunDisc, spread)}}));
    RAWFRAME_TRY(kLaidOut(loaded.sunShadows.has_value(),
                          "rawframe.model.SunShadows",
                          sizeof(SunShadows),
                          {{"distance", offsetof(SunShadows, distance)}, {"first", offsetof(SunShadows, first)}}));
    RAWFRAME_TRY(kLaidOut(loaded.stars.has_value(),
                          "rawframe.model.Stars",
                          sizeof(Stars),
                          {{"luminance", offsetof(Stars, luminance)},
                           {"twinkle", offsetof(Stars, twinkle)},
                           {"count", offsetof(Stars, count)}}));
    RAWFRAME_TRY(kLaidOut(loaded.clouds.has_value(),
                          "rawframe.model.Clouds",
                          sizeof(Clouds),
                          {{"cover", offsetof(Clouds, cover)},
                           {"streaks", offsetof(Clouds, streaks)},
                           {"size", offsetof(Clouds, size)},
                           {"height", offsetof(Clouds, height)},
                           {"windX", offsetof(Clouds, windX)},
                           {"windZ", offsetof(Clouds, windZ)},
                           {"bearing", offsetof(Clouds, bearing)},
                           {"sunlight", offsetof(Clouds, sunlight)},
                           {"color", offsetof(Clouds, color)}}));
    RAWFRAME_TRY(kLaidOut(loaded.fog.has_value(),
                          "rawframe.model.Fog",
                          sizeof(Fog),
                          {{"visibility", offsetof(Fog, visibility)},
                           {"depth", offsetof(Fog, depth)},
                           {"mist", offsetof(Fog, mist)},
                           {"mistDepth", offsetof(Fog, mistDepth)},
                           {"height", offsetof(Fog, height)},
                           {"start", offsetof(Fog, start)},
                           {"color", offsetof(Fog, color)},
                           {"glow", offsetof(Fog, glow)}}));
    RAWFRAME_TRY(kLaidOut(loaded.wind.has_value(),
                          "rawframe.model.Wind",
                          sizeof(Wind),
                          {{"velocityX", offsetof(Wind, velocityX)},
                           {"velocityZ", offsetof(Wind, velocityZ)},
                           {"gust", offsetof(Wind, gust)},
                           {"gustSize", offsetof(Wind, gustSize)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.windSources.empty(),
                          "rawframe.model.WindSource",
                          sizeof(WindSource),
                          {{"radius", offsetof(WindSource, radius)},
                           {"length", offsetof(WindSource, length)},
                           {"reach", offsetof(WindSource, reach)},
                           {"along", offsetof(WindSource, along)},
                           {"outward", offsetof(WindSource, outward)},
                           {"around", offsetof(WindSource, around)},
                           {"carry", offsetof(WindSource, carry)},
                           {"settle", offsetof(WindSource, settle)},
                           {"spread", offsetof(WindSource, spread)},
                           {"rough", offsetof(WindSource, rough)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.points.empty(),
                          "rawframe.model.PointLight",
                          sizeof(PointLight),
                          {{"lumens", offsetof(PointLight, lumens)},
                           {"range", offsetof(PointLight, range)},
                           {"color", offsetof(PointLight, color)},
                           {"shadows", offsetof(PointLight, shadows)},
                           {"radius", offsetof(PointLight, radius)},
                           {"drawn", offsetof(PointLight, drawn)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.spots.empty(),
                          "rawframe.model.SpotLight",
                          sizeof(SpotLight),
                          {{"lumens", offsetof(SpotLight, lumens)},
                           {"range", offsetof(SpotLight, range)},
                           {"inner", offsetof(SpotLight, inner)},
                           {"outer", offsetof(SpotLight, outer)},
                           {"color", offsetof(SpotLight, color)},
                           {"shadows", offsetof(SpotLight, shadows)},
                           {"radius", offsetof(SpotLight, radius)},
                           {"drawn", offsetof(SpotLight, drawn)}}));
    RAWFRAME_TRY(kLaidOut(loaded.mirror.has_value(),
                          "rawframe.model.Mirror",
                          sizeof(Mirror),
                          {{"resolution", offsetof(Mirror, resolution)},
                           {"reach", offsetof(Mirror, reach)},
                           {"smallest", offsetof(Mirror, smallest)},
                           {"withoutLayer", offsetof(Mirror, withoutLayer)},
                           {"waves", offsetof(Mirror, waves)},
                           {"priority", offsetof(Mirror, priority)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.probes.empty(),
                          "rawframe.model.ReflectionProbe",
                          sizeof(ReflectionProbe),
                          {{"halfX", offsetof(ReflectionProbe, halfX)},
                           {"halfY", offsetof(ReflectionProbe, halfY)},
                           {"halfZ", offsetof(ReflectionProbe, halfZ)},
                           {"intensity", offsetof(ReflectionProbe, intensity)},
                           {"priority", offsetof(ReflectionProbe, priority)},
                           {"environment", offsetof(ReflectionProbe, environment)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.decals.empty(),
                          "rawframe.model.Decal",
                          sizeof(Decal),
                          {{"halfX", offsetof(Decal, halfX)},
                           {"halfY", offsetof(Decal, halfY)},
                           {"halfZ", offsetof(Decal, halfZ)},
                           {"color", offsetof(Decal, color)},
                           {"texture", offsetof(Decal, texture)},
                           {"normal", offsetof(Decal, normal)},
                           {"roughness", offsetof(Decal, roughness)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.postProcesses.empty(),
                          "rawframe.model.PostProcess",
                          sizeof(PostProcess),
                          {{"material", offsetof(PostProcess, material)}, {"weight", offsetof(PostProcess, weight)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.covers.empty(),
                          "rawframe.model.Cover",
                          sizeof(Cover),
                          {{"cover", offsetof(Cover, cover)}, {"thinned", offsetof(Cover, thinned)}}));
    if (loaded.covers.empty()) {
        // Nothing asks where its splines are.
        loaded.splines.clear();
        loaded.splinePoints.clear();
    }
    RAWFRAME_TRY(kLaidOut(!loaded.splines.empty(), "rawframe.spline.Spline", sizeof(bool), {{"closed", 0}}));
    RAWFRAME_TRY(kLaidOut(!loaded.splinePoints.empty(),
                          "rawframe.spline.Point",
                          sizeof(SplinePoint),
                          {{"spline.slot", offsetof(SplinePoint, spline)},
                           {"spline.generation", offsetof(SplinePoint, spline) + sizeof(std::uint32_t)},
                           {"index", offsetof(SplinePoint, index)}}));
    RAWFRAME_TRY(
        kLaidOut(!loaded.stands.empty(), "rawframe.model.Stand", sizeof(Stand), {{"stand", offsetof(Stand, stand)}}));
    RAWFRAME_TRY(kLaidOut(!loaded.volumes.empty(),
                          "rawframe.model.LightVolume",
                          sizeof(LightVolume),
                          {{"volume", offsetof(LightVolume, volume)}}));
    for (const world_kest::GameVolumeResource& kVolume : game.volumes()) {
        SceneVolumeDocument document{.id = kVolume.id, .volume = nullptr};
        if (!kVolume.bytes.empty()) {
            auto read = light_volume::volumeFrom(std::as_bytes(std::span{kVolume.bytes}));
            if (!read.has_value()) {
                return std::unexpected<result::Error>{std::move(read).error().withContext("name", kVolume.path)};
            }
            document.volume = std::make_shared<const light_volume::Volume>(*std::move(read));
        }
        loaded.volumeDocuments.push_back(std::move(document));
    }
    for (const world_kest::GameStandResource& kStand : game.stands()) {
        auto read = [&kStand]() -> result::Result<stand::Packed> {
            if (kStand.cooked) {
                return stand::packedFrom(std::as_bytes(std::span{kStand.bytes}));
            }
            RAWFRAME_TRY_ASSIGN(const stand::Stand kParsed, stand::parseStand(kStand.bytes));
            return stand::packed(kParsed);
        }();
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", kStand.path)};
        }
        for (const stand::PackedKind& kKind : read->kinds) {
            for (const auto& [kMesh, kMaterialId] : stand::drawnBy(kKind)) {
                if (!drawable(kMesh, kMaterialId, game)) {
                    return std::unexpected<result::Error>{refuse(result::ErrorClass::InvalidArgument,
                                                                 RenderSceneError::BadStand,
                                                                 "a stand draws a mesh and a material the game has")
                                                              .error()
                                                              .withContext("stand", kStand.path)};
                }
            }
        }
        loaded.standDocuments.push_back(
            {.id = kStand.id, .stand = std::make_shared<const stand::Packed>(*std::move(read))});
    }
    for (const world_kest::GameCoverResource& kCover : game.covers()) {
        auto read = cover::parseCover(kCover.text);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", kCover.path)};
        }
        RAWFRAME_TRY(whole(*read, game).transform_error([&kCover](result::Error error) {
            return std::move(error).withContext("cover", kCover.path);
        }));
        loaded.coverDocuments.push_back(
            {.id = kCover.id, .cover = std::make_shared<const cover::Cover>(*std::move(read))});
    }
    // The particles' components as their own module reads them.
    for (const auto& [kDeclared, kType, kSize, kFields] :
         {std::tuple{
              !loaded.emitters.empty(), particles::kEmitterType, sizeof(ParticleEmitter), particles::emitterFields()},
          std::tuple{!loaded.trails.empty(), particles::kTrailType, sizeof(Trail), particles::trailFields()},
          std::tuple{!loaded.beams.empty(), particles::kBeamType, sizeof(Beam), particles::beamFields()},
          std::tuple{
              !loaded.effects.empty(), particles::kVfxType, sizeof(particles::VfxPlayer), particles::vfxFields()}}) {
        if (kDeclared && !world_kest::laidOutAs(program, kType, kSize, kFields)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          RenderSceneError::BadComponents,
                          "the program lays out a rawframe.model type otherwise than this engine reads it");
        }
    }
    for (const world_kest::GameVfxResource& kEffect : game.vfx()) {
        loaded.documents.emplace(kEffect.id, kEffect.document);
    }
    // A game may have one large ground, or many small ones: shared either way.
    loaded.meshes.resize(game.meshes().size());
    RAWFRAME_TRY(execution::share(helpers, loaded.meshes.size(), [&](std::size_t at) -> result::Status {
        const physics3d::BodyMesh& kMesh = game.meshes()[at];
        SceneMesh& made = loaded.meshes[at];
        made = SceneMesh{.id = kMesh.id, .mesh = nullptr, .bounded = nullptr, .ground = kMesh.ground, .cut = nullptr};
        if (kMesh.mesh != nullptr && !kMesh.mesh->positions.empty()) {
            Bounded kept = bounded(kMesh.mesh);
            kept.shared->readable = game.meshesReadable() && helpers.executor != nullptr;
            made.bounded = std::make_shared<const Bounded>(std::move(kept));
        }
        if (made.ground != nullptr) {
            RAWFRAME_TRY_ASSIGN(made.cut, cutOf(*made.ground, helpers));
        }
        return {};
    }));
    return loaded;
}

} // namespace rawframe::render_scene
