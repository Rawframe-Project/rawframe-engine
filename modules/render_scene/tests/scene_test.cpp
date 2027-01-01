// The scene's CPU half: the engine's meshes are valid, closed, and face
// out; a model is placed relative to the eye as its pose and scale put it,
// even far from the origin; the projection is reversed-Z with no far
// plane; what is off the view, draws nothing, is malformed, or names an
// unknown mesh is left out and counted; models draw in the order of their
// meshes, then entities, and the limit leaves out a suffix of it; the sun
// and sky light in linear physical units, with what the sky gives and the
// sun's disc as the game asks; a model's material is found by
// its identity, read again in place of those it was made with,
// and translucent ones come last; an emitter emits the way
// its pose turns it, placed relative to the eye, and what a frame not
// drawn burst the next does; and a game's scene loads against its program. A camera's effects are camera_test's, the
// other lights' lights_test's.

#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/errors.h"
#include "rawframe/render_scene/game_scene.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/test/test.h"
#include "scene_rig.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::render_scene;
using namespace rawframe::render_scene::test_rig;

namespace {

/// The volume a closed mesh encloses: positive when its triangles face out.
float volumeOf(const mesh::Mesh& made) {
    float volume = 0;
    for (std::size_t index = 0; index + 2 < made.indices.size(); index += 3) {
        const mesh::Vector3& kA = made.positions[made.indices[index]];
        const mesh::Vector3& kB = made.positions[made.indices[index + 1]];
        const mesh::Vector3& kC = made.positions[made.indices[index + 2]];
        volume += ((kA[0] * ((kB[1] * kC[2]) - (kB[2] * kC[1]))) - (kA[1] * ((kB[0] * kC[2]) - (kB[2] * kC[0]))) +
                   (kA[2] * ((kB[0] * kC[1]) - (kB[1] * kC[0])))) /
                  6;
    }
    return volume;
}

} // namespace

RAWFRAME_TEST(TheEnginesMeshesAreClosedAndFaceOut) {
    constexpr float kPi = std::numbers::pi_v<float>;
    // Each one's volume: a polygon of 32 sides holds a little less than its
    // circle.
    const std::vector<std::pair<std::uint64_t, float>> kVolumes = {
        {kBox, 8}, {kSphere, 4 * kPi / 3}, {kCylinder, 2 * kPi}, {kCapsule, (4 * kPi / 3) + (2 * kPi)}};
    for (const auto& [kId, kVolume] : kVolumes) {
        const auto kMesh = engineMesh(kId);
        RAWFRAME_EXPECT(kMesh != nullptr && mesh::validate(*kMesh).has_value());
        if (kMesh == nullptr) {
            continue;
        }
        const float kHeld = volumeOf(*kMesh);
        RAWFRAME_EXPECT(kHeld > 0.97F * kVolume && kHeld <= kVolume * 1.0001F);
        // Every normal is a unit, and none points inward.
        for (std::size_t vertex = 0; vertex < kMesh->positions.size(); ++vertex) {
            const mesh::Vector3 kNormal = mesh::normalOf(kMesh->shading[vertex]);
            const mesh::Vector3& kAt = kMesh->positions[vertex];
            RAWFRAME_EXPECT(near((kNormal[0] * kNormal[0]) + (kNormal[1] * kNormal[1]) + (kNormal[2] * kNormal[2]), 1));
            RAWFRAME_EXPECT((kNormal[0] * kAt[0]) + (kNormal[1] * kAt[1]) + (kNormal[2] * kAt[2]) > 0);
        }
    }
    RAWFRAME_EXPECT(engineMesh(kRock) == nullptr);
    // Each is made anew: nothing is kept between calls.
    RAWFRAME_EXPECT(engineMesh(kBox) != engineMesh(kBox) && *engineMesh(kBox) == *engineMesh(kBox));
}

RAWFRAME_TEST(TheEnginesGridIsAFlatSquareFacingUp) {
    // For a surface its material moves: every vertex on the square
    // of half sides one, a cell a 128th of its side, every face up.
    const auto kGridMesh = engineMesh(kGrid);
    RAWFRAME_EXPECT(kGridMesh != nullptr && mesh::validate(*kGridMesh).has_value());
    if (kGridMesh == nullptr) {
        return;
    }
    constexpr std::size_t kAcross = kGridCells + 1;
    RAWFRAME_EXPECT(kGridMesh->positions.size() == kAcross * kAcross &&
                    kGridMesh->indices.size() == 6 * std::size_t{kGridCells} * kGridCells);
    for (std::size_t vertex = 0; vertex < kGridMesh->positions.size(); ++vertex) {
        const mesh::Vector3& kAt = kGridMesh->positions[vertex];
        RAWFRAME_EXPECT(kAt[1] == 0 && std::abs(kAt[0]) <= 1 && std::abs(kAt[2]) <= 1 &&
                        (mesh::normalOf(kGridMesh->shading[vertex]) == mesh::Vector3{0, 1, 0}));
    }
    RAWFRAME_EXPECT((kGridMesh->positions.front() == mesh::Vector3{-1, 0, -1}) &&
                    (kGridMesh->positions.back() == mesh::Vector3{1, 0, 1}));
    for (std::size_t at = 0; at + 2 < kGridMesh->indices.size(); at += 3) {
        const mesh::Vector3& kA = kGridMesh->positions[kGridMesh->indices[at]];
        const mesh::Vector3& kB = kGridMesh->positions[kGridMesh->indices[at + 1]];
        const mesh::Vector3& kC = kGridMesh->positions[kGridMesh->indices[at + 2]];
        // The face's normal's height: (B - A) x (C - A), its y.
        const float kUp = ((kB[2] - kA[2]) * (kC[0] - kA[0])) - ((kB[0] - kA[0]) * (kC[2] - kA[2]));
        RAWFRAME_EXPECT(kUp > 0);
    }
}

RAWFRAME_TEST(AFrameShowsThePresentedWorldsTimeAndTheOneBefore) {
    // What a material moving its vertices reads: the time a scene
    // was told, and the one its frame before showed; the eye's place.
    Rig rig;
    rig.scene->shownAt(2.5);
    const SceneFrame& kFirst = rig.frame({.eye = {4, 5, 6}});
    RAWFRAME_EXPECT(kFirst.time == (std::array<double, 2>{2.5, 2.5}) && kFirst.eye == (std::array<double, 3>{4, 5, 6}));
    rig.scene->shownAt(2.75);
    const SceneFrame& kNext = rig.frame({});
    RAWFRAME_EXPECT(kNext.time == (std::array<double, 2>{2.75, 2.5}));
    rig.scene->shownAt(std::numeric_limits<double>::quiet_NaN());
    RAWFRAME_EXPECT(rig.frame({}).time == (std::array<double, 2>{0, 2.75}));
}

RAWFRAME_TEST(AFrameIsDrawnInTheWindItsWorldNames) {
    // None until an entity names one; then as it says. The frame has the wind
    // the scene was given, and the one its frame before was drawn in.
    Rig rig;
    static_cast<void>(rig.frame({}));
    RAWFRAME_EXPECT(!rig.scene->extractedWind().has_value());
    const world::EntityHandle kEntity = *rig.world.create();
    Wind named{.velocityX = 3, .velocityZ = -4, .gust = 0.25F, .gustSize = 32};
    RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kWindId), &named).has_value());
    static_cast<void>(rig.frame({}));
    const std::optional<Wind>& kSeen = rig.scene->extractedWind();
    RAWFRAME_EXPECT(kSeen.has_value() && kSeen->velocityX == 3 && kSeen->velocityZ == -4 && kSeen->gust == 0.25F &&
                    kSeen->gustSize == 32);
    // A source goes as fast as the World says, as a rule is told.
    WindSource coach{.radius = 1, .reach = 4, .carry = 0.5F};
    physics3d::Pose3D at{.x = 7, .qw = 1};
    physics3d::Velocity3D goes{.z = -18};
    RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kSourceId), &coach).has_value());
    RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), at).has_value());
    RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Velocity3D>(), goes).has_value());
    static_cast<void>(rig.frame({}));
    RAWFRAME_EXPECT(rig.scene->extractedSources().size() == 1 && rig.scene->extractedSources()[0].velocity[2] == -18);
    const SceneWind kFirst = windFrom(named, 1);
    const SceneWind kNext = windAfter(kFirst, named, 1);
    Rig other;
    other.scene->blow(kFirst);
    RAWFRAME_EXPECT((other.frame({}).wind == std::array<SceneWind, 2>{kFirst, kFirst}));
    other.scene->blow(kNext);
    RAWFRAME_EXPECT((other.frame({}).wind == std::array<SceneWind, 2>{kNext, kFirst}));
}

RAWFRAME_TEST(AModelIsPlacedRelativeToTheEye) {
    Rig rig;
    // A quarter turn about +Y, far from the origin: a box two meters long
    // along X, three meters ahead of an eye just as far out.
    const float kHalf = std::sqrt(0.5F);
    const world::EntityHandle kBoxed =
        rig.spawn(Model{.mesh = kBox, .scaleX = 2, .scaleY = 1, .scaleZ = 0.5F, .color = 0xFF0000FF},
                  physics3d::Pose3D{.x = 1e7, .y = 1, .z = -1e7 - 3, .qy = kHalf, .qw = kHalf});
    const SceneFrame& kFrame = rig.frame({.eye = {1e7, 1, -1e7}});
    RAWFRAME_EXPECT(kFrame.drawn == 1 && kFrame.draws.size() == 1);
    if (kFrame.draws.size() != 1) {
        return;
    }
    const SceneDraw& kDraw = kFrame.draws[0];
    RAWFRAME_EXPECT(kDraw.mesh == kBox && kDraw.entity == kBoxed);
    // Its X, turned, lies along -Z; its Z along +X.
    RAWFRAME_EXPECT(near(kDraw.model[0], 0) && near(kDraw.model[2], -2) && near(kDraw.model[8], 0.5F) &&
                    near(kDraw.model[5], 1) && near(kDraw.model[10], 0));
    RAWFRAME_EXPECT(near(kDraw.model[12], 0) && near(kDraw.model[13], 0) && near(kDraw.model[14], -3) &&
                    kDraw.model[15] == 1);
    // sRGB red is linear red.
    RAWFRAME_EXPECT(near(kDraw.color[0], 1) && near(kDraw.color[1], 0) && near(kDraw.color[3], 1));
    // No pose: at the origin, unturned.
    Rig unposed;
    unposed.spawn(Model{.mesh = kSphere}, std::nullopt);
    const SceneFrame& kUnposed = unposed.frame({.eye = {0, 0, 5}});
    RAWFRAME_EXPECT(kUnposed.draws.size() == 1 && near(kUnposed.draws[0].model[0], 1) &&
                    near(kUnposed.draws[0].model[14], -5));
}

