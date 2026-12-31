// The scene's lights on the CPU: the sun's cascades cover the view and
// hold still as the eye moves; point and spot lights light in candela, are
// culled by their reach, and name the clusters they reach; punctual
// shadows share one atlas by cover; reflection probes in view are ordered
// as a point takes them and clustered; and decals in view are placed into
// their boxes and clustered.

#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/test/test.h"
#include "scene_rig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::render_scene;
using namespace rawframe::render_scene::test_rig;

RAWFRAME_TEST(TheSunsCascadesCoverTheViewAndHoldStill) {
    Rig rig;
    const auto kAt = [](double x, double y, double z) {
        return physics3d::Pose3D{.x = x, .y = y, .z = z, .qw = 1};
    };
    // Ahead, behind the eye but near, and beyond the shadows' reach.
    rig.spawn(Model{.mesh = kBox}, kAt(1000, 0, -10));
    rig.spawn(Model{.mesh = kBox}, kAt(1000, 0, 10));
    rig.spawn(Model{.mesh = kBox}, kAt(1000, 0, -300));
    const SceneCamera kCamera{.eye = {1000, 2, 0}, .fovY = 1, .near = 0.1F, .aspect = 1.5F};
    const SceneFrame& kFrame = rig.frame(kCamera);
    const SceneShadows& kShadows = kFrame.shadows;
    RAWFRAME_EXPECT(kShadows.count == 4 && kShadows.side == 1024 && near(kShadows.distance, 100));
    // Nearest first, the last at the shadows' distance, each texel its
    // square's side over the texels.
    float before = 0;
    for (std::size_t at = 0; at < kShadows.count; ++at) {
        RAWFRAME_EXPECT(kShadows.cascades[at].far > before && kShadows.cascades[at].texel > 0);
        before = kShadows.cascades[at].far;
    }
    RAWFRAME_EXPECT(near(kShadows.cascades[3].far, 100, 0.01F));
    // The box ahead is in the first cascades' squares, its depth between
    // nought and one; the two near ones cast, the far one does not, though
    // it is drawn (the view has no far plane); the one behind is not.
    const std::array<float, 3> kInFirst = clipOf(kShadows.cascades[1].viewProjection, {0, -2, -10});
    RAWFRAME_EXPECT(std::abs(kInFirst[0]) < 1 && std::abs(kInFirst[1]) < 1 && kInFirst[2] > 0 && kInFirst[2] < 1);
    RAWFRAME_EXPECT(kFrame.draws.size() == 2);
    // Each cascade names its own casters, one run after another:
    // the far box in none, the others where their spheres reach.
    std::uint32_t named = 0;
    std::array<std::uint32_t, 4> ahead{};
    std::array<std::uint32_t, 4> behind{};
    for (std::size_t at = 0; at < kShadows.count; ++at) {
        const ShadowCascade& kCascade = kShadows.cascades[at];
        RAWFRAME_EXPECT(kCascade.firstCaster == named);
        named += kCascade.casterCount;
        for (std::uint32_t caster = 0; caster < kCascade.casterCount; ++caster) {
            const float kZ = kShadows.casters[kCascade.firstCaster + caster].model[14];
            RAWFRAME_EXPECT(near(kZ, -10) || near(kZ, 10));
            (kZ < 0 ? ahead : behind)[at] += 1;
        }
    }
    std::printf("cascades' casters ahead %u %u %u %u, behind %u %u %u %u\n",
                ahead[0],
                ahead[1],
                ahead[2],
                ahead[3],
                behind[0],
                behind[1],
                behind[2],
                behind[3]);
    // The sun is high: the shadow of the box ahead falls about it and into the
    // parts that lie there, and that of the one behind the eye into none.
    RAWFRAME_EXPECT(named == kShadows.casters.size() && ahead == (std::array<std::uint32_t, 4>{0, 1, 1, 0}) &&
                    behind == (std::array<std::uint32_t, 4>{}));
    // Nearer the sun is deeper: a point above another is nearer one.
    const std::array<float, 3> kAbove = clipOf(kShadows.cascades[1].viewProjection, {0, 8, -10});
    RAWFRAME_EXPECT(kAbove[2] > kInFirst[2]);

    // The eye moves a little: a point of the World stays on the same part
    // of its texel, so the shadows do not shimmer.
    const auto kTexelPart = [](const SceneFrame& frame, const std::array<double, 3>& eye) {
        const std::array<float, 3> kPoint = {
            static_cast<float>(1003 - eye[0]), static_cast<float>(0 - eye[1]), static_cast<float>(-12 - eye[2])};
        const std::array<float, 3> kClip = clipOf(frame.shadows.cascades[0].viewProjection, kPoint);
        const float kTexels = (kClip[0] + 1) / 2 * static_cast<float>(frame.shadows.side);
        return kTexels - std::floor(kTexels);
    };
    const float kFirst = kTexelPart(kFrame, kCamera.eye);
    SceneCamera moved = kCamera;
    moved.eye = {1000.013, 2.007, 0.021};
    const float kSecond = kTexelPart(rig.frame(moved), moved.eye);
    RAWFRAME_EXPECT(std::abs(kFirst - kSecond) < 0.02F || std::abs(std::abs(kFirst - kSecond) - 1) < 0.02F);

    // A game says how far they reach, and how far the first does: ten times
    // from one to the next here. What is no distance leaves the client's.
    SunShadows asked{.distance = 5000, .first = 5};
    const world::EntityHandle kSunny = *rig.world.create();
    RAWFRAME_EXPECT(rig.world.insertErased(kSunny, *rig.schema->find(kSunShadowsId), &asked).has_value());
    const SceneShadows& kReaching = rig.frame(kCamera).shadows;
    RAWFRAME_EXPECT(near(kReaching.distance, 5000) && near(kReaching.cascades[0].far, 5) &&
                    near(kReaching.cascades[1].far, 50, 0.1F) && near(kReaching.cascades[3].far, 5000, 1));
    RAWFRAME_EXPECT(shadowsOf(SunShadows{.distance = std::nanf(""), .first = 5}, {}).distance == 100);
    // A first cascade as long as they reach is the only one, and one a hair
    // shorter leaves the others no length: numbers all the same.
    for (const float kFirstEnds : {100.0F, std::nextafter(100.0F, 0.0F)}) {
        SunShadows covering{.distance = 100, .first = kFirstEnds};
        RAWFRAME_EXPECT(rig.world.insertErased(kSunny, *rig.schema->find(kSunShadowsId), &covering).has_value());
        const SceneShadows& kLong = rig.frame(kCamera).shadows;
        RAWFRAME_EXPECT(kLong.count == (kFirstEnds == 100 ? 1 : 4));
        for (std::size_t at = 0; at < kLong.count; ++at) {
            RAWFRAME_EXPECT(near(kLong.cascades[at].far, 100, 0.01F) &&
                            std::ranges::all_of(kLong.cascades[at].viewProjection, [](float each) {
                                return std::isfinite(each);
                            }));
        }
    }
    // Without the sun's light, no shadows.
    const world::EntityHandle kLight = *rig.world.create();
    Sun dark{.illuminance = 0};
    RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &dark).has_value());
    const SceneFrame& kDark = rig.frame(kCamera);
    RAWFRAME_EXPECT(kDark.shadows.count == 0 && kDark.shadows.casters.empty());
}