RAWFRAME_TEST(TheProjectionIsReversedZWithNoFarPlane) {
    Rig rig;
    const SceneFrame& kFrame = rig.frame({.fovY = std::numbers::pi_v<float> / 2, .near = 0.5F, .aspect = 2});
    const Matrix& kP = kFrame.projection;
    // A point ahead at distance d: depth near / d, one at the near plane,
    // toward nought far away, never below.
    for (const float kDistance : {0.5F, 1.0F, 1000.0F, 1e9F}) {
        const float kZ = (kP[10] * -kDistance) + kP[14];
        const float kW = (kP[11] * -kDistance) + kP[15];
        RAWFRAME_EXPECT(kW > 0 && near(kZ / kW, 0.5F / kDistance) && kZ / kW > 0);
    }
    // A quarter turn's field: the top edge at one; the width twice that.
    RAWFRAME_EXPECT(near(kP[5], 1) && near(kP[0], 0.5F));
    // Looking along -Z from nought yaw: the World's axes are the eye's.
    RAWFRAME_EXPECT(near(kFrame.view[0], 1) && near(kFrame.view[5], 1) && near(kFrame.view[10], 1));
    // A quarter turn of yaw looks along -X: -X is ahead, -Z to the left.
    const SceneFrame& kTurned = rig.frame({.yaw = std::numbers::pi_v<float> / 2});
    RAWFRAME_EXPECT(near(kTurned.view[2], 1) && near(kTurned.view[8], -1) && near(kTurned.view[0], 0));
}

RAWFRAME_TEST(WhatCannotBeSeenIsLeftOutAndCounted) {
    Rig rig;
    const auto kAt = [](double x, double y, double z) {
        return physics3d::Pose3D{.x = x, .y = y, .z = z, .qw = 1};
    };
    rig.spawn(Model{.mesh = kBox}, kAt(0, 0, -10));
    // Behind, off to the side, and beyond the top, each by more than its
    // size; and one just past the side, whose corner is still in view.
    rig.spawn(Model{.mesh = kBox}, kAt(0, 0, 10));
    rig.spawn(Model{.mesh = kBox}, kAt(40, 0, -10));
    rig.spawn(Model{.mesh = kBox}, kAt(0, 20, -10));
    rig.spawn(Model{.mesh = kBox}, kAt(18.5, 0, -10));
    // Nearer than the near plane, whole.
    rig.spawn(Model{.mesh = kSphere, .scaleX = 0.01F, .scaleY = 0.01F, .scaleZ = 0.01F}, kAt(0, 0, -0.05));
    // Drawing nothing: mesh nought, alpha nought, a scale of nought.
    rig.spawn(Model{.mesh = 0}, kAt(0, 0, -10));
    rig.spawn(Model{.mesh = kBox, .color = 0xFFFFFF00}, kAt(0, 0, -10));
    rig.spawn(Model{.mesh = kBox, .scaleY = 0}, kAt(0, 0, -10));
    rig.spawn(Model{.mesh = kBox, .scaleX = std::nanf("")}, kAt(0, 0, -10));
    rig.spawn(Model{.mesh = kBox}, physics3d::Pose3D{.x = std::numeric_limits<double>::infinity(), .qw = 1});
    rig.spawn(Model{.mesh = 0xdead}, kAt(0, 0, -10));
    rig.spawn(Model{.mesh = kCylinder, .scaleX = 0}, kAt(0, 0, -10));
    // Wider than tall (16:9): at 10 meters ahead, the side is about 17.8
    // meters out.
    const SceneFrame& kFrame = rig.frame({.fovY = std::numbers::pi_v<float> / 2});
    RAWFRAME_EXPECT(kFrame.drawn == 2 && kFrame.culled == 4 && kFrame.hidden == 4 && kFrame.malformed == 2 &&
                    kFrame.unknownMeshes == 1);
    // The one without a mesh is counted and left in the World.
    RAWFRAME_EXPECT(rig.scene->extracted().size() == 12);
    // What each mesh is held for, once: the boxes by the largest in view, the
    // sphere out of view, the cylinder that would draw nothing after both.
    const auto kNamed = [&kFrame](std::uint64_t mesh) {
        const auto kFound = std::ranges::find(kFrame.named, mesh, &SceneNamed::mesh);
        return kFound != kFrame.named.end() ? *kFound : SceneNamed{};
    };
    RAWFRAME_EXPECT(kFrame.named.size() == 3 && kNamed(kBox).why == NamedFor::View && kNamed(kBox).size > 0);
    RAWFRAME_EXPECT(kNamed(kSphere).mesh == kSphere && kNamed(kSphere).why == NamedFor::World &&
                    kNamed(kSphere).size > 0);
    RAWFRAME_EXPECT(kNamed(kCylinder).mesh == kCylinder && kNamed(kCylinder).why == NamedFor::World &&
                    kNamed(kCylinder).size == 0);
    // A camera that sees nothing culls all.
    const SceneFrame& kBlind = rig.frame({.fovY = 0});
    RAWFRAME_EXPECT(kBlind.drawn == 0 && kBlind.culled == 6);
    const SceneFrame& kNotANumber = rig.frame({.eye = {std::nan(""), 0, 0}});
    RAWFRAME_EXPECT(kNotANumber.drawn == 0 && kNotANumber.culled == 6 && std::isfinite(kNotANumber.view[0]));
}

RAWFRAME_TEST(AViewToComeNamesWhatItWouldDraw) {
    Rig rig;
    const auto kAt = [](double x, double z) {
        return physics3d::Pose3D{.x = x, .z = z, .qw = 1};
    };
    // All behind the eye: one before the view to come, one behind that near
    // enough to cast into it, and one farther behind.
    rig.spawn(Model{.mesh = kSphere}, kAt(900, 1000));
    const world::EntityHandle kNear = rig.spawn(Model{.mesh = kRock}, kAt(1005, 1000));
    rig.spawn(Model{.mesh = kBox}, kAt(3000, 1000));
    // And three that draw nothing yet, which the view to come may show.
    rig.spawn(Model{.mesh = kCylinder, .scaleX = 0, .scaleY = 0, .scaleZ = 0}, kAt(700, 1000));
    rig.spawn(Model{.mesh = kCapsule, .color = 0xFFFFFF00}, kAt(600, 1000));
    const world::EntityHandle kHidden = rig.spawn(Model{.mesh = kGrid}, kAt(650, 1000));
    Casting hidden{.kind = 3};
    RAWFRAME_EXPECT(rig.world.insertErased(kHidden, *rig.schema->find(kCastingId), &hidden).has_value());
    const auto kWhy = [&rig](std::uint64_t mesh) {
        const SceneFrame& kFrame = rig.frame({.fovY = 1});
        const auto kFound = std::ranges::find(kFrame.named, mesh, &SceneNamed::mesh);
        return kFound != kFrame.named.end() ? kFound->why : NamedFor::View;
    };
    RAWFRAME_EXPECT(kWhy(kSphere) == NamedFor::World);
    // From its entity's pose, a quarter turn to the left, along -X.
    const world::EntityHandle kEntity = *rig.world.create();
    Coming coming{.offsetX = 100, .yaw = std::numbers::pi_v<float> / 2, .fovY = 1};
    RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kComingId), &coming).has_value());
    RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), kAt(900, 1000)).has_value());
    RAWFRAME_EXPECT(kWhy(kSphere) == NamedFor::Coming && kWhy(kRock) == NamedFor::Coming &&
                    kWhy(kBox) == NamedFor::World);
    RAWFRAME_EXPECT(kWhy(kCylinder) == NamedFor::Coming && kWhy(kCapsule) == NamedFor::Coming &&
                    kWhy(kGrid) == NamedFor::Coming);
    // The picture of a room it shows is told, and not that of one it does not.
    for (const auto& [kPicture, kX] : {std::pair<std::uint64_t, double>{0x77, 880}, {0x78, 3000}}) {
        ReflectionProbe probe{.halfX = 1, .halfY = 1, .halfZ = 1, .intensity = 1, .environment = kPicture};
        const world::EntityHandle kRoom = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kRoom, *rig.schema->find(kProbeId), &probe).has_value() &&
                        rig.world.insert(kRoom, *rig.schema->key<physics3d::Pose3D>(), kAt(kX, 1000)).has_value());
    }
    const SceneFrame& kFrame = rig.frame({.fovY = 1});
    RAWFRAME_EXPECT(kFrame.probes.empty() && kFrame.comingRooms == std::vector<std::uint64_t>{0x77});
    // One that casts nothing does not cast into it.
    Casting nothing{.kind = 1};
    RAWFRAME_EXPECT(rig.world.insertErased(kNear, *rig.schema->find(kCastingId), &nothing).has_value());
    RAWFRAME_EXPECT(kWhy(kRock) == NamedFor::World);
    // One of no field of view is none.
    static_cast<Coming*>(rig.world.writeErased(kEntity, *rig.schema->find(kComingId)))->fovY = 0;
    RAWFRAME_EXPECT(kWhy(kSphere) == NamedFor::World);
}

RAWFRAME_TEST(ModelsDrawInTheOrderOfTheirMeshesThenEntities) {
    Rig rig{SceneLimits{.maximumModels = 3}};
    const physics3d::Pose3D kAhead{.z = -10, .qw = 1};
    const world::EntityHandle kFirst = rig.spawn(Model{.mesh = kSphere}, kAhead);
    const world::EntityHandle kSecond = rig.spawn(Model{.mesh = kRock}, kAhead);
    const world::EntityHandle kThird = rig.spawn(Model{.mesh = kSphere}, kAhead);
    // An entity shows one model of each component.
    Model hat{.mesh = kRock};
    RAWFRAME_EXPECT(rig.world.insertErased(kSecond, *rig.schema->find(kHatId), &hat).has_value());
    const SceneFrame& kFrame = rig.frame({});
    // The rock's identity is the smallest; the sphere's below the box's.
    RAWFRAME_EXPECT(kFrame.draws.size() == 3 && kFrame.drawn == 3 && kFrame.overLimit == 1);
    if (kFrame.draws.size() == 3) {
        RAWFRAME_EXPECT(kFrame.draws[0].entity == kSecond && kFrame.draws[1].entity == kSecond &&
                        kFrame.draws[2].entity == kFirst);
    }
    // The one past the limit is the last in the order.
    Rig all;
    all.spawn(Model{.mesh = kSphere}, kAhead);
    RAWFRAME_EXPECT(all.frame({}).drawn == 1);
    (void)kThird;
}