RAWFRAME_TEST(ACascadeTakesWhatShadesThePartOfTheViewItIsFor) {
    // Slabs and posts all about, under a sun high and low, before the eye,
    // beside it and behind: whatever stands between the sun and a place in view
    // casts into that place's cascade; and few others do.
    struct Slab {
        world::EntityHandle entity;
        std::array<float, 3> center;
        std::array<float, 3> half;
    };
    std::uint32_t state = 7;
    const auto kNext = [&state](float least, float most) {
        state = (state * 1664525U) + 1013904223U;
        return least + ((most - least) * static_cast<float>(state >> 16U) / 65535.0F);
    };
    Rig rig;
    std::vector<Slab> slabs;
    for (int at = 0; at < 240; ++at) {
        Slab slab{.center = {kNext(-60, 60), kNext(-20, 30), kNext(-60, 60)},
                  .half = {kNext(0.2F, 6), kNext(0.2F, 6), kNext(0.2F, 6)}};
        slab.entity =
            rig.spawn(Model{.mesh = kBox, .scaleX = slab.half[0], .scaleY = slab.half[1], .scaleZ = slab.half[2]},
                      physics3d::Pose3D{.x = slab.center[0], .y = slab.center[1], .z = slab.center[2], .qw = 1});
        slabs.push_back(slab);
    }
    const world::EntityHandle kLight = *rig.world.create();
    std::size_t shaded = 0;
    std::size_t casting = 0;
    for (const std::array<float, 3>& kWay : {std::array<float, 3>{0.2F, -1, 0.1F},
                                             std::array<float, 3>{1, -0.1F, 0},
                                             std::array<float, 3>{0.1F, -0.1F, -1},
                                             std::array<float, 3>{0.3F, -0.4F, 1}}) {
        Sun sun{.directionX = kWay[0], .directionY = kWay[1], .directionZ = kWay[2], .illuminance = 1000};
        RAWFRAME_EXPECT(rig.world.insertErased(kLight, *rig.schema->find(kSunId), &sun).has_value());
        const SceneFrame& kFrame = rig.frame({.fovY = 1, .near = 0.1F, .aspect = 1.5F});
        const std::array<float, 3> kToSun = kFrame.lights.toSun;
        casting += kFrame.shadows.casters.size();
        for (int each = 0; each < 4000; ++each) {
            const float kAhead = kNext(0.1F, 100);
            const std::array<float, 3> kPlace = {
                kAhead * 0.5463F * 1.5F * kNext(-1, 1), kAhead * 0.5463F * kNext(-1, 1), -kAhead};
            std::size_t cascade = 0;
            while (cascade + 1 < kFrame.shadows.count && kAhead > kFrame.shadows.cascades[cascade].far) {
                ++cascade;
            }
            const ShadowCascade& kCascade = kFrame.shadows.cascades[cascade];
            const auto kCasters = std::span{kFrame.shadows.casters}.subspan(kCascade.firstCaster, kCascade.casterCount);
            for (const Slab& kSlab : slabs) {
                float enters = 0;
                float leaves = 100;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const float kOne = (kSlab.center[axis] - kSlab.half[axis] - kPlace[axis]) / kToSun[axis];
                    const float kTwo = (kSlab.center[axis] + kSlab.half[axis] - kPlace[axis]) / kToSun[axis];
                    enters = std::max(enters, std::min(kOne, kTwo));
                    leaves = std::min(leaves, std::max(kOne, kTwo));
                }
                if (enters < leaves) {
                    ++shaded;
                    RAWFRAME_EXPECT(std::ranges::contains(kCasters, kSlab.entity, &SceneDraw::entity));
                }
            }
        }
    }
    std::printf("slabs that shade a place in view %zu, casters %zu\n", shaded, casting);
    RAWFRAME_EXPECT(shaded > 1000 && casting < 900);

    // A lit particle at the view's edge asks for the sun at corners past it: of
    // two slabs that shade no place in view, the one over it casts.
    Rig steaming;
    steaming.scene = *Scene::create(*steaming.schema,
                                    {.models = {kModelId},
                                     .sun = kSunId,
                                     .emitters = {kEmitterId},
                                     .materials = {{.id = 0xa1, .blob = noMaterial()}}});
    const auto kAt = [](double x, double y) {
        return physics3d::Pose3D{.x = x, .y = y, .z = -10, .qw = 1};
    };
    particles::ParticleEmitter steam{.rate = 10, .lifetime = 1, .speed = 0, .sizeStart = 4};
    steam.material = 0xa1;
    const world::EntityHandle kSteam = *steaming.world.create();
    RAWFRAME_EXPECT(steaming.world.insertErased(kSteam, *steaming.schema->find(kEmitterId), &steam).has_value());
    RAWFRAME_EXPECT(steaming.world.insert(kSteam, *steaming.schema->key<physics3d::Pose3D>(), kAt(9, 0)).has_value());
    Sun noon{.directionX = 0, .directionY = -1, .directionZ = 0, .illuminance = 1000};
    const world::EntityHandle kSunlight = *steaming.world.create();
    RAWFRAME_EXPECT(steaming.world.insertErased(kSunlight, *steaming.schema->find(kSunId), &noon).has_value());
    const Model kSlab{.mesh = kBox, .scaleX = 0.25F, .scaleY = 0.25F, .scaleZ = 0.25F};
    const world::EntityHandle kOver = steaming.spawn(kSlab, kAt(10.5, 20));
    const world::EntityHandle kBeside = steaming.spawn(kSlab, kAt(16, 20));
    const SceneFrame& kSteamed = steaming.frame({.fovY = 1, .near = 0.1F, .aspect = 1.5F, .elapsed = 0.2F});
    RAWFRAME_EXPECT(kSteamed.particles.records.size() > 0 && kSteamed.particles.emitters[0].lit);
    // It has a picture toward the sun, which that one shines on.
    std::printf("steam of %.2f m, its square %.2f m\n",
                kSteamed.particles.records[0].size,
                kSteamed.particles.emitters[0].sun.width);
    RAWFRAME_EXPECT(kSteamed.particles.emitters[0].sun.width > kSteamed.particles.records[0].size);
    RAWFRAME_EXPECT(std::ranges::contains(kSteamed.shadows.casters, kOver, &SceneDraw::entity) &&
                    !std::ranges::contains(kSteamed.shadows.casters, kBeside, &SceneDraw::entity));
    // By night, the sun in its place and without light, the steam is lit by the
    // sky and has no such picture.
    noon.illuminance = 0;
    RAWFRAME_EXPECT(steaming.world.insertErased(kSunlight, *steaming.schema->find(kSunId), &noon).has_value());
    const SceneFrame& kNight = steaming.frame({.fovY = 1, .near = 0.1F, .aspect = 1.5F, .elapsed = 0.2F});
    RAWFRAME_EXPECT(kNight.particles.emitters.size() == 1 && kNight.particles.emitters[0].lit &&
                    kNight.particles.emitters[0].sun == particles::SunSquare{});
}