RAWFRAME_TEST(AFogIsMadeSound) {
    // A fiftieth is left after the visibility; the eye is above its height.
    const SceneAir kHaze = airOf(Fog{.visibility = 2000, .depth = 400, .height = 30, .start = 10, .glow = 2}, 130);
    RAWFRAME_EXPECT(kHaze.enabled && std::abs(std::exp(-kHaze.extinction[0] * 2000) - 0.02F) < 1e-4F);
    RAWFRAME_EXPECT(kHaze.extinction[1] == 0 && kHaze.thinning[0] == 1.0F / 400 && kHaze.above == 100);
    RAWFRAME_EXPECT(kHaze.start == 10 && kHaze.glow == 0.95F);
    // Nothing to see through: neither layer, none asked, or not numbers.
    const float kNan = std::numeric_limits<float>::quiet_NaN();
    RAWFRAME_EXPECT(!airOf(std::nullopt, 0).enabled && !airOf(Fog{.depth = 10}, 0).enabled);
    RAWFRAME_EXPECT(airOf(Fog{.visibility = kNan, .mist = -4}, 0) == SceneAir{});
    const SceneAir kOdd = airOf(Fog{.mist = 50, .mistDepth = kNan, .height = kNan, .start = kNan, .glow = kNan}, 1);
    RAWFRAME_EXPECT(kOdd.enabled && kOdd.thinning[1] == 0 && kOdd.above == 1 && kOdd.start == 0 && kOdd.glow == 0);
    // A height past any World's is kept where the shaders can count with it.
    RAWFRAME_EXPECT(airOf(Fog{.visibility = 9, .height = -3e38F}, 0).above == 1e6F);
    RAWFRAME_EXPECT(airOf(Fog{.visibility = 9, .height = 3e38F}, 0).above == -1e6F);
}

RAWFRAME_TEST(TheSunAndSkyLightInPhysicalUnits) {
    Rig rig;
    // Without them: a sun at noon, from above, and a clear blue sky.
    const SceneFrame& kDefault = rig.frame({});
    RAWFRAME_EXPECT(near(kDefault.lights.sun[0], 100000, 1) &&
                    near(kDefault.lights.sky[2], 5000 * std::pow((0xEB / 255.0F + 0.055F) / 1.055F, 2.4F), 0.5F) &&
                    kDefault.lights.sky[0] < kDefault.lights.sky[2] && kDefault.lights.toSun[1] > 0.8F);
    // The default sun is the Sun's size, half a degree.
    RAWFRAME_EXPECT(near(kDefault.lights.sunWidth, 0.0093F, 0.0001F));
    // The default ground gives back a fifth of the sun's light at its
    // height and the sky's.
    const float kFifth = std::pow((0x7C / 255.0F + 0.055F) / 1.055F, 2.4F);
    RAWFRAME_EXPECT(
        near(kDefault.lights.ground[0],
             kFifth * ((100000 * kDefault.lights.toSun[1] / std::numbers::pi_v<float>)+kDefault.lights.sky[0]),
             1));
    const world::EntityHandle kLight = *rig.world.create();
    Sun sun{
        .directionX = 0, .directionY = -2, .directionZ = 0, .illuminance = 1000, .color = 0x808080FF, .angle = 0.2F};
    Sky sky{.luminance = 10, .color = 0x0000FFFF};
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &sun).has_value());
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSkyId), &sky).has_value());
    const SceneFrame& kLit = rig.frame({});
    // sRGB 0x80 is about 0.216 linear.
    RAWFRAME_EXPECT(near(kLit.lights.toSun[1], 1) && near(kLit.lights.sun[0], 215.86F, 0.1F) &&
                    near(kLit.lights.sky[0], 0) && near(kLit.lights.sky[2], 10));
    // Its width is twice the tangent of half its angle.
    RAWFRAME_EXPECT(near(kLit.lights.sunWidth, 2 * std::tan(0.1F), 0.0001F) &&
                    kLit.lights.sunAbove == (std::array<float, 3>{}));
    // A ground giving back nothing is black below the horizon.
    RAWFRAME_EXPECT(kLit.lights.ground == (std::array<float, 3>{0, 0, 0}));
    sky.ground = 0xFFFFFFFF;
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSkyId), &sky).has_value());
    const SceneFrame& kWhite = rig.frame({});
    RAWFRAME_EXPECT(near(kWhite.lights.ground[2], (215.86F / std::numbers::pi_v<float>)+10, 0.1F));
    // The sky's picture is named through to the frame; none without.
    RAWFRAME_EXPECT(kWhite.lights.environment == 0);
    sky.environment = 0x5eed5eed5eed5eedULL;
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSkyId), &sky).has_value());
    RAWFRAME_EXPECT(rig.frame({}).lights.environment == 0x5eed5eed5eed5eedULL);
    // A sun not finite gives no light rather than a poisoned frame.
    Sun broken{.illuminance = std::numeric_limits<float>::infinity(), .above = std::numeric_limits<float>::infinity()};
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &broken).has_value());
    RAWFRAME_EXPECT(rig.frame({}).lights.sun[0] == 0 && rig.frame({}).lights.sunAbove == (std::array<float, 3>{}));
    // One named above the air comes to the ground as a clear day lets it, whatever its
    // illuminance says: within a tenth of what the daylight engineers of North America
    // measured, 127,500 lux times e to the -0.21 for each air mass (Kasten and Young's),
    // and the redder the lower. Its color is the color above. None is left once it is down.
    SunDisc disc{.share = 1, .halo = 500, .spread = 0.02F};
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunDiscId), &disc).has_value());
    for (const auto& [kDegrees, kMass] :
         {std::pair{60.0F, 1.154F}, {30.0F, 1.994F}, {15.0F, 3.813F}, {5.0F, 10.31F}, {1.2F, 24.65F}}) {
        const float kTurn = kDegrees * 0.0174533F;
        sun = Sun{.directionX = -std::cos(kTurn), .directionY = -std::sin(kTurn), .illuminance = 7, .above = 127500};
        RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &sun).has_value());
        const SceneLights kLights = rig.frame({}).lights;
        const std::array<float, 3> kGround = kLights.sun;
        const float kLux = (0.2126F * kGround[0]) + (0.7152F * kGround[1]) + (0.0722F * kGround[2]);
        std::printf("%.1f degrees: %.0f lux\n", kDegrees, kLux);
        RAWFRAME_EXPECT(std::abs((kLux / (127500 * std::exp(-0.21F * kMass))) - 1) < 0.1F && kGround[0] > kGround[1] &&
                        kGround[1] > kGround[2]);
        // The game's glow round the disc comes through the same air.
        RAWFRAME_EXPECT(near(kLights.halo[0] / 500, kGround[0] / 127500, 0.0001F) &&
                        near(kLights.halo[2] / 500, kGround[2] / 127500, 0.0001F));
    }
    sun.color = 0x00FF00FF;
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &sun).has_value());
    const SceneLights kGreen = rig.frame({}).lights;
    RAWFRAME_EXPECT(kGreen.sun[0] == 0 && kGreen.sun[1] > 0 && kGreen.sunAbove == (std::array<float, 3>{0, 127500, 0}));
    sun.directionY = 0.0873F;
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &sun).has_value());
    const SceneLights kSet = rig.frame({}).lights;
    RAWFRAME_EXPECT(kSet.sun == (std::array<float, 3>{}) && kSet.halo == (std::array<float, 3>{}));
    // A sun's angle is held to twenty degrees, and one not finite is a point.
    broken = Sun{.illuminance = 1, .angle = 3};
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &broken).has_value());
    RAWFRAME_EXPECT(near(rig.frame({}).lights.sunWidth, 2 * std::tan(0.175F), 0.0001F));
    broken.angle = std::numeric_limits<float>::quiet_NaN();
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &broken).has_value());
    RAWFRAME_EXPECT(rig.frame({}).lights.sunWidth == 0);
}

RAWFRAME_TEST(AClearSkyIsAsBrightAsOneIsMeasured) {
    Rig rig;
    const world::EntityHandle kLight = *rig.world.create();
    ClearSky clear{.haze = 0.1F};
    Sky sky{.luminance = 0, .ground = 0x7C7C7CFF};
    Sun sun{.above = 127500};
    const auto kUnder = [&](float degrees) -> const SceneLights& {
        const float kTurn = degrees * 0.0174533F;
        sun.directionX = -std::cos(kTurn);
        sun.directionY = -std::sin(kTurn);
        RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &sun).has_value() &&
                        rig.world.insertErased(kLight, *rig.schema->find(kSkyId), &sky).has_value() &&
                        rig.world.insertErased(kLight, *rig.schema->find(kClearSkyId), &clear).has_value());
        return rig.frame({}).lights;
    };
    // What level ground has of a clear sky, as daylight engineers give it on the mean of
    // many (the IESNA's method): 800 lux and 15,500 by the root of the sine of its height.
    for (const float kDegrees : {60.0F, 30.0F, 10.0F, 0.0F}) {
        const SceneLights& kLights = kUnder(kDegrees);
        const float kLux = std::numbers::pi_v<float> *
                           ((0.2126F * kLights.sky[0]) + (0.7152F * kLights.sky[1]) + (0.0722F * kLights.sky[2]));
        const float kGiven = 800 + (15500 * std::sqrt(std::sin(kDegrees * 0.0174533F)));
        std::printf("%.0f degrees: %.0f lux of sky, by the rule %.0f\n", kDegrees, kLux, kGiven);
        RAWFRAME_EXPECT(kLights.clear.has_value() && std::abs((kLux / kGiven) - 1) < 0.16F);
        // Blue overhead, and red low toward a sun on the horizon.
        const std::array<float, 3> kOver = seenIn(*kLights.clear, {0, 1, 0});
        const std::array<float, 3> kLow = seenIn(*kLights.clear, {0.9998F, 0.02F, 0});
        RAWFRAME_EXPECT(kOver[2] * kLights.sky[2] > 1.5F * kOver[0] * kLights.sky[0]);
        RAWFRAME_EXPECT(kDegrees > 0 || kLow[0] * kLights.sky[0] > 3 * kLow[2] * kLights.sky[2]);
    }
    // Night: what the sky has of its own, all over it, and next to nothing of the sun.
    sky.luminance = 2;
    const SceneLights& kNight = kUnder(-25);
    RAWFRAME_EXPECT(kNight.clear.has_value() && near(kNight.sky[1], 2, 0.01F) &&
                    near(seenIn(*kNight.clear, {0, 1, 0})[1], 1, 0.01F));
    // From one frame to the next a dusk of ten minutes a day has no step, and an
    // hour's jump is there at once.
    float before = 0;
    for (float degrees = 1; degrees > -6; degrees -= 0.01F) {
        const float kNow = kUnder(degrees).sky[1];
        RAWFRAME_EXPECT(before == 0 || (kNow < before && kNow > 0.97F * before));
        before = kNow;
    }
    const float kThere = kUnder(40).sky[1];
    RAWFRAME_EXPECT(kThere == kUnder(40).sky[1] && kThere > 2000);
    // A haze that is asked for and given up again is let go of: the next one comes by itself.
    SkyKeeper keeper;
    const std::array<float, 3> kUp{0.8F, 0.6F, 0};
    for (const float kHaze : {0.1F, 0.3F, 0.1F, 0.6F}) {
        float last = 0;
        for (int frame = 0; frame < (kHaze == 0.3F ? 1 : 2000) && last != kHaze; ++frame) {
            last = keeper.about(kHaze, kUp).haze;
            RAWFRAME_EXPECT(last != 0.3F);
        }
        RAWFRAME_EXPECT(last == kHaze || kHaze == 0.3F);
    }
    // Under a closed cover the ground is its albedo of what comes through, and the picture
    // has it beside that, for the surfaces that take its light. With no Sky the sky has
    // no light of its own, and a usual ground.
    Clouds clouds{.cover = 1, .size = 500, .height = 1000, .sunlight = 1};
    sky.luminance = 0;
    const SceneLights kOpen = kUnder(60);
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kCloudsId), &clouds).has_value() &&
                    rig.world.removeErased(kLight, *rig.schema->find(kSkyId)).has_value());
    const SceneLights kClosed = rig.frame({}).lights;
    RAWFRAME_EXPECT(kClosed.clear.has_value() && kClosed.sunThrough == 0 && kClosed.sky == kOpen.sky);
    const float kLeft = (kClosed.sky[1] * kClosed.skyThrough) + kClosed.clouds[1];
    std::printf("land of %.3f beside the sky, under clouds %.3f\n", kOpen.clear->ground[1], kClosed.clear->ground[1]);
    RAWFRAME_EXPECT(near(kClosed.clear->ground[1], 0.2016F, 0.001F) &&
                    near(kClosed.ground[1], 0.2016F * kLeft, 0.001F * kLeft));
    RAWFRAME_EXPECT(rig.world.removeErased(kLight, *rig.schema->find(kCloudsId)).has_value());
    // A picture that is named has the sky, and a sun without light above the air none.
    sky.environment = 0xe7e;
    RAWFRAME_EXPECT(!kUnder(40).clear.has_value());
    sky.environment = 0;
    sun.above = 0;
    RAWFRAME_EXPECT(!kUnder(40).clear.has_value());
    sun.above = 127500;
    clear.haze = std::numeric_limits<float>::quiet_NaN();
    for (int frame = 0; frame < 200; ++frame) {
        RAWFRAME_EXPECT(std::isfinite(kUnder(40).sky[0]));
    }
}

RAWFRAME_TEST(WhatTheSkyGivesAndTheSunsDiscAreTheGames) {
    Rig rig;
    // Without them, all of the sky's light, nothing besides, and no disc.
    const SceneLights kBare = rig.frame({}).lights;
    const std::array<float, 3> kNone{0, 0, 0};
    RAWFRAME_EXPECT(kBare.skyShare == 1 && kBare.above == kNone && kBare.below == kNone && kBare.disc == kNone &&
                    kBare.halo == kNone && kBare.nextEnvironment == 0);
    const world::EntityHandle kLight = *rig.world.create();
    Sun sun{.directionY = -1, .illuminance = 1000, .color = 0xFF0000FF, .angle = 0.01F};
    SkyChange change{.environment = 0xe7e, .share = 0.25F};
    SkyLight given{.share = 0.5F, .luminance = 300, .above = 0x0000FFFF, .below = 0x00FF00FF};
    SunDisc disc{.share = 2, .halo = 500, .spread = 0.02F};
    const auto kFrame = [&]() -> const SceneLights& {
        RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &sun).has_value() &&
                        rig.world.insertErased(kLight, *rig.schema->find(kSkyLightId), &given).has_value() &&
                        rig.world.insertErased(kLight, *rig.schema->find(kSkyChangeId), &change).has_value() &&
                        rig.world.insertErased(kLight, *rig.schema->find(kSunDiscId), &disc).has_value());
        return rig.frame({}).lights;
    };
    const SceneLights kGiven = kFrame();
    // The sky as it looks stays; the disc is in the sun's color, and all of it
    // twice as bright as the sun lights: its middle, over four fifths of it.
    const float kDisc = 2 * 1000 / (std::numbers::pi_v<float> * 0.005F * 0.005F * 0.8F);
    RAWFRAME_EXPECT(kGiven.skyShare == 0.5F && kGiven.sky == kBare.sky &&
                    kGiven.above == (std::array<float, 3>{0, 0, 300}) &&
                    kGiven.below == (std::array<float, 3>{0, 300, 0}) && near(kGiven.disc[0] / kDisc, 1, 0.001F) &&
                    kGiven.disc[1] == 0 && kGiven.disc[2] == 0 && kGiven.halo == (std::array<float, 3>{500, 0, 0}) &&
                    kGiven.haloSpread == 0.02F && kGiven.nextEnvironment == 0xe7e && kGiven.nextShare == 0.25F);
    // What is not finite or below nought is none; a glow of no width too.
    given = {.share = -1, .luminance = std::numeric_limits<float>::infinity()};
    disc = {.share = std::numeric_limits<float>::quiet_NaN(), .halo = 500, .spread = 0};
    // A change goes no further than the picture it is to.
    change.share = 7;
    const SceneLights kBroken = kFrame();
    RAWFRAME_EXPECT(kBroken.skyShare == 0 && kBroken.above == kNone && kBroken.below == kNone &&
                    kBroken.disc == kNone && kBroken.halo == kNone && kBroken.nextShare == 1);
    // Nor has a sun as wide as nothing a disc to see.
    disc.share = 1;
    sun.angle = 0;
    RAWFRAME_EXPECT(kFrame().disc == kNone);
}

RAWFRAME_TEST(CloudsAndStarsAreMadeSoundAndCloudsDriftWithoutAJump) {
    const float kNan = std::numeric_limits<float>::quiet_NaN();
    const std::array<double, 3> kEye{300, 200, -900};
    const Clouds kAsked{.cover = 0.5F,
                        .streaks = 7,
                        .size = 1000,
                        .height = 1200,
                        .windX = 3,
                        .windZ = 4,
                        .bearing = 1.5707964F,
                        .sunlight = 1,
                        .color = 0xFFFFFFFF};
    // The sun two degrees under, with nothing left of it on the ground.
    SceneLights lights{.toSun = {0.99939F, -0.0349F, 0}, .sun = {0, 0, 0}, .sunAbove = {100000, 100000, 100000}};
    const SceneClouds kMade = cloudsOf(kAsked, kEye, {100, 0}, lights);
    // The streaks' layer is four times as high, not as far over the eye.
    RAWFRAME_EXPECT(kMade.enabled && kMade.cover == 0.5F && kMade.streaks == 1 && near(kMade.above, 1) &&
                    near(kMade.streaksAbove, 4.6F) && near(static_cast<float>(kMade.place[0]), 0.2F) &&
                    near(static_cast<float>(kMade.place[1]), -0.9F) && near(kMade.along[0], 0) &&
                    near(kMade.along[1], 1));
    // It still shines on the streaks, 4,800 meters up, deep red, and the heaps lie in
    // the Earth's shadow. Without its light
    // above the air both have what the ground has, as many times as asked, and none
    // for nought.
    RAWFRAME_EXPECT(kMade.heapsSun == (std::array<float, 3>{0, 0, 0}) && kMade.streaksSun[0] > 500 &&
                    kMade.streaksSun[1] < kMade.streaksSun[0] / 5 && kMade.streaksSun[2] < kMade.streaksSun[1] / 5);
    // A sun that stays on under the horizon lights neither them nor the land under them,
    // with its light above the air or without: half of it is left there a little under.
    for (const float kAbove : {0.0F, 128000.0F}) {
        const auto kGivesAt = [&](float degrees) {
            const float kTurn = degrees * 0.0174533F;
            SceneLights night{.toSun = {std::cos(kTurn), std::sin(kTurn), 0},
                              .sun = {100000, 100000, 100000},
                              .sunWidth = 0.0093F,
                              .sunAbove = {kAbove, kAbove, kAbove}};
            lightUnder(night,
                       cloudsOf(Clouds{.cover = 0.5F, .size = 1000, .height = 1000, .sunlight = 1}, kEye, {}, night));
            return night.clouds[0];
        };
        RAWFRAME_EXPECT(kGivesAt(-30) == 0 && kGivesAt(-5) == 0 && kGivesAt(3) > 0 &&
                        kGivesAt(-0.5F) < 0.7F * kGivesAt(0.5F));
    }
    lights.toSun = {0.99966F, 0.02618F, 0};
    lights.sun = {3, 2, 1};
    lights.sunAbove = {};
    Clouds plain = kAsked;
    plain.sunlight = 2;
    const SceneClouds kPlain = cloudsOf(plain, kEye, {}, lights);
    plain.sunlight = 0;
    RAWFRAME_EXPECT(kPlain.streaksSun == (std::array<float, 3>{6, 4, 2}) &&
                    cloudsOf(plain, kEye, {}, lights).heapsSun == (std::array<float, 3>{0, 0, 0}));
    // Of a sun 15 degrees up a heap by itself has most on its side, and a closed cover
    // about the sine; right overhead every heap has all of it. Where there are more,
    // each has some of the others', up to 0.6 as much again.
    const auto kHeapsShare = [&](float cover, const std::array<float, 3>& toSun) {
        lights.toSun = toSun;
        plain.cover = cover;
        plain.sunlight = 1;
        return cloudsOf(plain, kEye, {}, lights).heapsSun[2];
    };
    RAWFRAME_EXPECT(kHeapsShare(0.01F, {0.96593F, 0.25882F, 0}) > 0.8F &&
                    near(kHeapsShare(1, {0.96593F, 0.25882F, 0}), 0.444F, 0.01F) &&
                    near(kHeapsShare(0.5F, {0, 1, 0}), 1.3F));
    // Under a low sun the edges of half a cover that face it have many times what their
    // backs have, and with it high up they are nearer to each other.
    lights.toSun = {0.99863F, 0.05234F, 0};
    plain.cover = 0.5F;
    const std::array<float, 2> kLow = cloudsOf(plain, kEye, {}, lights).heapsSides;
    lights.toSun = {0.5F, 0.86603F, 0};
    const std::array<float, 2> kHigh = cloudsOf(plain, kEye, {}, lights).heapsSides;
    RAWFRAME_EXPECT(kLow[0] < 0.1F && kLow[1] > 3 && kHigh[1] < 2.5F * kHigh[0] && kHigh[0] < kHigh[1]);
    // What level ground has of a clear day's light is what Kasten and Czeplak measured,
    // 1 - 0.75 N^3.4, within a tenth. A closed cover leaves none of the sun's own and
    // streaks all of it.
    float off = 0;
    for (const float kCover : {0.0F, 0.25F, 0.5F, 0.75F, 1.0F}) {
        for (const std::array<float, 3> kDay :
             {std::array{1.0472F, 100000.0F, 14000.0F}, {0.6109F, 88000.0F, 11000.0F}, {0.2618F, 55000.0F, 7000.0F}}) {
            constexpr float kPi = 3.14159265F;
            const float kUp = std::sin(kDay[0]);
            SceneLights day{.toSun = {std::cos(kDay[0]), kUp, 0},
                            .sun = {kDay[1], kDay[1], kDay[1]},
                            .sky = {kDay[2] / kPi, kDay[2] / kPi, kDay[2] / kPi},
                            .ground = {1, 1, 1},
                            .halo = {8, 8, 8}};
            const float kClear = (day.sun[1] * kUp) + (day.sky[1] * kPi);
            lightUnder(day,
                       cloudsOf(Clouds{.cover = kCover, .streaks = 1, .size = 1000, .sunlight = 1}, kEye, {}, day));
            const float kLeft = ((day.sun[1] * kUp) + (((day.sky[1] * day.skyThrough) + day.clouds[1]) * kPi)) / kClear;
            off = std::max(off, std::abs(kLeft - (1 - (0.75F * std::pow(kCover, 3.4F)))));
            RAWFRAME_EXPECT(near(day.ground[1], kLeft, 0.001F) && near(day.sun[1], kDay[1] * (1 - kCover), 0.1F) &&
                            near(day.halo[1], 8 * (1 - kCover), 0.001F));
        }
    }
    std::printf("the ground under heaps is off from what was measured by %.3f at the most\n", off);
    RAWFRAME_EXPECT(off < 0.1F);
    // High up at noon most of it arrives, and at 5,600 meters none four degrees after
    // it set.
    const std::array<float, 3> kNoon = sunArriving(5600, {0, 1, 0});
    RAWFRAME_EXPECT(kNoon[0] > 0.95F && kNoon[2] > 0.8F && kNoon[2] < kNoon[1] && kNoon[1] < kNoon[0] &&
                    sunArriving(5600, {0.99756F, -0.06976F, 0}) == (std::array<float, 3>{0, 0, 0}) &&
                    std::isfinite(sunArriving(kNan, {kNan, kNan, kNan})[0]));
    RAWFRAME_EXPECT(cloudsOf(Clouds{.cover = 1, .size = kNan}, kEye, {}, lights) == SceneClouds{} &&
                    cloudsOf(Clouds{.cover = kNan, .size = 10}, kEye, {}, lights) == SceneClouds{});
    // What is not finite is nought, and an eye over them stays under.
    const SceneClouds kOdd = cloudsOf(Clouds{.cover = 1, .size = 10, .height = kNan, .bearing = kNan, .sunlight = kNan},
                                      {0, 5, 1e300},
                                      {kNan, 0},
                                      lights);
    RAWFRAME_EXPECT(kOdd.enabled && kOdd.above == 0.05F && kOdd.along == (std::array<float, 2>{1, 0}) &&
                    kOdd.place[0] == 0 && kOdd.heapsSun == (std::array<float, 3>{0, 0, 0}) &&
                    std::isfinite(kOdd.place[1]));
    const SceneStars kStars = starsOf(Stars{.luminance = 1, .twinkle = kNan, .count = 0xFFFFFFFF});
    RAWFRAME_EXPECT(kStars.twinkle == 0 && kStars.side == 564 &&
                    starsOf(Stars{.luminance = kNan, .count = 9}) == SceneStars{});

    // They go with the presented time: where the wind took them since the
    // World began for one who joins, on from there in a new wind, and anew
    // after the time went back.
    CarriedClouds carried;
    const auto kAt = [&](float wind, double seconds) {
        return carried.at(Clouds{.windX = wind}, seconds, false)[0];
    };
    RAWFRAME_EXPECT(kAt(-10, 10) == -100 && kAt(-10, 25) == -250 && kAt(20, 26) == -230 && kAt(20, 5) == 100 &&
                    carried.at(std::nullopt, 6, false)[0] == 0);

    // Every scene given one way shows one sky, and a baked probe's none, nor
    // a place exposed by itself: its light is what it is.
    Rig rig;
    const world::EntityHandle kSky = *rig.world.create();
    Clouds shown{.cover = 0.5F, .size = 100, .height = 1000};
    Stars night{.luminance = 1, .twinkle = 0.5F, .count = 9000};
    RAWFRAME_EXPECT(rig.world.insertErased(kSky, *rig.schema->find(kCloudsId), &shown).has_value());
    RAWFRAME_EXPECT(rig.world.insertErased(kSky, *rig.schema->find(kStarsId), &night).has_value());
    rig.scene->carryClouds({-250, 0});
    SceneFrame seen = rig.frame({});
    RAWFRAME_EXPECT(rig.scene->extractedClouds().has_value() && seen.clouds.place[0] == 2.5 &&
                    seen.stars.luminance == 1);
    seen.localExposure = {.enabled = true, .shadows = 0.5F};
    asReflected(seen);
    RAWFRAME_EXPECT(seen.clouds == SceneClouds{} && seen.stars == SceneStars{} && !seen.localExposure.enabled);
}