RAWFRAME_TEST(PointAndSpotLightsLightInCandelaAndNameTheirClusters) {
    Rig rig;
    const auto kPlace = [&rig](auto light, schema::ComponentTypeId as, physics3d::Pose3D pose) {
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(as), &light).has_value());
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), pose).has_value());
    };
    // Ahead of the eye: a white lamp, and a torch turned to shine down.
    kPlace(PointLight{.lumens = 800, .range = 5, .color = 0xFFFFFFFF}, kPointId, {.x = 500, .y = 1, .z = -10, .qw = 1});
    const float kDown = std::sin(std::numbers::pi_v<float> / 4);
    kPlace(SpotLight{.lumens = 314.159F, .range = 8, .inner = 0.2F, .outer = 0.5F, .color = 0xFFFFFFFF},
           kSpotId,
           {.x = 503, .y = 3, .z = -20, .qx = -kDown, .qw = kDown});
    // Behind the eye, out of reach; and one that gives no light.
    kPlace(PointLight{.lumens = 800, .range = 5, .color = 0xFFFFFFFF}, kPointId, {.x = 500, .y = 1, .z = 20, .qw = 1});
    kPlace(PointLight{.lumens = 0, .range = 5, .color = 0xFFFFFFFF}, kPointId, {.x = 500, .y = 1, .z = -5, .qw = 1});
    RAWFRAME_EXPECT(rig.scene->extractedLights().empty());
    const SceneCamera kCamera{.eye = {500, 1, 0}, .fovY = 1, .near = 0.1F, .aspect = 16.0F / 9};
    const SceneFrame& kFrame = rig.frame(kCamera);
    RAWFRAME_EXPECT(rig.scene->extractedLights().size() == 4);
    RAWFRAME_EXPECT(kFrame.lights3d.size() == 2 && kFrame.lightsCulled == 2 && kFrame.lightsOverLimit == 0);
    // A lumen over the sphere is a candela for a point, over π for a spot;
    // each is placed relative to the eye, and the spot shines along its -Z.
    const SceneLight& kLamp = kFrame.lights3d[0];
    const SceneLight& kTorch = kFrame.lights3d[1];
    RAWFRAME_EXPECT(!kLamp.spot && near(kLamp.intensity[0], 800 / (4 * std::numbers::pi_v<float>), 0.01F) &&
                    near(kLamp.position[2], -10) && near(kLamp.position[1], 0));
    RAWFRAME_EXPECT(kTorch.spot && near(kTorch.intensity[1], 100, 0.01F) && near(kTorch.direction[1], -1, 1e-3F) &&
                    near(kTorch.cosInner, std::cos(0.2F)) && near(kTorch.cosOuter, std::cos(0.5F)));
    // The lamp, ten ahead in the middle of the view, names the middle
    // tiles of the slice ten ahead, and no cluster far from it.
    const SceneClusters& kClusters = kFrame.clusters;
    RAWFRAME_EXPECT(kClusters.ranges.size() == std::size_t{kClusters.tilesX} * kClusters.tilesY * kClusters.slices * 4);
    const auto kNames = [&kClusters](std::uint32_t x, std::uint32_t y, std::uint32_t slice, std::uint32_t light) {
        const std::size_t kCluster = (((std::size_t{slice} * kClusters.tilesY) + y) * kClusters.tilesX) + x;
        const std::uint32_t kFirst = kClusters.ranges[kCluster * 4];
        const std::uint32_t kCount = kClusters.ranges[(kCluster * 4) + 1];
        for (std::uint32_t at = kFirst; at < kFirst + kCount; ++at) {
            if (kClusters.indices[at] == light) {
                return true;
            }
        }
        return false;
    };
    const auto kSliceOf = [&kClusters](float ahead) {
        return static_cast<std::uint32_t>(std::log(ahead / kClusters.near) * static_cast<float>(kClusters.slices) /
                                          std::log(kClusters.far / kClusters.near));
    };
    RAWFRAME_EXPECT(kNames(kClusters.tilesX / 2, kClusters.tilesY / 2, kSliceOf(10), 0));
    RAWFRAME_EXPECT(!kNames(0, 0, kSliceOf(10), 0) && !kNames(kClusters.tilesX / 2, kClusters.tilesY / 2, 0, 0) &&
                    !kNames(kClusters.tilesX / 2, kClusters.tilesY / 2, kSliceOf(100), 0));
    RAWFRAME_EXPECT(kNames(kClusters.tilesX / 2, kClusters.tilesY / 2, kSliceOf(20), 1) && kFrame.clusterOverflow == 0);
    // Not one over the torch, which shines down, though it lies in its reach;
    // nor those at the other side of the view from a lamp the eye stands by.
    RAWFRAME_EXPECT(!kNames(9, 1, kSliceOf(20), 1));
    kPlace(PointLight{.lumens = 9, .range = 3.5F, .color = 0xFFFFFFFF}, kPointId, {.x = 503, .y = 1, .z = -1, .qw = 1});
    RAWFRAME_EXPECT(rig.frame(kCamera).lights3d.size() == 3);
    RAWFRAME_EXPECT(kNames(kClusters.tilesX - 1, 4, kSliceOf(2), 2) && !kNames(0, 4, kSliceOf(2), 2));
    // Wherever a light falls, the cluster there names it.
    std::size_t missed = 0;
    std::size_t lit = 0;
    const float kTall = std::tan(0.5F);
    for (std::uint32_t at = 0; at < 48 * 27 * 72; ++at) {
        const std::array<std::uint32_t, 3> kStep = {at % 48, at / 48 % 27, at / (48 * 27)};
        const auto kAcross = [&kStep](std::size_t axis) {
            return static_cast<float>(kStep[axis] / 3) + std::array{0.01F, 0.5F, 0.99F}[kStep[axis] % 3];
        };
        const float kAhead = kClusters.near * std::pow(kClusters.far / kClusters.near, kAcross(2) / 24);
        const std::array<float, 3> kSpot = {
            ((kAcross(0) / 8) - 1) * kTall * 16 / 9 * kAhead, (1 - (kAcross(1) / 4.5F)) * kTall * kAhead, -kAhead};
        for (std::uint32_t light = 0; light < 3; ++light) {
            const SceneLight& kLight = kFrame.lights3d[light];
            float square = 0;
            float along = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const float kOff = kSpot[axis] - kLight.position[axis];
                square += kOff * kOff;
                along += kOff * kLight.direction[axis];
            }
            if (square < kLight.range * kLight.range && (!kLight.spot || along > kLight.cosOuter * std::sqrt(square))) {
                ++lit;
                missed += kNames(kStep[0] / 3, kStep[1] / 3, kStep[2] / 3, light) ? 0 : 1;
            }
        }
    }
    RAWFRAME_EXPECT(lit > 1000 && missed == 0);

    // More lights than a cluster holds: the rest are counted, not lost
    // silently.
    SceneLimits limits;
    limits.maximumLightsPerCluster = 3;
    Rig crowded(limits);
    for (int at = 0; at < 5; ++at) {
        const world::EntityHandle kEntity = *crowded.world.create();
        PointLight lamp{.lumens = 100, .range = 2, .color = 0xFFFFFFFF};
        RAWFRAME_EXPECT(crowded.world.insertErased(kEntity, *crowded.schema->find(kPointId), &lamp).has_value());
        const physics3d::Pose3D kPose{.z = -6.0 - (0.01 * at), .qw = 1};
        RAWFRAME_EXPECT(crowded.world.insert(kEntity, *crowded.schema->key<physics3d::Pose3D>(), kPose).has_value());
    }
    const SceneFrame& kCrowded = crowded.frame({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kCrowded.lights3d.size() == 5 && kCrowded.clusterOverflow > 0);
    for (std::size_t at = 1; at < kCrowded.clusters.ranges.size(); at += 4) {
        RAWFRAME_EXPECT(kCrowded.clusters.ranges[at] <= 3);
    }
}