RAWFRAME_TEST(AGamesSceneLoadsAgainstItsProgram) {
    const auto kLoad = [](std::string_view kest, std::string_view gameLines, std::string_view meadow = {}) {
        std::vector<std::pair<std::string, std::string>> held;
        held.emplace_back("shown.kest", std::string{"module shown\n\nimport rawframe.model\n\n"} + std::string{kest});
        held.emplace_back("shown.game", std::string{"program shown.kest\n"} + std::string{gameLines});
        held.emplace_back("meadow.cover", meadow);
        held.emplace_back("meadow.cover.rfmeta",
                          "{\n  \"schema\": 1,\n  \"resourceId\": \"f74744b34b06ca68df05dba0c8eb1972\",\n"
                          "  \"importer\": \"rawframe.cover\"\n}\n");
        held.emplace_back("straw.rfmaterial.rfmeta",
                          "{\n  \"schema\": 1,\n  \"resourceId\": \"a74744b34b06ca68df05dba0c8eb1972\",\n"
                          "  \"importer\": \"rawframe.material\"\n}\n");
        const auto kFiles = world_kest::GameFiles::fromHeld("shown.game", std::move(held));
        RAWFRAME_EXPECT(kFiles.has_value());
        std::string report;
        const auto kProgram = kFiles->compile("shown.kest", {}, &report);
        RAWFRAME_EXPECT(kProgram.has_value());
        if (!kProgram.has_value()) {
            std::fprintf(stderr, "%s\n", report.c_str());
        }
        return loadGameScene(*kFiles, **kProgram);
    };
    // A Kest type is laid out when a function uses it.
    const std::string kUses =
        "fn show(models: [model.Model], views: [model.Camera], suns: [model.Sun], skies: [model.Sky],\n"
        "        lamps: [model.PointLight], torches: [model.SpotLight], meters: [model.AutoExposure],\n"
        "        grades: [model.Grading], probes: [model.ReflectionProbe], occlusions: [model.AmbientOcclusion],\n"
        "        blooms: [model.Bloom], mirrors: [model.ScreenSpaceReflections], blurs: [model.MotionBlur],\n"
        "        focuses: [model.DepthOfField], contacts: [model.ContactShadows], clears: [model.Clearance], marks: "
        "[model.Decal],\n"
        "        processes: [model.PostProcess], fountains: [model.ParticleEmitter], trails: [model.Trail],\n"
        "        beams: [model.Beam], fogs: [model.Fog],\n"
        "        gifts: [model.SkyLight], discs: [model.SunDisc], turns: [model.SkyChange],\n"
        "        reaches: [model.SunShadows], nexts: [model.Coming], kinds: [model.Casting],\n"
        "        walls: [model.Walls], crossings: [model.Crossing],\n"
        "        heaps: [model.Clouds], stars: [model.Stars], rooms: [model.LocalExposure]) {\n}\n";
    const std::string kModel = "component 3c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.look rawframe.model.Model\n";
    const std::string kLights = "component 5c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.sun rawframe.model.Sun\n"
                                "component 6c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.sky rawframe.model.Sky\n"
                                "component 4c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.fog rawframe.model.Fog\n"
                                "component 8c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.gift rawframe.model.SkyLight\n"
                                "component ae8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.disc rawframe.model.SunDisc\n"
                                "component ce8e1f52-7d04-4a2b-9e61-0f5a2c7d3b19 shown.reach rawframe.model.SunShadows\n"
                                "component be8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.turn rawframe.model.SkyChange\n"
                                "component ce8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.heaps rawframe.model.Clouds\n"
                                "component de8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.stars rawframe.model.Stars\n";
    const std::string kLamps = "component 9c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.lamp rawframe.model.PointLight\n"
                               "component ac8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.torch rawframe.model.SpotLight\n"
                               "component dc8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.probe "
                               "rawframe.model.ReflectionProbe\n";
    const std::string kView =
        "component 7c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.view rawframe.model.Camera\n"
        "component 7f8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.lens rawframe.model.Camera\n"
        "component ec8e1f52-7d04-4a2b-9e61-0f5a2c7d3b20 shown.next rawframe.model.Coming\n"
        "component 0e8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.kind rawframe.model.Casting\n"
        "component 1e8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.walls rawframe.model.Walls\n"
        "component 2e8e1f52-7d04-4a2b-9e61-0f5a2c7d3b19 shown.crossing rawframe.model.Crossing\n"
        "component bc8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.meter rawframe.model.AutoExposure\n"
        "component cc8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.grade rawframe.model.Grading\n"
        "component ec8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.hidden "
        "rawframe.model.AmbientOcclusion\n"
        "component fc8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.bloom rawframe.model.Bloom\n"
        "component fe8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.rooms rawframe.model.LocalExposure\n"
        "component 0d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.mirror "
        "rawframe.model.ScreenSpaceReflections\n"
        "component 1d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.blur rawframe.model.MotionBlur\n"
        "component 2d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.focus rawframe.model.DepthOfField\n"
        "component 3d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.contact rawframe.model.ContactShadows\n"
        "component 3e8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.clear rawframe.model.Clearance\n"
        "component 4d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.mark rawframe.model.Decal\n"
        "component 5d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.warm rawframe.model.PostProcess\n"
        "component 6d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.fade rawframe.model.PostProcess\n"
        "component 7d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.fountain rawframe.model.ParticleEmitter\n"
        "component 8d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.trail rawframe.model.Trail\n"
        "component 9d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.beam rawframe.model.Beam\n";
    const auto kLoaded = kLoad(kUses, kModel + kLights + kView + kLamps);
    RAWFRAME_EXPECT(
        kLoaded.has_value() && kLoaded->models == (std::vector<schema::ComponentTypeId>{kModelId}) &&
        kLoaded->sun == kSunId && kLoaded->sky == kSkyId && kLoaded->fog.has_value() &&
        kLoaded->skyLight == kSkyLightId && kLoaded->sunDisc == kSunDiscId && kLoaded->sunShadows == kSunShadowsId &&
        kLoaded->skyChange == kSkyChangeId && kLoaded->clouds == kCloudsId && kLoaded->stars == kStarsId &&
        kLoaded->cameras == (std::vector<schema::ComponentTypeId>{
                                schema::ComponentTypeId::fromText("7c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18"),
                                schema::ComponentTypeId::fromText("7f8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18")}) &&
        kLoaded->meshes.empty() && kLoaded->points == (std::vector<schema::ComponentTypeId>{kPointId}) &&
        kLoaded->spots == (std::vector<schema::ComponentTypeId>{kSpotId}) &&
        kLoaded->probes == (std::vector<schema::ComponentTypeId>{kProbeId}) &&
        kLoaded->comings == (std::vector<schema::ComponentTypeId>{kComingId}) &&
        kLoaded->castings == (std::vector<schema::ComponentTypeId>{kCastingId}) &&
        kLoaded->walls == (std::vector<schema::ComponentTypeId>{kWallsId}) &&
        kLoaded->crossings == (std::vector<schema::ComponentTypeId>{kCrossingId}) &&
        kLoaded->autoExposure == schema::ComponentTypeId::fromText("bc8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->grading == schema::ComponentTypeId::fromText("cc8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->occlusion == schema::ComponentTypeId::fromText("ec8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->bloom == schema::ComponentTypeId::fromText("fc8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->localExposure == schema::ComponentTypeId::fromText("fe8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->reflections == schema::ComponentTypeId::fromText("0d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->motionBlur == schema::ComponentTypeId::fromText("1d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->depthOfField == schema::ComponentTypeId::fromText("2d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->contactShadows == schema::ComponentTypeId::fromText("3d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->clearance == schema::ComponentTypeId::fromText("3e8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
        kLoaded->decals == (std::vector<schema::ComponentTypeId>{kDecalId}) &&
        kLoaded->postProcesses == (std::vector<schema::ComponentTypeId>{
                                      schema::ComponentTypeId::fromText("5d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18"),
                                      schema::ComponentTypeId::fromText("6d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18")}) &&
        kLoaded->emitters == (std::vector<schema::ComponentTypeId>{
                                 schema::ComponentTypeId::fromText("7d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18")}) &&
        kLoaded->trails == (std::vector<schema::ComponentTypeId>{
                               schema::ComponentTypeId::fromText("8d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18")}) &&
        kLoaded->beams == (std::vector<schema::ComponentTypeId>{
                              schema::ComponentTypeId::fromText("9d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18")}));
    const auto kPlain = kLoad(kUses, kModel);
    RAWFRAME_EXPECT(kPlain.has_value() && kPlain->cameras.empty() && !kPlain->sun && !kPlain->sky);
    // A client has one view, and the World one sun and one sky.
    const auto kTwoSuns = kLoad(
        kUses, kModel + kLights + "component 8c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.moon rawframe.model.Sun\n");
    RAWFRAME_EXPECT(!kTwoSuns.has_value() && kTwoSuns.error().code() == code(RenderSceneError::BadComponents));
    const auto kNone = kLoad(kUses, kLights);
    RAWFRAME_EXPECT(!kNone.has_value() && kNone.error().code() == code(RenderSceneError::NoModels));
    // A type of the game's own by that name is not rawframe.model's.
    const auto kOwn = kLoad("struct Model {\n    mesh: u64\n}\n\nfn show(models: [Model]) {\n}\n",
                            "component 3c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.look Model\n");
    RAWFRAME_EXPECT(!kOwn.has_value() && kOwn.error().code() == code(RenderSceneError::BadComponents));
    // What a cover names is the game's, and reaches a client.
    const std::string kGrows = kModel +
                               "component ad8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.road rawframe.spline.Spline\n"
                               "component bd8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.bend rawframe.spline.Point\ncover "
                               "00000000000000e1 meadow.cover\nmaterial 00000000000000bb straw.rfmaterial\n";
    const std::string kPaths =
        "import rawframe.spline\n\nfn pave(roads: [spline.Spline], bends: [spline.Point]) {\n}\n" + kUses;
    const auto kMeadow = [&](std::string_view lines,
                             std::string_view replicated = "replicate shown.road shown.bend\n") {
        const auto kMade =
            kLoad(kPaths, kGrows + std::string{replicated}, "cover 1\nring 0.5 20 30\n" + std::string{lines});
        RAWFRAME_EXPECT(kMade.has_value() || kMade.error().code() == code(RenderSceneError::BadCover));
        return kMade.has_value();
    };
    const std::string kKind = "kind grass\non turf 1 0.2 0.4\ndraw 0 3ff8cd61f01cf46b 00000000000000bb\n";
    RAWFRAME_EXPECT(kMeadow("clear shown.road 3\n" + kKind));
    RAWFRAME_EXPECT(!kMeadow("clear shown.rood 3\n" + kKind) && !kMeadow("clear shown.look 3\n" + kKind));
    RAWFRAME_EXPECT(!kMeadow("clear shown.road 3\n" + kKind, "replicate shown.road\n"));
    RAWFRAME_EXPECT(!kMeadow(kKind + "draw 0 00000000000000aa 00000000000000bb\n") &&
                    !kMeadow(kKind + "draw 0 3ff8cd61f01cf46b 00000000000000cc\n"));
    // A game's own `Wind` and `WindSource` beside the engine's are its own.
    const auto kWindy =
        kLoad("struct Wind {\n    strength: f64\n}\n\nstruct WindSource {\n    strength: f64\n}\n\n"
              "fn show(models: [model.Model], airs: [model.Wind], fans: [model.WindSource], own: [Wind], mine: "
              "[WindSource]) {\n}\n",
              kModel + "component 1c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.air rawframe.model.Wind\n"
                       "component 1d8e1f52-7d04-4a2b-9e61-0f5a2c7d3b19 shown.own Wind\n"
                       "component 1e8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.fan rawframe.model.WindSource\n"
                       "component 1f8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18 shown.mine WindSource\n");
    RAWFRAME_EXPECT(kWindy.has_value() &&
                    kWindy->wind == schema::ComponentTypeId::fromText("1c8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18") &&
                    kWindy->windSources == (std::vector<schema::ComponentTypeId>{schema::ComponentTypeId::fromText(
                                               "1e8e1f52-7d04-4a2b-9e61-0f5a2c7d3b18")}));
}

RAWFRAME_TEST(TheTemporalInputsFollowTheEyeAndTheModels) {
    Rig rig;
    const auto kAt = [](double x, double y, double z) {
        return physics3d::Pose3D{.x = x, .y = y, .z = z, .qw = 1};
    };
    const world::EntityHandle kRockEntity = rig.spawn(Model{.mesh = kBox}, kAt(2000, 0, -10));
    const SceneCamera kCamera{.eye = {2000, 0, 0}, .fovY = 1, .near = 0.1F, .aspect = 1};
    // The first frame: jittered, with nothing before it to reuse; the
    // model was where it is.
    const SceneFrame& kFirst = rig.frame(kCamera);
    RAWFRAME_EXPECT(kFirst.temporal.enabled && !kFirst.temporal.history &&
                    kFirst.temporal.jitter == temporalJitter(0) && kFirst.draws.size() == 1 &&
                    kFirst.draws[0].previous == kFirst.draws[0].model);
    const Matrix kFirstView = kFirst.temporal.previousViewProjection;
    const std::array<float, 3> kFirstClip = clipOf(kFirstView, {0, 0, -10});
    // The model moves a meter away and the eye a meter back: the frame
    // before's view takes the model's place before to where it was seen.
    RAWFRAME_EXPECT(
        rig.world.insert(kRockEntity, *rig.schema->key<physics3d::Pose3D>(), kAt(2000, 0, -11)).has_value());
    SceneCamera back = kCamera;
    back.eye = {2000, 0, 1};
    const SceneFrame& kSecond = rig.frame(back);
    RAWFRAME_EXPECT(kSecond.temporal.history && kSecond.temporal.jitter == temporalJitter(1) &&
                    kSecond.draws.size() == 1);
    RAWFRAME_EXPECT(near(kSecond.draws[0].previous[14], -11) && near(kSecond.draws[0].model[14], -12));
    const std::array<float, 3> kBefore = clipOf(kSecond.temporal.previousViewProjection, {0, 0, -11});
    RAWFRAME_EXPECT(near(kBefore[0], kFirstClip[0]) && near(kBefore[1], kFirstClip[1]) &&
                    near(kBefore[2], kFirstClip[2]));
    // A frame the device never drew: the next measures from the one before it,
    // whose picture is the one kept, takes its jitter, and meters over the time
    // of both.
    const auto kMove = [&](double z) {
        RAWFRAME_EXPECT(
            rig.world.insert(kRockEntity, *rig.schema->key<physics3d::Pose3D>(), kAt(2000, 0, z)).has_value());
    };
    back.metering = AutoExposure{.minimum = 1, .maximum = 2};
    back.elapsed = 0.02F;
    kMove(-12);
    static_cast<void>(rig.frame(back));
    rig.scene->undrawn();
    kMove(-13);
    const SceneFrame& kAfter = rig.frame(back);
    RAWFRAME_EXPECT(kAfter.temporal.history && kAfter.temporal.jitter == temporalJitter(2) &&
                    near(kAfter.draws[0].previous[14], -12) && near(kAfter.draws[0].model[14], -14) &&
                    near(kAfter.metering.elapsed, 0.04F));
    // A cut: the eye jumps, and nothing before is reused.
    SceneCamera away = kCamera;
    away.jumps = 0;
    away.eye = {2050, 0, 0};
    RAWFRAME_EXPECT(!rig.frame(away).temporal.history);
    // One more there goes on from it. Were it and the cut itself never drawn, the
    // next is the cut: it has no history, and its exposure jumps.
    away.metering = back.metering;
    away.elapsed = 0.02F;
    RAWFRAME_EXPECT(rig.frame(away).temporal.history);
    RAWFRAME_EXPECT(!rig.frame(away).metering.snap);
    rig.scene->beginAnew();
    const SceneFrame& kAnew = rig.frame(away);
    RAWFRAME_EXPECT(!kAnew.temporal.history && kAnew.metering.snap);
    RAWFRAME_EXPECT(rig.frame(away).temporal.history);
    // A cut of three meters is one by the count of its entity's jumps.
    away.eye = {2053, 0, 0};
    away.jumps = 1;
    const SceneFrame& kNear = rig.frame(away);
    RAWFRAME_EXPECT(!kNear.temporal.history && kNear.metering.snap && kNear.cut);
    away.eye = {2056, 0, 0};
    const SceneFrame& kOn = rig.frame(away);
    RAWFRAME_EXPECT(kOn.temporal.history && !kOn.cut && near(kOn.elapsed, 0.02F));
    // Eight jitters, each within the pixel, then again.
    for (std::uint64_t frame = 0; frame < 8; ++frame) {
        const std::array<float, 2> kJitter = temporalJitter(frame);
        RAWFRAME_EXPECT(kJitter[0] >= -0.5F && kJitter[0] < 0.5F && kJitter[1] >= -0.5F && kJitter[1] < 0.5F &&
                        temporalJitter(frame + 8) == kJitter);
        for (std::uint64_t other = 0; other < frame; ++other) {
            RAWFRAME_EXPECT(temporalJitter(other) != kJitter);
        }
    }
    // Without anti-aliasing, no jitter.
    auto plain = *Scene::create(*rig.schema, {.models = {kModelId}, .antiAliasing = AntiAliasing::Off});
    plain->extract(rig.world);
    const SceneFrame& kPlain = plain->queue(kCamera);
    RAWFRAME_EXPECT(!kPlain.temporal.enabled && !kPlain.temporal.history &&
                    kPlain.temporal.jitter == (std::array<float, 2>{0, 0}) && !kPlain.fxaa);
    // FXAA works on the one picture: no jitter and no history.
    auto cheap = *Scene::create(*rig.schema, {.models = {kModelId}, .antiAliasing = AntiAliasing::Fxaa});
    cheap->extract(rig.world);
    const SceneFrame& kCheap = cheap->queue(kCamera);
    RAWFRAME_EXPECT(kCheap.fxaa && !kCheap.temporal.enabled && !kCheap.temporal.history &&
                    kCheap.temporal.jitter == (std::array<float, 2>{0, 0}) && kCheap.samples == 1);
    // Multisampling takes its samples in the models' passes alone: no
    // jitter, no history, no FXAA.
    auto sampled =
        *Scene::create(*rig.schema, {.models = {kModelId}, .antiAliasing = AntiAliasing::Msaa, .multisamples = 2});
    sampled->extract(rig.world);
    const SceneFrame& kSampled = sampled->queue(kCamera);
    RAWFRAME_EXPECT(kSampled.samples == 2 && !kSampled.fxaa && !kSampled.temporal.enabled &&
                    kSampled.temporal.jitter == (std::array<float, 2>{0, 0}) && kPlain.samples == 1);
}

RAWFRAME_TEST(AModelsMaterialIsFoundByItsIdentity) {
    // A game with two materials, the second given twice: the later wins.
    MaterialBlob brass = noMaterial();
    brass[3] = 1;
    MaterialBlob stone = noMaterial();
    stone[7] = 0.9F;
    MaterialBlob stoner = stone;
    stoner[7] = 1;
    auto schema = registry();
    world::World world{schema};
    auto scene = *Scene::create(
        *schema,
        {.models = {kModelId},
         .materials = {{.id = 0xa1, .blob = brass}, {.id = 0xa2, .blob = stone}, {.id = 0xa2, .blob = stoner}}});
    for (const std::uint64_t kMaterial : {0xa1ULL, 0ULL, 0xa2ULL, 0xffULL}) {
        const world::EntityHandle kEntity = *world.create();
        Model model{.mesh = kBox, .material = kMaterial};
        RAWFRAME_EXPECT(world.insertErased(kEntity, *schema->find(kModelId), &model).has_value());
        RAWFRAME_EXPECT(world
                            .insert(kEntity,
                                    *schema->key<physics3d::Pose3D>(),
                                    physics3d::Pose3D{.z = -10.0 - static_cast<double>(kMaterial & 1U), .qw = 1})
                            .has_value());
    }
    scene->extract(world);
    const SceneFrame& kFrame = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.materials.size() == 3 && kFrame.materials[0] == noMaterial() &&
                    kFrame.materials[1] == brass && kFrame.materials[2] == stoner);
    // None's, the brass, the stone, and one the game has not, drawn with
    // none and counted.
    std::vector<std::uint32_t> places;
    for (const SceneDraw& draw : kFrame.draws) {
        places.push_back(draw.material);
    }
    std::ranges::sort(places);
    RAWFRAME_EXPECT(kFrame.draws.size() == 4 && places == (std::vector<std::uint32_t>{0, 0, 1, 2}) &&
                    kFrame.unknownMaterials == 1);
    // None is white, so a model's color is its base color.
    RAWFRAME_EXPECT(noMaterial()[0] == 1 && noMaterial()[7] == 0.3F && noMaterial()[15] == 0);
    // Read again: the stone changed and the brass gone, the frames
    // from the next draw the new stone, and the brass's models with none.
    scene->replaceMaterials({{.id = 0xa2, .blob = brass}}, {});
    scene->extract(world);
    const SceneFrame& kAgain = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    places.clear();
    for (const SceneDraw& draw : kAgain.draws) {
        places.push_back(draw.material);
    }
    std::ranges::sort(places);
    RAWFRAME_EXPECT(kAgain.materials.size() == 2 && kAgain.materials[1] == brass &&
                    places == (std::vector<std::uint32_t>{0, 0, 0, 1}) && kAgain.unknownMaterials == 2);
}

RAWFRAME_TEST(AMeshsPartsDrawWithTheirOwnMaterials) {
    // Four parts: two of the brass, then one of none, then one of the stone.
    auto crate = std::make_shared<mesh::Mesh>(*engineMesh(kBox));
    const auto kThird = static_cast<std::uint32_t>(crate->indices.size() / 3);
    const auto kSixth = kThird / 2;
    crate->parts = {{.firstIndex = 0, .indexCount = kSixth, .material = 0xa1},
                    {.firstIndex = kSixth, .indexCount = kSixth, .material = 0xa1},
                    {.firstIndex = kThird, .indexCount = kThird, .material = 0},
                    {.firstIndex = 2 * kThird,
                     .indexCount = static_cast<std::uint32_t>(crate->indices.size()) - (2 * kThird),
                     .material = 0xa2}};
    // From afar a triangle for each but the third, half a meter off.
    for (std::size_t part = 0; part < 4; ++part) {
        mesh::Part& each = crate->parts[part];
        each.pieces = part == 2 ? 1 : 2;
        mesh::Piece piece{.firstIndex = static_cast<std::uint32_t>(crate->indices.size() + crate->coarser.size()),
                          .indexCount = 3,
                          .radius = 0.87F,
                          .error = 0.5F,
                          .beneath = 1};
        if (part != 2) {
            crate->pieces.push_back(piece);
            crate->coarser.insert(crate->coarser.end(), {0, 1, 2});
        }
        crate->pieces.push_back({.firstIndex = each.firstIndex, .indexCount = each.indexCount, .radius = piece.radius});
    }
    constexpr std::uint64_t kCrate = 0xc4a7e;
    auto waving = std::make_shared<material::ProgramMaterial>();
    waving->moves = true;
    auto schema = registry();
    world::World world{schema};
    auto scene = *Scene::create(*schema,
                                {.models = {kModelId},
                                 .meshes = {{.id = kCrate, .mesh = crate}},
                                 .materials = {{.id = 0xa1, .blob = noMaterial()},
                                               {.id = 0xa2, .blob = noMaterial()},
                                               {.id = 0xa3, .blob = noMaterial(), .program = waving}}});
    const auto kPlace = [&](std::uint64_t material, double z) {
        const world::EntityHandle kEntity = *world.create();
        Model model{.mesh = kCrate, .material = material};
        RAWFRAME_EXPECT(world.insertErased(kEntity, *schema->find(kModelId), &model).has_value());
        RAWFRAME_EXPECT(
            world.insert(kEntity, *schema->key<physics3d::Pose3D>(), physics3d::Pose3D{.z = z, .qw = 1}).has_value());
    };
    kPlace(0, -10);
    scene->extract(world);
    const SceneFrame& kOwn = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    // A draw for each run of one material, the two brass parts joined.
    std::vector<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> runs;
    for (const SceneDraw& draw : kOwn.draws) {
        runs.emplace_back(draw.firstIndex, draw.indexCount, draw.material);
    }
    std::ranges::sort(runs);
    RAWFRAME_EXPECT(kOwn.drawn == 1 &&
                    runs == (std::vector<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>>{
                                {0, kThird, 1},
                                {kThird, kThird, 0},
                                {2 * kThird, static_cast<std::uint32_t>(crate->indices.size()) - (2 * kThird), 2}}));

    // A Model naming a material draws every part with it, in one draw.
    kPlace(0xa2, -12);
    scene->extract(world);
    const SceneFrame& kBoth = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kBoth.drawn == 2 && kBoth.draws.size() == 4);
    RAWFRAME_EXPECT(std::ranges::count_if(kBoth.draws, [&](const SceneDraw& draw) {
                        return draw.firstIndex == 0 && draw.indexCount == crate->indices.size() && draw.material == 2;
                    }) == 1);
    RAWFRAME_EXPECT(kBoth.unknownMaterials == 0);

    // Past a kilometer, where half a line of this narrow view is half a meter
    // high, the coarser, whose indices lie behind the mesh's own, the two of
    // brass in one draw.
    const auto kFar = [&](float lines) {
        scene->extract(world);
        const SceneFrame& kFrame =
            scene->queue({.fovY = 2 * std::atan(1080.0F / 4000), .near = 0.1F, .aspect = 1, .lines = lines});
        const auto kCoarse = std::ranges::count_if(kFrame.draws, [&](const SceneDraw& draw) {
            return draw.firstIndex >= crate->indices.size() && draw.indexCount == (draw.material == 1 ? 6 : 3);
        });
        return std::pair{kFrame.draws.size(), kCoarse};
    };
    kPlace(0, -998);
    RAWFRAME_EXPECT(kFar(540) == std::pair(std::size_t{7}, std::ptrdiff_t{0}));
    kPlace(0, -1002);
    RAWFRAME_EXPECT(kFar(540) == std::pair(std::size_t{10}, std::ptrdiff_t{2}));
    // What its material moves stays whole however far, or a flat flag would
    // not wave.
    kPlace(0xa3, -5000);
    RAWFRAME_EXPECT(kFar(540) == std::pair(std::size_t{11}, std::ptrdiff_t{2}));
    // And whole for a picture of twice the lines.
    RAWFRAME_EXPECT(kFar(1080) == std::pair(std::size_t{11}, std::ptrdiff_t{0}));
}

RAWFRAME_TEST(TranslucentModelsComeLastFarthestFirst) {
    auto schema = registry();
    world::World world{schema};
    auto scene = *Scene::create(
        *schema,
        {.models = {kModelId},
         .materials = {{.id = 0xa1, .blob = blending(noMaterial())}, {.id = 0xa2, .blob = noMaterial()}}});
    // Glass at 5, 15, and 10 meters; opaque boxes at 20 and 8, one of them
    // with an opaque material.
    const auto kPlace = [&](std::uint64_t material, double away) {
        const world::EntityHandle kEntity = *world.create();
        Model model{.mesh = kBox, .material = material};
        RAWFRAME_EXPECT(world.insertErased(kEntity, *schema->find(kModelId), &model).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<physics3d::Pose3D>(), {.z = -away, .qw = 1}).has_value());
    };
    kPlace(0xa1, 5);
    kPlace(0, 20);
    kPlace(0xa1, 15);
    kPlace(0xa2, 8);
    kPlace(0xa1, 10);
    scene->extract(world);
    const SceneFrame& kFrame = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.draws.size() == 5 && kFrame.translucent == 3);
    if (kFrame.draws.size() != 5) {
        return;
    }
    RAWFRAME_EXPECT(kFrame.draws[0].material != 1 && kFrame.draws[1].material != 1);
    RAWFRAME_EXPECT(near(kFrame.draws[2].model[14], -15) && near(kFrame.draws[3].model[14], -10) &&
                    near(kFrame.draws[4].model[14], -5));
}

RAWFRAME_TEST(OpaqueModelsAreGroupedByTheirMaterialsTexture) {
    auto schema = registry();
    world::World world{schema};
    const SceneTexture kTiles{.id = 0x77, .filter = material::Filter::Nearest};
    const SceneTexture kBark{.id = 0x55, .address = material::Address::Clamp};
    auto scene = *Scene::create(*schema,
                                {.models = {kModelId},
                                 .materials = {{.id = 0xa1, .blob = noMaterial(), .textures = {.base = kTiles}},
                                               {.id = 0xa2, .blob = noMaterial(), .textures = {.packed = kBark}},
                                               {.id = 0xa3, .blob = noMaterial()}}});
    // Boxes and spheres of each material, in no order.
    std::uint32_t at = 0;
    for (const std::uint64_t kMaterial : {0xa1ULL, 0xa3ULL, 0xa2ULL, 0xa1ULL, 0xa2ULL, 0xa3ULL}) {
        for (const std::uint64_t kMesh : {kSphere, kBox}) {
            const world::EntityHandle kEntity = *world.create();
            Model model{.mesh = kMesh, .material = kMaterial};
            RAWFRAME_EXPECT(world.insertErased(kEntity, *schema->find(kModelId), &model).has_value());
            RAWFRAME_EXPECT(world
                                .insert(kEntity,
                                        *schema->key<physics3d::Pose3D>(),
                                        {.x = static_cast<double>(at++ % 4) - 2, .z = -12, .qw = 1})
                                .has_value());
        }
    }
    scene->extract(world);
    const SceneFrame& kFrame = scene->queue({.fovY = 1.5F, .near = 0.1F, .aspect = 1});
    // Each material's texture at its blob's place: none's, then the game's.
    RAWFRAME_EXPECT(kFrame.textures == (std::vector<SceneTextures>{{}, {.base = kTiles}, {.packed = kBark}, {}}));
    // No texture, then bark, then tiles; by mesh within each.
    std::vector<std::pair<SceneTextures, std::uint64_t>> order;
    for (const SceneDraw& draw : kFrame.draws) {
        order.emplace_back(kFrame.textures[draw.material], draw.mesh);
    }
    RAWFRAME_EXPECT(kFrame.draws.size() == 12 && std::ranges::is_sorted(order));
}

RAWFRAME_TEST(AMaskedParticleIsASurfaceAndNoHaze) {
    MaterialBlob leaf = noMaterial();
    leaf[kCutoffAt] = 0.5F;
    MaterialBlob glow = leaf;
    glow[kFlagsAt] = static_cast<float>(kUnlitFlag);
    MaterialBlob spark = noMaterial();
    spark[kOpacityAt] = 0;
    Rig rig;
    rig.scene = *Scene::create(*rig.schema,
                               {.emitters = {kEmitterId},
                                .materials = {{.id = 0xa1, .blob = noMaterial()},
                                              {.id = 0xa2, .blob = leaf},
                                              {.id = 0xa3, .blob = glow},
                                              {.id = 0xa4, .blob = spark}}});
    for (const std::uint64_t kMaterial : {0xa1ULL, 0xa2ULL, 0xa3ULL, 0xa4ULL}) {
        particles::ParticleEmitter emitter{.rate = 10, .lifetime = 1, .speed = 1, .sizeStart = 0.1F};
        emitter.material = kMaterial;
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kEmitterId), &emitter).has_value());
        const physics3d::Pose3D kPose{.z = -10, .qw = 1};
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), kPose).has_value());
    }
    // Each by its material's place: whether it is lit, whether a surface, and
    // whether it is added up with its body.
    std::map<std::uint32_t, std::array<bool, 3>> lit;
    const SceneFrame& kFrame = rig.frame({.fovY = 1.2F, .aspect = 1, .elapsed = 0.1F});
    for (const particles::EmitterDraw& kDraw : kFrame.particles.emitters) {
        lit[kDraw.material] = {kDraw.lit, kDraw.surface, particles::gathers(kDraw)};
    }
    const std::map<std::uint32_t, std::array<bool, 3>> kWanted = {
        {1, {true, false, true}}, {2, {true, true, false}}, {3, {false, false, false}}, {4, {true, false, false}}};
    RAWFRAME_EXPECT(lit == kWanted);
}

RAWFRAME_TEST(ParticlesAreTheSameWhoeverPlaysThem) {
    // A worker that plays them beside the rest of the choosing changes nothing.
    execution::Executor executor{{.workers = 1}};
    execution::ManualClock clock;
    execution::CancellationScope scope{clock};
    constexpr execution::OwnerId kOwner{1};
    RAWFRAME_EXPECT(executor.admitOwner(kOwner, {.maximumPendingTasks = 4}).has_value());
    Rig rig;
    const auto kBeside = *Scene::create(
        *rig.schema, {.emitters = {kEmitterId}, .helpers = {.executor = &executor, .owner = kOwner, .scope = &scope}});
    for (const double kSide : {-2.0, 2.0}) {
        particles::ParticleEmitter emitter{.rate = 400, .lifetime = 1, .speed = 1, .sizeStart = 0.1F, .variation = 1};
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kEmitterId), &emitter).has_value());
        const physics3d::Pose3D kPose{.x = kSide, .z = -10, .qw = 1};
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), kPose).has_value());
    }
    const SceneCamera kCamera{.fovY = 1, .aspect = 1, .elapsed = 0.05F};
    for (int frame = 0; frame < 20; ++frame) {
        kBeside->extract(rig.world);
        const particles::Frame& kHelped = kBeside->queue(kCamera).particles;
        const particles::Frame& kAlone = rig.frame(kCamera).particles;
        RAWFRAME_EXPECT(!kAlone.records.empty() && kHelped.records == kAlone.records &&
                        kHelped.emitters.size() == kAlone.emitters.size());
    }
}