RAWFRAME_TEST(ALampIsOfTheClosedRoomItStandsIn) {
    Rig rig;
    Rig* into = &rig;
    const auto kPlace =
        [&into](auto what, schema::ComponentTypeId as, auto says, schema::ComponentTypeId by, double x, double z) {
            const world::EntityHandle kEntity = *into->world.create();
            RAWFRAME_EXPECT(into->world.insertErased(kEntity, *into->schema->find(as), &what).has_value());
            RAWFRAME_EXPECT(into->world.insertErased(kEntity, *into->schema->find(by), &says).has_value());
            RAWFRAME_EXPECT(into->world
                                .insert(kEntity,
                                        *into->schema->key<physics3d::Pose3D>(),
                                        physics3d::Pose3D{.x = x, .z = z, .qw = 1})
                                .has_value());
        };
    const auto kRoom = [&kPlace](double x, double z, float half, bool closed) {
        kPlace(ReflectionProbe{.halfX = half, .halfY = half, .halfZ = half, .intensity = 1, .environment = 0xe1},
               kProbeId,
               Walls{.closed = closed},
               kWallsId,
               x,
               z);
    };
    const auto kLamp = [&kPlace](double x, double z, bool crosses) {
        kPlace(PointLight{.lumens = 800, .range = 100, .color = 0xFFFFFFFF},
               kPointId,
               Crossing{.crosses = crosses},
               kCrossingId,
               x,
               z);
    };
    // An open room, two closed ones side by side ahead, and one behind the eye.
    kRoom(0, -12, 11, false);
    kRoom(-5, -12, 5, true);
    kRoom(5, -12, 5, true);
    kRoom(0, 60, 3, true);
    kLamp(-5, -12, false);
    kLamp(5, -12, false);
    kLamp(5, -12, true);
    kLamp(13, -12, false);
    // Of a room the view sees nothing of, though it would reach it; the second
    // shines out by a window.
    kLamp(0, 60, false);
    kLamp(0, 60, true);
    const SceneFrame& kFrame = rig.frame({.fovY = 1, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.probes.size() == 3 && kFrame.lights3d.size() == 5 && kFrame.lightsCulled == 1);
    if (kFrame.probes.size() != 3 || kFrame.lights3d.size() != 5) {
        return;
    }
    const auto kIn = [&kFrame](std::size_t lamp, std::size_t probe) {
        return kFrame.lights3d[lamp].room == kFrame.probes[probe].room &&
               kFrame.lights3d[lamp].position[0] == kFrame.probes[probe].position[0];
    };
    RAWFRAME_EXPECT(kFrame.probes[0].room != 0 && kFrame.probes[1].room != 0 && kFrame.probes[2].room == 0 &&
                    kFrame.probes[0].room != kFrame.probes[1].room);
    RAWFRAME_EXPECT((kIn(0, 0) && kIn(1, 1)) || (kIn(0, 1) && kIn(1, 0)));
    RAWFRAME_EXPECT(kFrame.lights3d[2].room == 0 && kFrame.lights3d[2].crosses && kFrame.lights3d[3].room == 0 &&
                    !kFrame.lights3d[3].crosses && kFrame.lights3d[4].crosses);
    // Each reaches everywhere, and is named where its light may come alone.
    const auto kClusterAt = [&kFrame](float x, float ahead) {
        const SceneClusters& kClusters = kFrame.clusters;
        const auto kColumn = static_cast<std::size_t>(((x / ahead / std::tan(0.5F)) + 1) / 2 * 16);
        const auto kSlice =
            static_cast<std::size_t>(std::log(ahead / kClusters.near) * 24 / std::log(kClusters.far / kClusters.near));
        return ((((kSlice * 9) + 4) * 16) + kColumn) * 4;
    };
    const auto kNamedAt = [&](float x, float ahead) {
        const SceneClusters& kClusters = kFrame.clusters;
        const std::size_t kAt = kClusterAt(x, ahead);
        const auto kFirst = kClusters.indices.begin() + kClusters.ranges[kAt];
        return std::vector<std::uint32_t>{kFirst, kFirst + kClusters.ranges[kAt + 1]};
    };
    RAWFRAME_EXPECT(kFrame.clusters.tilesX == 16 && kFrame.clusters.tilesY == 9 && kFrame.clusters.slices == 24);
    RAWFRAME_EXPECT((kNamedAt(-5, 12) == std::vector<std::uint32_t>{0, 2, 4}));
    RAWFRAME_EXPECT((kNamedAt(5, 12) == std::vector<std::uint32_t>{1, 2, 4}));
    RAWFRAME_EXPECT((kNamedAt(0, 30) == std::vector<std::uint32_t>{2, 3, 4}));
    // So is a closed room: in the clusters it has a part of, and whole in one that
    // it holds, for a point there needs no look at its walls.
    const auto kRoomsAt = [&](float x, float ahead) {
        const std::size_t kAt = kClusterAt(x, ahead);
        const std::vector<std::uint32_t>& ranges = kFrame.clusters.ranges;
        const auto kFirst = kFrame.clusters.indices.begin() + ranges[kAt] + ranges[kAt + 1] + ranges[kAt + 2];
        return std::vector<std::uint32_t>{kFirst, kFirst + ranges[kAt + 3]};
    };
    RAWFRAME_EXPECT((kRoomsAt(-5, 12) == std::vector<std::uint32_t>{0 | kClosedProbe | kWholeProbe, 2}));
    RAWFRAME_EXPECT((kRoomsAt(0, 12) == std::vector<std::uint32_t>{0 | kClosedProbe, 1 | kClosedProbe, 2}));
    // Past the most probes a view holds, the farthest is not told to a surface:
    // it is open to its lamps too, or they would light nothing.
    Rig few{{.maximumProbes = 1}};
    into = &few;
    kRoom(0, -12, 5, true);
    kRoom(0, -40, 5, true);
    kLamp(0, -12, false);
    kLamp(0, -40, false);
    const SceneFrame& kFew = few.frame({.fovY = 1, .aspect = 1});
    RAWFRAME_EXPECT(kFew.probes.size() == 1 && kFew.probesOverLimit == 1 && kFew.lights3d.size() == 2 &&
                    kFew.probes[0].room != 0 && kFew.lights3d[0].room == kFew.probes[0].room &&
                    kFew.lights3d[1].room == 0);
    // The first picture after a cut to another near distance names all as one does
    // that never had another.
    Rig cut;
    Rig fresh;
    for (Rig* const kEach : {&cut, &fresh}) {
        into = kEach;
        kRoom(0, -12, 5, true);
        kLamp(0, -12, false);
    }
    static_cast<void>(cut.frame({.fovY = 1, .near = 0.15F, .aspect = 1}));
    const SceneClusters& kCut = cut.frame({.fovY = 1, .near = 0.04F, .aspect = 1}).clusters;
    const SceneClusters& kFresh = fresh.frame({.fovY = 1, .near = 0.04F, .aspect = 1}).clusters;
    RAWFRAME_EXPECT(kCut.near == 0.04F && kCut.ranges == kFresh.ranges && kCut.indices == kFresh.indices);
}

RAWFRAME_TEST(PunctualShadowsShareOneAtlasByCover) {
    const auto kPlace = [](Rig& rig, auto light, schema::ComponentTypeId as, physics3d::Pose3D pose) {
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(as), &light).has_value());
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), pose).has_value());
    };
    const float kDown = std::sin(std::numbers::pi_v<float> / 4);
    const auto kFill = [&kPlace, kDown](Rig& rig) {
        // A shadowed spot two meters ahead, shining down on a box below it;
        // a shadowed lamp forty ahead; an unshadowed lamp; a box far off.
        kPlace(rig,
               SpotLight{.lumens = 500, .range = 8, .inner = 0.3F, .outer = 0.6F, .color = 0xFFFFFFFF, .shadows = true},
               kSpotId,
               {.x = 100, .y = 4, .z = -2, .qx = -kDown, .qw = kDown});
        kPlace(rig,
               PointLight{.lumens = 800, .range = 10, .color = 0xFFFFFFFF, .shadows = true},
               kPointId,
               {.x = 100, .y = 2, .z = -40, .qw = 1});
        kPlace(
            rig, PointLight{.lumens = 800, .range = 10, .color = 0xFFFFFFFF}, kPointId, {.x = 104, .z = -6, .qw = 1});
        rig.spawn(Model{.mesh = kBox}, physics3d::Pose3D{.x = 100, .y = 1, .z = -2, .qw = 1});
        rig.spawn(Model{.mesh = kBox}, physics3d::Pose3D{.x = 160, .y = 1, .z = -2, .qw = 1});
    };
    const SceneCamera kCamera{.eye = {100, 2, 0}, .fovY = 1, .near = 0.1F, .aspect = 1.5F};
    Rig rig;
    kFill(rig);
    const SceneFrame& kFrame = rig.frame(kCamera);
    const SceneLightShadows& kShadows = kFrame.lightShadows;
    RAWFRAME_EXPECT(kFrame.lights3d.size() == 3 && kShadows.side == 2048 && kShadows.slots.size() == 7 &&
                    kShadows.evicted == 0);
    // The spot covers the most: the largest square first, at the atlas's
    // corner; the lamp's six faces a size smaller beside it, in Morton
    // order; the unshadowed lamp has none.
    const SceneLight& kSpot = kFrame.lights3d[0];
    const SceneLight& kLamp = kFrame.lights3d[1];
    RAWFRAME_EXPECT(kSpot.spot && kSpot.shadowSlots == 1 && kLamp.shadowSlots == 6 &&
                    kFrame.lights3d[2].shadowSlots == 0);
    const ShadowSlot& kSpotSlot = kShadows.slots[kSpot.shadowSlot];
    RAWFRAME_EXPECT(kSpotSlot.side == 512 && kSpotSlot.x == 0 && kSpotSlot.y == 0);
    const std::array<std::array<std::uint32_t, 2>, 6> kFaces = {
        {{512, 0}, {768, 0}, {512, 256}, {768, 256}, {0, 512}, {256, 512}}};
    for (std::uint32_t face = 0; face < 6; ++face) {
        const ShadowSlot& kFace = kShadows.slots[kLamp.shadowSlot + face];
        RAWFRAME_EXPECT(kFace.side == 256 && kFace.x == kFaces[face][0] && kFace.y == kFaces[face][1] &&
                        near(kFace.tangent, 1));
    }
    // The spot looks down: the box below it is its one caster, seen in the
    // middle of its square, deeper the nearer; the far box casts nowhere.
    RAWFRAME_EXPECT(kSpotSlot.casterCount == 1 && near(kSpotSlot.forward[1], -1, 1e-3F));
    // Two meters below the light, then three: straight ahead of it, the
    // distance ahead its w and the near plane over that its depth.
    const auto kW = [](const Matrix& matrix, const std::array<float, 3>& point) {
        return (matrix[3] * point[0]) + (matrix[7] * point[1]) + (matrix[11] * point[2]) + matrix[15];
    };
    const std::array<float, 3> kBelow = clipOf(kSpotSlot.viewProjection, {0, 0, -2});
    const std::array<float, 3> kLower = clipOf(kSpotSlot.viewProjection, {0, -1, -2});
    RAWFRAME_EXPECT(near(kBelow[0], 0) && near(kBelow[1], 0) && near(kLower[0], 0) && near(kLower[1], 0) &&
                    near(kW(kSpotSlot.viewProjection, {0, 0, -2}), 2) &&
                    near(kW(kSpotSlot.viewProjection, {0, -1, -2}), 3) && near(kBelow[2], kSpotSlot.near));
    for (const ShadowSlot& kSlot : kShadows.slots) {
        for (std::uint32_t at = kSlot.firstCaster; at < kSlot.firstCaster + kSlot.casterCount; ++at) {
            RAWFRAME_EXPECT(kShadows.casters[at].model[12] < 50);
        }
    }

    // A budget of one light: the spot keeps its shadows, the lamp's are
    // counted as lost; an atlas of nought gives none.
    SceneLimits one;
    one.maximumShadowedLights = 1;
    Rig budget(one);
    kFill(budget);
    const SceneFrame& kBudget = budget.frame(kCamera);
    RAWFRAME_EXPECT(kBudget.lightShadows.slots.size() == 1 && kBudget.lightShadows.evicted == 1 &&
                    kBudget.lights3d[0].shadowSlots == 1 && kBudget.lights3d[1].shadowSlots == 0);
    // A coach of eighteen lamps: all of them cast, the nearest in the largest
    // squares.
    Rig coach;
    for (int lamp = 0; lamp < 18; ++lamp) {
        kPlace(coach,
               PointLight{.lumens = 800, .range = 3.5F, .color = 0xFFFFFFFF, .shadows = true},
               kPointId,
               {.x = 100, .y = 2, .z = -1.0 - lamp, .qw = 1});
    }
    const SceneFrame& kCoach = coach.frame(kCamera);
    RAWFRAME_EXPECT(kCoach.lightShadows.slots.size() == std::size_t{18} * 6 && kCoach.lightShadows.evicted == 0 &&
                    kCoach.lightShadows.slots[0].side == 512 && kCoach.lightShadows.slots[107].side == 128);
    // All that the atlas holds at the least side cast, 42, and no more.
    const auto kLamps = [&kPlace](Rig& into, int count) {
        for (int lamp = 0; lamp < count; ++lamp) {
            kPlace(into,
                   PointLight{.lumens = 800, .range = 3.5F, .color = 0xFFFFFFFF, .shadows = true},
                   kPointId,
                   {.x = 100 + (lamp % 2 == 0 ? -1.4 : 1.4), .y = 2, .z = -1.0 - (lamp / 2), .qw = 1});
        }
    };
    Rig full;
    kLamps(full, 43);
    const SceneFrame& kFull = full.frame(kCamera);
    RAWFRAME_EXPECT(kFull.lightShadows.slots.size() == std::size_t{42} * 6 && kFull.lightShadows.evicted == 1);
    // Two rows of lamps, as in a coach: the squares' sides by lamp, from one eye
    // after another, and how much farther off the lamp of the largest is than
    // the nearest.
    Rig rows;
    kLamps(rows, 18);
    const auto kSides = [&rows, &kCamera](double x, double z, float elapsed = 0.1F) {
        SceneCamera camera = kCamera;
        camera.eye[0] += x;
        camera.eye[2] = z;
        camera.elapsed = elapsed;
        const SceneFrame& kSeen = rows.frame(camera);
        std::vector<std::uint32_t> sides;
        std::array<float, 2> off{1000, 1000};
        for (const SceneLight& light : kSeen.lights3d) {
            sides.push_back(light.shadowSlots > 0 ? kSeen.lightShadows.slots[light.shadowSlot].side : 0);
            const float kOff = std::hypot(light.position[0], light.position[1], light.position[2]);
            off[0] = std::min(off[0], kOff);
            off[1] = sides.back() == 512 ? kOff : off[1];
        }
        RAWFRAME_EXPECT(std::ranges::min(sides) == 128 && off[1] <= off[0] * 1.26F);
        return sides;
    };
    const std::vector<std::uint32_t> kFirst = kSides(-0.01, 0);
    RAWFRAME_EXPECT(kSides(0.01, 0) == kFirst && kSides(-0.01, 0.01) == kFirst);
    // One that walks to the next two lamps has the largest squares on the lamp
    // it came from a while longer. A picture that follows none, as a light
    // bake's do, remembers none.
    const std::vector<std::uint32_t> kWalked = kSides(-0.01, -1.6);
    static_cast<void>(kSides(-0.01, 0));
    RAWFRAME_EXPECT(kSides(-0.01, -1.6, 0) != kWalked);
    // One with a size asks for no more than its soft edges show, however near,
    // but in a view that has none: one not antialiased over time, or a headset's.
    Rig soft;
    kPlace(soft,
           PointLight{.lumens = 800, .range = 3.5F, .color = 0xFFFFFFFF, .shadows = true, .radius = 0.12F},
           kPointId,
           {.x = 100, .y = 2, .z = -1, .qw = 1});
    RAWFRAME_EXPECT(soft.frame(kCamera).lightShadows.slots.at(0).side == 256);
    for (const bool kEye : {false, true}) {
        auto hard = *Scene::create(*soft.schema,
                                   {.models = {kModelId},
                                    .points = {kPointId},
                                    .antiAliasing = kEye ? AntiAliasing::Taa : AntiAliasing::Fxaa});
        SceneCamera camera = kCamera;
        camera.head = kEye ? std::optional{kCamera.eye} : std::nullopt;
        hard->extract(soft.world);
        RAWFRAME_EXPECT(hard->queueEye(camera, {.cameras = {&camera, 1}}).lightShadows.slots.at(0).side == 512);
    }
    auto none = *Scene::create(*rig.schema,
                               {.models = {kModelId},
                                .points = {kPointId},
                                .spots = {kSpotId},
                                .lightShadows = {.side = 0, .largest = 512, .smallest = 128}});
    none->extract(rig.world);
    const SceneFrame& kNone = none->queue(kCamera);
    RAWFRAME_EXPECT(kNone.lightShadows.side == 0 && kNone.lightShadows.slots.empty() &&
                    kNone.lights3d[0].shadowSlots == 0);
}

RAWFRAME_TEST(AModelCastsAsItsEntitySays) {
    // A box under a shadowed lamp and the noon's sun, in view.
    Rig rig;
    const world::EntityHandle kLamp = *rig.world.create();
    PointLight light{.lumens = 800, .range = 10, .color = 0xFFFFFFFF, .shadows = true};
    RAWFRAME_EXPECT(rig.world.insertErased(kLamp, *rig.schema->find(kPointId), &light).has_value());
    RAWFRAME_EXPECT(
        rig.world.insert(kLamp, *rig.schema->key<physics3d::Pose3D>(), {.y = 4, .z = -10, .qw = 1}).has_value());
    const world::EntityHandle kEntity = rig.spawn(Model{.mesh = kBox}, physics3d::Pose3D{.z = -10, .qw = 1});
    struct Expected {
        std::optional<std::uint32_t> kind;
        bool drawn;
        bool casts;
    };
    for (const Expected& kOf : {Expected{std::nullopt, true, true},
                                Expected{0, true, true},
                                Expected{1, true, false},
                                Expected{2, false, true},
                                Expected{3, false, false},
                                Expected{4, false, false}}) {
        if (kOf.kind.has_value()) {
            Casting casting{.kind = *kOf.kind};
            RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kCastingId), &casting).has_value());
        }
        const SceneFrame& kFrame = rig.frame({});
        RAWFRAME_EXPECT(kFrame.draws.size() == (kOf.drawn ? 1 : 0));
        RAWFRAME_EXPECT(kFrame.shadows.count > 0 && kFrame.shadows.casters.empty() != kOf.casts);
        RAWFRAME_EXPECT(!kFrame.lightShadows.slots.empty() && kFrame.lightShadows.casters.empty() != kOf.casts);
        RAWFRAME_EXPECT(kFrame.unknownCasting.has_value() == (kOf.kind == 4) &&
                        kFrame.malformed == (kOf.kind == 4 ? 1 : 0) &&
                        kFrame.hidden == (kOf.kind == 2 || kOf.kind == 3));
    }
    // A wide floor and a wide wall just out of the lamp's reach cast nothing
    // into it, though the spheres round them hold it; nearer, all its faces but
    // the one that looks away take them.
    const float kQuarter = std::sqrt(0.5F);
    const auto kCasters = [&](const physics3d::Pose3D& pose) {
        const world::EntityHandle kSlab =
            rig.spawn(Model{.mesh = kBox, .scaleX = 200, .scaleY = 1, .scaleZ = 200}, pose);
        const std::size_t kCast = rig.frame({}).lightShadows.casters.size();
        RAWFRAME_EXPECT(rig.world.destroy(kSlab).has_value());
        return kCast;
    };
    RAWFRAME_EXPECT(kCasters({.y = 4 - 12, .z = -10, .qw = 1}) == 0 &&
                    kCasters({.x = 12, .y = 4, .z = -10, .qz = kQuarter, .qw = kQuarter}) == 0);
    RAWFRAME_EXPECT(kCasters({.y = 4 - 9, .z = -10, .qw = 1}) == 5 &&
                    kCasters({.x = 9, .y = 4, .z = -10, .qz = kQuarter, .qw = kQuarter}) == 5);
}