RAWFRAME_TEST(AHeadsetsEyesDrawTheSameParticles) {
    // Two emitters side by side: each eye sees one of them, being turned
    // from the other's.
    Rig rig;
    for (const double kSide : {-6.0, 6.0}) {
        particles::ParticleEmitter emitter{.rate = 40, .lifetime = 1, .speed = 1, .sizeStart = 0.1F, .variation = 1};
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kEmitterId), &emitter).has_value());
        const physics3d::Pose3D kPose{.x = kSide, .z = -10, .qw = 1};
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), kPose).has_value());
    }
    std::array<std::unique_ptr<Scene>, 2> scenes;
    std::array<SceneCamera, 2> cameras;
    for (std::size_t eye = 0; eye < 2; ++eye) {
        scenes.at(eye) = *Scene::create(*rig.schema, {.emitters = {kEmitterId}});
        const float kSide = eye == 0 ? -1.0F : 1.0F;
        cameras.at(eye) = {.eye = {0.0325 * kSide, 1, 0},
                           .head = std::array<double, 3>{0, 1, 0},
                           .yaw = -0.5F * kSide,
                           .fovY = 0.7F,
                           .aspect = 1,
                           .elapsed = 0.1F};
    }
    std::array<const SceneFrame*, 2> frames{};
    for (int at = 0; at < 5; ++at) {
        for (std::size_t eye = 0; eye < 2; ++eye) {
            scenes.at(eye)->extract(rig.world);
            frames.at(eye) = &scenes.at(eye)->queueEye(
                cameras.at(eye), {.cameras = cameras, .first = eye > 0 ? scenes[0].get() : nullptr});
        }
    }
    const particles::Frame& kLeft = frames[0]->particles;
    const particles::Frame& kRight = frames[1]->particles;
    // Either sees both, and the same particles in the same order, each from
    // its own place.
    std::vector<particles::EmitterDraw> emitters = kRight.emitters;
    RAWFRAME_EXPECT(kLeft.emitters.size() == 2 && emitters.size() == 2);
    for (std::size_t at = 0; at < std::min(emitters.size(), kLeft.emitters.size()); ++at) {
        // A lit one's square toward the sun as well.
        const std::array<float, 3>& kMiddle = kLeft.emitters[at].sun.middle;
        RAWFRAME_EXPECT(near(kMiddle[0] - emitters[at].sun.middle[0], 0.065F, 1e-5F));
        emitters[at].sun.middle[0] = kMiddle[0];
    }
    RAWFRAME_EXPECT(kLeft.emitters == emitters);
    RAWFRAME_EXPECT(!kLeft.order.empty() && kLeft.order == kRight.order);
    RAWFRAME_EXPECT(kLeft.records.size() > 20 && kLeft.records.size() == kRight.records.size());
    for (std::size_t at = 0; at < std::min(kLeft.records.size(), kRight.records.size()); ++at) {
        particles::ParticleRecord moved = kRight.records[at];
        RAWFRAME_EXPECT(near(kLeft.records[at].place[0] - moved.place[0], 0.065F, 1e-5F));
        moved.place[0] = kLeft.records[at].place[0];
        RAWFRAME_EXPECT(moved == kLeft.records[at]);
    }
}