RAWFRAME_TEST(WhatRidesWithALampStandsStillToIt) {
    // A lamp over a table with a cup on it in a coach, which goes on and turns;
    // beneath it the ground, which does not go along.
    Rig rig;
    const world::EntityHandle kLamp = *rig.world.create();
    PointLight light{.lumens = 800, .range = 6, .color = 0xFFFFFFFF, .shadows = true};
    RAWFRAME_EXPECT(rig.world.insertErased(kLamp, *rig.schema->find(kPointId), &light).has_value());
    RAWFRAME_EXPECT(rig.world.insert(kLamp, *rig.schema->key<physics3d::Pose3D>(), {}).has_value());
    const world::EntityHandle kTable = rig.spawn(Model{.mesh = kBox, .scaleX = 2, .scaleY = 0.1F, .scaleZ = 2}, {});
    const world::EntityHandle kCup = rig.spawn(Model{.mesh = kBox, .scaleX = 0.1F, .scaleY = 0.1F, .scaleZ = 0.1F}, {});
    static_cast<void>(rig.spawn(Model{.mesh = kBox, .scaleX = 50, .scaleY = 0.1F, .scaleZ = 50},
                                physics3d::Pose3D{.x = 1000, .y = -4, .z = -10, .qw = 1}));
    float gone = 0;
    const auto kGoOn = [&](float cup) -> const SceneFrame& {
        gone += 0.3F;
        const float kTurn = gone * 0.05F;
        const auto kPlace = [&](world::EntityHandle entity, float x, float y, float z) {
            const float kSin = std::sin(kTurn);
            const float kCos = std::cos(kTurn);
            RAWFRAME_EXPECT(rig.world
                                .insert(entity,
                                        *rig.schema->key<physics3d::Pose3D>(),
                                        {.x = 1000 + double{(kCos * x) + (kSin * z)},
                                         .y = double{y},
                                         .z = -10 - double{gone} + double{(kCos * z) - (kSin * x)},
                                         .qy = std::sin(kTurn / 2),
                                         .qw = std::cos(kTurn / 2)})
                                .has_value());
        };
        kPlace(kLamp, 0.5F, 0, 0);
        kPlace(kTable, 0, -1.5F, 0);
        kPlace(kCup, 1 - cup, -1.3F, 0);
        return rig.frame({.eye = {1000, 0, -double{gone}}, .fovY = 1.5F, .near = 0.1F, .aspect = 1.5F});
    };
    const auto kSquares = [](const SceneFrame& frame) {
        return frame.lightShadows.slots;
    };
    const auto kIn = [](const SceneFrame& frame, const ShadowSlot& slot, world::EntityHandle entity, bool still) {
        const auto kAll = std::span{frame.lightShadows.casters}.subspan(slot.firstCaster, slot.casterCount);
        return std::ranges::contains(
            still ? kAll.first(slot.stillCount) : kAll.subspan(slot.stillCount), entity, &SceneDraw::entity);
    };
    static_cast<void>(kGoOn(0));
    const std::vector<ShadowSlot> kAtFirst = kSquares(kGoOn(0));
    RAWFRAME_EXPECT(kAtFirst.size() == 6);
    for (int each = 0; each < 40; ++each) {
        const SceneFrame& kFrame = kGoOn(0);
        // The square below it holds all three; the table and the cup stand.
        const ShadowSlot& kBelow = kFrame.lightShadows.slots[3];
        RAWFRAME_EXPECT(kBelow.casterCount == 3 && kBelow.stillCount == 2 && kIn(kFrame, kBelow, kTable, true) &&
                        kIn(kFrame, kBelow, kCup, true));
        for (std::size_t face = 0; face < 6; ++face) {
            RAWFRAME_EXPECT(kFrame.lightShadows.slots[face].still == kAtFirst[face].still);
        }
    }
    // The cup is taken away over the table: the square is another one, and
    // from then on the same, the cup drawn into it anew.
    const std::uint64_t kWithout = kGoOn(0.2F).lightShadows.slots[3].still;
    RAWFRAME_EXPECT(kWithout != kAtFirst[3].still);
    const SceneFrame& kTaken = kGoOn(0.4F);
    RAWFRAME_EXPECT(kTaken.lightShadows.slots[3].still == kWithout && kTaken.lightShadows.slots[3].stillCount == 1 &&
                    kIn(kTaken, kTaken.lightShadows.slots[3], kCup, false));
    // Put down, it joins the table after a while, and once.
    std::vector<std::uint64_t> after;
    for (int each = 0; each < 40; ++each) {
        after.push_back(kGoOn(0.4F).lightShadows.slots[3].still);
    }
    RAWFRAME_EXPECT(after.front() == kWithout && after.back() != kWithout && std::ranges::unique(after).size() == 38 &&
                    kGoOn(0.4F).lightShadows.slots[3].stillCount == 2);
    // Six cups put down at once around another lamp, one on each side, join
    // their squares over two frames.
    Rig round;
    const world::EntityHandle kMiddle = *round.world.create();
    RAWFRAME_EXPECT(round.world.insertErased(kMiddle, *round.schema->find(kPointId), &light).has_value() &&
                    round.world.insert(kMiddle, *round.schema->key<physics3d::Pose3D>(), {.z = -10}).has_value());
    std::vector<world::EntityHandle> cups;
    for (int each = 0; each < 6; ++each) {
        cups.push_back(round.spawn(Model{.mesh = kBox, .scaleX = 0.1F, .scaleY = 0.1F, .scaleZ = 0.1F}, {}));
    }
    std::vector<std::ptrdiff_t> joined;
    for (int each = 0; each < 40; ++each) {
        const double kOut = each < 2 ? 1 + (0.5 * each) : 2;
        for (std::size_t at = 0; at < cups.size(); ++at) {
            const double kWay = at % 2 == 0 ? kOut : -kOut;
            RAWFRAME_EXPECT(
                round.world
                    .insert(
                        cups[at],
                        *round.schema->key<physics3d::Pose3D>(),
                        {.x = at / 2 == 0 ? kWay : 0, .y = at / 2 == 1 ? kWay : 0, .z = -10 + (at / 2 == 2 ? kWay : 0)})
                    .has_value());
        }
        joined.push_back(std::ranges::count(
            round.frame({.fovY = 1.5F, .near = 0.1F, .aspect = 1.5F}).lightShadows.slots, 1U, &ShadowSlot::stillCount));
    }
    const auto kFirst = std::ranges::find(joined, 4);
    RAWFRAME_EXPECT(joined[2] == 0 && kFirst != joined.end() && std::next(kFirst) != joined.end() &&
                    *std::prev(kFirst) == 0 && *std::next(kFirst) == 6 && joined.back() == 6);
}