RAWFRAME_TEST(AnEmitterEmitsTheWayItsPoseTurnsIt) {
    // Far from the origin, so its particles are placed relative to the eye.
    constexpr double kX = 100000;
    Rig rig;
    const auto kPlace = [&rig](double z, std::array<float, 4> turn) {
        particles::ParticleEmitter emitter{.rate = 10, .lifetime = 1, .speed = 1, .sizeStart = 0.1F};
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kEmitterId), &emitter).has_value());
        const physics3d::Pose3D kPose{
            .x = kX, .y = 0, .z = z, .qx = turn[0], .qy = turn[1], .qz = turn[2], .qw = turn[3]};
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), kPose).has_value());
    };
    // Ahead, turned a quarter about the view's axis so its up is the
    // World's -X; and behind the eye, out of view.
    const float kHalfTurn = std::sqrt(0.5F);
    kPlace(-10, {0, 0, kHalfTurn, kHalfTurn});
    kPlace(30, {0, 0, 0, 1});
    // Its first particle born at the frame's end.
    const SceneFrame& kFrame = rig.frame({.eye = {kX, 0, 0}, .fovY = 1.2F, .aspect = 1, .elapsed = 0.1F});
    RAWFRAME_EXPECT(kFrame.particles.emitters.size() == 1 && kFrame.particles.emittersLeftOut == 0);
    if (kFrame.particles.emitters.size() == 1) {
        RAWFRAME_EXPECT(kFrame.particles.records.size() == 1);
        const particles::ParticleRecord& kDrawn = kFrame.particles.records[0];
        RAWFRAME_EXPECT(near(kDrawn.velocity[0], -1) && near(kDrawn.velocity[1], 0));
        RAWFRAME_EXPECT(near(kDrawn.place[0], 0) && near(kDrawn.place[2], -10));
    }
    // Once the World's time is told, its particles go on by that and not by
    // the Host's: a fifth of a second, two more.
    for (const double kShown : {4.0, 4.2}) {
        rig.scene->shownAt(kShown);
        RAWFRAME_EXPECT(
            rig.frame({.eye = {kX, 0, 0}, .fovY = 1.2F, .aspect = 1, .elapsed = 0.5F}).particles.records.size() ==
            (kShown > 4 ? 3 : 1));
    }
    // A server joined after it stood, an hour into its game: the hour is not
    // flown, nor what moves with the time measured over it.
    rig.scene->shownAt(0, true);
    rig.scene->shownAt(3600);
    const SceneFrame& kJoined = rig.frame({.eye = {kX, 0, 0}, .fovY = 1.2F, .aspect = 1, .elapsed = 0.5F});
    RAWFRAME_EXPECT(kJoined.particles.records.size() == 3 && kJoined.time[1] == kJoined.time[0]);
}