RAWFRAME_TEST(AMeshIsDrawnAndCastsByItsPieces) {
    // Three rocks in a row in one mesh, a piece each, and one triangle for each
    // from where eight millimeters are not seen.
    mesh::Shape row;
    for (std::uint32_t rock = 0; rock < 3; ++rock) {
        const mesh::Shape kRockShape = rockShape();
        for (const mesh::Vector3& kPlace : kRockShape.positions) {
            row.positions.push_back({kPlace[0] - 12 + (12 * static_cast<float>(rock)), kPlace[1], kPlace[2]});
        }
        for (const std::uint32_t kIndex : kRockShape.indices) {
            row.indices.push_back((rock * 4) + kIndex);
        }
    }
    row.parts = {{.firstIndex = 0, .indexCount = 36}};
    mesh::Mesh made = *mesh::cooked(row);
    made.parts.front().pieces = 6;
    for (std::uint32_t rock = 0; rock < 3; ++rock) {
        mesh::Piece piece{.firstIndex = 36 + (3 * rock),
                          .indexCount = 3,
                          .center = {-12 + (12 * static_cast<float>(rock)), 0, 0},
                          .radius = std::numbers::sqrt3_v<float>,
                          .error = 0.008F,
                          .beneath = 1};
        made.pieces.push_back(piece);
        made.coarser.insert(made.coarser.end(), {rock * 4, (rock * 4) + 2, (rock * 4) + 1});
        piece = {.firstIndex = 12 * rock, .indexCount = 12, .center = piece.center, .radius = piece.radius};
        made.pieces.push_back(piece);
    }
    RAWFRAME_EXPECT(mesh::validate(made).has_value());
    Rig rig;
    rig.scene = *Scene::create(*rig.schema,
                               {.models = {kModelId},
                                .points = {kPointId},
                                .meshes = {{.id = kRock, .mesh = std::make_shared<const mesh::Mesh>(made)}}});
    rig.spawn(Model{.mesh = kRock}, physics3d::Pose3D{.z = -10, .qw = 1});
    // A lamp over the left one, which lies beside the view.
    const world::EntityHandle kLamp = *rig.world.create();
    PointLight light{.lumens = 800, .range = 8, .color = 0xFFFFFFFF, .shadows = true};
    RAWFRAME_EXPECT(rig.world.insertErased(kLamp, *rig.schema->find(kPointId), &light).has_value());
    RAWFRAME_EXPECT(
        rig.world.insert(kLamp, *rig.schema->key<physics3d::Pose3D>(), {.x = -12, .y = 3, .z = -10}).has_value());
    using Taken = std::set<std::pair<std::uint32_t, std::uint32_t>>;
    const auto kTaken = [](std::span<const SceneDraw> draws) {
        Taken taken;
        for (const SceneDraw& kDraw : draws) {
            taken.emplace(kDraw.firstIndex, kDraw.indexCount);
        }
        return taken;
    };
    const auto kFrame = [&rig](float lines) -> const SceneFrame& {
        return rig.frame({.fovY = 1, .near = 0.1F, .aspect = 1.5F, .lines = lines});
    };
    // The view has the middle one, the lamp the left one, whole both; the sun,
    // whose texels are larger, the triangles of the middle one and of the right
    // one, which stands before it in the sun.
    const SceneFrame& kNear = kFrame(1080);
    const std::vector<ShadowSlot> kSquares = kNear.lightShadows.slots;
    RAWFRAME_EXPECT(kTaken(kNear.draws) == (Taken{{12, 12}}) &&
                    kTaken(kNear.lightShadows.casters) == (Taken{{0, 12}}) &&
                    kTaken(kNear.shadows.casters) == (Taken{{39, 6}}));
    // In a picture of few lines it is a triangle, and casts by no more than
    // that. It stands to the lamp all the same, in a square drawn anew.
    const SceneFrame& kSmall = kFrame(100);
    RAWFRAME_EXPECT(kTaken(kSmall.draws) == (Taken{{39, 3}}) &&
                    kTaken(kSmall.lightShadows.casters) == (Taken{{36, 3}}));
    RAWFRAME_EXPECT(kSquares.size() == 6 && kSmall.lightShadows.slots.size() == 6 &&
                    kSquares[3].still != kSmall.lightShadows.slots[3].still &&
                    kSmall.lightShadows.slots[3].stillCount == 1);
}

RAWFRAME_TEST(ProbesInViewAreOrderedAsAPointTakesThemAndClustered) {
    // Far from the origin, so the boxes are placed relative to the eye.
    constexpr double kX = 100000;
    const auto kAt = [](double x, double y, double z) {
        return physics3d::Pose3D{.x = kX + x, .y = y, .z = z, .qw = 1};
    };
    const auto kPlace = [&kAt](Rig& rig, ReflectionProbe probe, double x, double z, float turnedY = 0) {
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kProbeId), &probe).has_value());
        physics3d::Pose3D posed = kAt(x, 0, z);
        posed.qy = turnedY;
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), posed).has_value());
    };
    const auto kRoom = [&kPlace](Rig& rig) {
        // A hall; a closet in it, smaller; a stage overlapping the hall's
        // side, of a higher priority; and four that are no probe in view:
        // one with no picture, one with no size, one behind the eye, and one
        // farther off than a float's square holds.
        kPlace(rig, {.halfX = 10, .halfY = 10, .halfZ = 10, .intensity = 1, .environment = 0xe1}, 0, -10);
        kPlace(rig, {.halfX = 2, .halfY = 2, .halfZ = 2, .intensity = 1, .environment = 0xe2}, 0, -10);
        kPlace(
            rig, {.halfX = 3, .halfY = 3, .halfZ = 3, .intensity = 2, .priority = 1, .environment = 0xe3}, 8, -10, 1);
        kPlace(rig, {.halfX = 50, .halfY = 50, .halfZ = 50, .intensity = 1}, 0, 0);
        kPlace(rig, {.halfX = 50, .halfY = 0, .halfZ = 50, .intensity = 1, .environment = 0xe4}, 0, 0);
        kPlace(rig, {.halfX = 2, .halfY = 2, .halfZ = 2, .intensity = 1, .environment = 0xe5}, 0, 60);
        kPlace(rig, {.halfX = 2, .halfY = 2, .halfZ = 2, .intensity = 1, .environment = 0xe6}, 0, -1e30);
    };
    Rig rig;
    kRoom(rig);
    rig.spawn(Model{.mesh = kBox, .color = 0xFF0000FF}, kAt(0, 0, -10));
    SceneFrame frame = rig.frame({.eye = {kX, 0, 0}, .fovY = 1.5F});
    RAWFRAME_EXPECT(frame.probes.size() == 3 && frame.probesOverLimit == 0);
    if (frame.probes.size() != 3) {
        return;
    }
    // The higher priority first, then the smaller box.
    RAWFRAME_EXPECT(frame.probes[0].environment == 0xe3 && frame.probes[1].environment == 0xe2 &&
                    frame.probes[2].environment == 0xe1 && near(frame.probes[0].intensity, 2));
    // Turned as its entity is.
    RAWFRAME_EXPECT(near(frame.probes[0].turn[1], 0.7071F) && near(frame.probes[0].turn[3], 0.7071F) &&
                    frame.probes[1].turn == (std::array<float, 4>{0, 0, 0, 1}));
    // Placed relative to the eye, as the draws are.
    for (const SceneProbe& kProbe : frame.probes) {
        RAWFRAME_EXPECT(near(kProbe.position[2], -10) && std::abs(kProbe.position[0]) <= 8);
    }
    // Each is named by clusters, after the lights and the decals there, in
    // the order a point takes them; the closet's clusters name the hall too.
    std::array<std::size_t, 3> named{};
    bool ordered = true;
    bool shared = false;
    for (std::size_t at = 0; at + 3 < frame.clusters.ranges.size(); at += 4) {
        const std::size_t kFirst =
            frame.clusters.ranges[at] + frame.clusters.ranges[at + 1] + frame.clusters.ranges[at + 2];
        std::vector<std::uint32_t> held;
        for (std::size_t each = 0; each < frame.clusters.ranges[at + 3]; ++each) {
            held.push_back(frame.clusters.indices[kFirst + each]);
            named[held.back()] += 1;
        }
        ordered = ordered && std::ranges::is_sorted(held);
        shared = shared || (std::ranges::contains(held, 1U) && std::ranges::contains(held, 2U));
    }
    RAWFRAME_EXPECT(ordered && shared && named[0] > 0 && named[1] > 0 && named[2] > named[1]);
    // As a probe's bake sees the scene: none, in the list or the clusters.
    withoutProbes(frame);
    std::size_t left = 0;
    for (std::size_t at = 3; at < frame.clusters.ranges.size(); at += 4) {
        left += frame.clusters.ranges[at];
    }
    RAWFRAME_EXPECT(frame.probes.empty() && left == 0);
    // Ten equal closets across a hall are taken in one order from either side
    // of them, and the hall after them wherever they all are.
    Rig row;
    for (int at = 0; at < 10; ++at) {
        kPlace(row,
               {.halfX = 2, .halfY = 2, .halfZ = 2, .intensity = 1, .environment = 0xd0U + at},
               at % 2 == 0 ? 1 : -1,
               -10);
    }
    kPlace(row, {.halfX = 10, .halfY = 10, .halfZ = 10, .intensity = 1, .environment = 0xe1}, 0, -10);
    const auto kOrder = [&](double x) {
        const SceneFrame& kFrame = row.frame({.eye = {kX + x, 0, 0}, .fovY = 1.5F});
        RAWFRAME_EXPECT(kFrame.clusterOverflow == 0);
        std::vector<std::uint64_t> order;
        for (const SceneProbe& kProbe : kFrame.probes) {
            order.push_back(kProbe.environment);
        }
        return order;
    };
    const std::vector<std::uint64_t> kLeft = kOrder(-4);
    RAWFRAME_EXPECT(kLeft.size() == 11 && kLeft.back() == 0xe1 && kLeft == kOrder(4));
    // Over the limit, the farthest from the eye are left out and counted.
    Rig few{{.maximumProbes = 2}};
    kRoom(few);
    const SceneFrame& kFew = few.frame({.eye = {kX, 0, 0}, .fovY = 1.5F});
    RAWFRAME_EXPECT(kFew.probes.size() == 2 && kFew.probesOverLimit == 1 && kFew.probes[0].environment == 0xe2 &&
                    kFew.probes[1].environment == 0xe1);
}

RAWFRAME_TEST(DecalsInViewArePlacedIntoTheirBoxesAndClustered) {
    // Far from the origin, so the boxes are placed relative to the eye.
    constexpr double kX = 100000;
    const auto kPlace = [](Rig& rig, Decal decal, double x, double z, std::array<float, 4> turn) {
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kDecalId), &decal).has_value());
        const physics3d::Pose3D kPose{
            .x = kX + x, .y = 0, .z = z, .qx = turn[0], .qy = turn[1], .qz = turn[2], .qw = turn[3]};
        RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), kPose).has_value());
    };
    const float kHalfTurn = std::sqrt(0.5F);
    const auto kYard = [&](Rig& rig) {
        // Ahead, square to the World, with normals and a roughness past
        // one; ahead, turned a quarter about up; and four that are no decal
        // in view: behind the eye, with no texture, with no depth, and with
        // a roughness not a number.
        kPlace(rig,
               {.halfX = 1,
                .halfY = 1,
                .halfZ = 0.5F,
                .color = 0xFF000080,
                .texture = 0xd1,
                .normal = 0xb1,
                .roughness = 2},
               0,
               -10,
               {0, 0, 0, 1});
        kPlace(rig, {.halfX = 2, .halfY = 1, .halfZ = 1, .texture = 0xd2}, 5, -10, {0, kHalfTurn, 0, kHalfTurn});
        kPlace(rig, {.halfX = 1, .halfY = 1, .halfZ = 1, .texture = 0xd3}, 0, 30, {0, 0, 0, 1});
        kPlace(rig, {.halfX = 1, .halfY = 1, .halfZ = 1}, 0, -10, {0, 0, 0, 1});
        kPlace(rig, {.halfX = 1, .halfY = 1, .halfZ = 0, .texture = 0xd4}, 0, -10, {0, 0, 0, 1});
        kPlace(rig,
               {.halfX = 1, .halfY = 1, .halfZ = 1, .texture = 0xd5, .roughness = std::nanf("")},
               0,
               -10,
               {0, 0, 0, 1});
    };
    Rig rig;
    kYard(rig);
    const SceneFrame& kFrame = rig.frame({.eye = {kX, 0, 0}, .fovY = 1.5F});
    RAWFRAME_EXPECT(kFrame.decals.size() == 2 && kFrame.decalsCulled == 4 && kFrame.decalsOverLimit == 0);
    if (kFrame.decals.size() != 2) {
        return;
    }
    const auto kInto = [](const SceneDecal& decal, std::array<float, 3> place) {
        std::array<float, 3> into{};
        for (std::size_t row = 0; row < 3; ++row) {
            into[row] = decal.toBox[12 + row];
            for (std::size_t column = 0; column < 3; ++column) {
                into[row] += decal.toBox[(column * 4) + row] * place[column];
            }
        }
        return into;
    };
    const SceneDecal& kSquare = kFrame.decals[0];
    const SceneDecal& kTurned = kFrame.decals[1];
    const auto kMiddle = kInto(kSquare, {0, 0, -10});
    const auto kSide = kInto(kSquare, {1, 0, -10});
    const auto kBack = kInto(kSquare, {0, 0, -10.5F});
    RAWFRAME_EXPECT(near(kMiddle[0], 0) && near(kMiddle[1], 0) && near(kMiddle[2], 0) && near(kSide[0], 1) &&
                    near(kBack[2], -1));
    // A quarter turn about up takes its +X to the World's -Z.
    const auto kTurnedSide = kInto(kTurned, {5, 0, -12});
    RAWFRAME_EXPECT(near(kTurnedSide[0], 1, 1e-3F) && near(kTurnedSide[1], 0, 1e-3F) && near(kTurnedSide[2], 0, 1e-3F));
    RAWFRAME_EXPECT(near(kSquare.color[0], 1) && near(kSquare.color[1], 0) && near(kSquare.color[3], 128.0F / 255) &&
                    kSquare.texture == 0xd1 && kTurned.texture == 0xd2);
    // Its normals' texture, and its roughness at most one; the other's
    // none, leaving the surface's.
    RAWFRAME_EXPECT(kSquare.normal == 0xb1 && kSquare.roughness == 1 && kTurned.normal == 0 && kTurned.roughness == 0);
    // Each is named by clusters, after the lights there.
    std::size_t named = 0;
    for (std::size_t at = 0; at + 3 < kFrame.clusters.ranges.size(); at += 4) {
        named += kFrame.clusters.ranges[at + 2];
    }
    RAWFRAME_EXPECT(named > 0);
    // Past the limit, the later are left out and counted.
    Rig few{{.maximumDecals = 1}};
    kYard(few);
    const SceneFrame& kFew = few.frame({.eye = {kX, 0, 0}, .fovY = 1.5F});
    RAWFRAME_EXPECT(kFew.decals.size() == 1 && kFew.decalsOverLimit == 1 && kFew.decals[0].texture == 0xd1);
}
