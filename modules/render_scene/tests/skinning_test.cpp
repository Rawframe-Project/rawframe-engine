// Skinned models: a skinned mesh whose entity was played is drawn
// with a palette, each joint its bone as posed after its inverse bind, the
// bone found by its target whatever the skeleton's order; one not played,
// or whose skeleton lacks a joint's bone, is drawn as its mesh was bound;
// a posed model carries the frame before's palette for its motion;
// the frame's palette has a limit; and only what a frame shows, or a shadow
// or a mirror of it, is posed, from a copy that no step of the World touches.

#include "rawframe/animation/instance.h"
#include "rawframe/base/platform.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/test/test.h"
#include "rawframe/world_animation/figures.h"
#include "scene_rig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>
#if RAWFRAME_THREADS
#include <thread>
#endif

using namespace rawframe;
using namespace rawframe::render_scene;
using namespace rawframe::render_scene::test_rig;

namespace {

constexpr std::uint64_t kLeg = 0x1e6;
constexpr base::Bits128 kHip{1, 1};
constexpr base::Bits128 kKnee{2, 2};

/// The rig's rock skinned to a hip and a knee, the knee's bind a meter up;
/// every vertex follows the hip.
std::shared_ptr<const mesh::Mesh> leg() {
    mesh::Shape made = rockShape();
    constexpr std::array<float, 16> kIdentity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::array<float, 16> lowered = kIdentity;
    lowered[13] = -1;
    made.skin.joints = {{.bone = kHip, .inverseBind = kIdentity}, {.bone = kKnee, .inverseBind = lowered}};
    made.skin.influences.assign(made.positions.size(), {0, 1, 0, 0});
    made.skin.weights.assign(made.positions.size(), {1, 0, 0, 0});
    return std::make_shared<const mesh::Mesh>(*mesh::cooked(made));
}

constexpr std::uint64_t kSheet = 0x5E;

/// A square a meter a side, flat, about its middle.
std::shared_ptr<const mesh::Mesh> sheet() {
    mesh::Mesh made{.positions = {{-0.5F, 0, -0.5F}, {0.5F, 0, -0.5F}, {0.5F, 0, 0.5F}, {-0.5F, 0, 0.5F}},
                    .indices = {0, 2, 1, 0, 3, 2}};
    made.parts.push_back({.firstIndex = 0, .indexCount = 6});
    return std::make_shared<const mesh::Mesh>(std::move(made));
}

/// Poses as an animation would leave them, for the entities given one.
class Poses final : public world_animation::ShownPoses {
public:
    std::map<world::EntityHandle, animation::Pose> poses;
    std::vector<base::Bits128> skeleton;
    /// Whose poses were asked for.
    mutable std::set<world::EntityHandle> asked;
    /// How far up what hangs on a figure takes its hip, and by how much it was asked for
    /// on each, and where that stood.
    double lifts = 0;
    mutable std::map<world::EntityHandle, std::pair<double, world_animation::Standing>> hung;

    world_animation::ShownPose shown(world::EntityHandle entity) const noexcept override {
        asked.insert(entity);
        const auto kFound = poses.find(entity);
        return {.last = kFound == poses.end() ? nullptr : &kFound->second};
    }
    std::span<const base::Bits128> bones(world::EntityHandle entity) const noexcept override {
        return poses.contains(entity) ? std::span<const base::Bits128>{skeleton} : std::span<const base::Bits128>{};
    }
    void hang(world::EntityHandle entity,
              const world_animation::Standing& standing,
              double weight,
              animation::Pose& shown) const override {
        hung[entity] = {weight, standing};
        animation::Transform hip = shown.bone(1);
        hip.translation[1] += lifts;
        shown.set(1, hip);
        shown.stand();
    }
};

/// The knee first, a meter up and turned a quarter about z; the hip five
/// meters along x.
void pose(Poses& poses, world::EntityHandle entity) {
    poses.skeleton = {kKnee, kHip};
    const double kHalf = std::sqrt(0.5);
    animation::Pose& made = poses.poses[entity];
    // Neither hangs on the other.
    made = *animation::bindPose(
        {.bones = {{.target = kKnee,
                    .name = "knee",
                    .parent = std::nullopt,
                    .bind = {.translation = {0, 1, 0}, .rotation = {0, 0, kHalf, kHalf}}},
                   {.target = kHip, .name = "hip", .parent = std::nullopt, .bind = {.translation = {5, 0, 0}}}},
         .rootMotion = std::nullopt});
}

std::unique_ptr<Scene> sceneOf(const Rig& rig, SceneLimits limits = {}) {
    return *Scene::create(*rig.schema,
                          {.models = {kModelId}, .meshes = {{.id = kLeg, .mesh = leg()}}, .limits = limits});
}

} // namespace

RAWFRAME_TEST(AJointIsItsBonePosedAfterItsInverseBind) {
    Rig rig;
    const world::EntityHandle kLegged = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = -10, .qw = 1});
    auto scene = sceneOf(rig);
    Poses poses;
    pose(poses, kLegged);
    scene->extract(rig.world, &poses);
    RAWFRAME_EXPECT(scene->extracted().size() == 1 && scene->extracted()[0].joints == 2);
    // Its draws name the frame's palette, which holds it.
    const SceneFrame& kFrame = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.drawn == 1 && kFrame.skinned == 1 && kFrame.palette.size() == 2);
    RAWFRAME_EXPECT(!kFrame.draws.empty() && kFrame.draws[0].palette == 0 && kFrame.draws[0].joints == 2);
    const std::span<const Matrix> kPalette = scene->extractedPalette();
    RAWFRAME_EXPECT(kPalette.size() == 2);
    if (kPalette.size() != 2) {
        return;
    }
    // The hip's: five meters along x, unturned.
    RAWFRAME_EXPECT(near(kPalette[0][0], 1) && near(kPalette[0][12], 5) && near(kPalette[0][13], 0));
    // The knee's: lowered to its bone, turned a quarter, raised back; a
    // point at the knee's bind stays where the posed knee is.
    RAWFRAME_EXPECT(near(kPalette[1][0], 0) && near(kPalette[1][1], 1) && near(kPalette[1][4], -1));
    RAWFRAME_EXPECT(near(kPalette[1][12], 1) && near(kPalette[1][13], 1) && near(kPalette[1][14], 0));
    RAWFRAME_EXPECT(kFrame.palette[1] == kPalette[1]);
}

RAWFRAME_TEST(AModelNotPosedIsDrawnAsItsMeshWasBound) {
    Rig rig;
    const world::EntityHandle kLegged = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = -10, .qw = 1});
    const world::EntityHandle kOther = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = -12, .qw = 1});
    auto scene = sceneOf(rig);
    // No animation; then one that played only the first.
    scene->extract(rig.world);
    RAWFRAME_EXPECT(scene->extracted()[0].joints == 0);
    Poses poses;
    pose(poses, kLegged);
    scene->extract(rig.world, &poses);
    std::size_t posedModels = 0;
    for (const ModelInstance& kInstance : scene->extracted()) {
        posedModels += kInstance.joints != 0 ? 1 : 0;
        RAWFRAME_EXPECT(kInstance.entity != kOther || kInstance.joints == 0);
    }
    RAWFRAME_EXPECT(posedModels == 1);
    // A skeleton without the knee: drawn as bound.
    Poses kneeless;
    pose(kneeless, kLegged);
    kneeless.skeleton = {base::Bits128{9, 9}, kHip};
    scene->extract(rig.world, &kneeless);
    const SceneFrame& kFrame = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.drawn == 2 && kFrame.skinned == 0 && kFrame.palette.empty());
    // The same skeleton again finds the knee.
    scene->extract(rig.world, &poses);
    RAWFRAME_EXPECT(scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1}).skinned == 1);
}

RAWFRAME_TEST(AFramesPaletteHasALimit) {
    Rig rig;
    const world::EntityHandle kLegged = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = -10, .qw = 1});
    auto scene = sceneOf(rig, {.maximumPalette = 1});
    Poses poses;
    pose(poses, kLegged);
    scene->extract(rig.world, &poses);
    const SceneFrame& kFrame = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.drawn == 1 && kFrame.skinned == 0 && kFrame.paletteOverLimit == 1 &&
                    kFrame.palette.empty() && kFrame.draws[0].joints == 0);
}

RAWFRAME_TEST(APosedModelCarriesThePaletteItWasPosedWithBefore) {
    Rig rig;
    const world::EntityHandle kLegged = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = -10, .qw = 1});
    auto scene = sceneOf(rig);
    Poses poses;
    pose(poses, kLegged);
    // The first frame: posed for the first time, its motion measured from
    // its own palette.
    scene->extract(rig.world, &poses);
    const SceneFrame& kFirst = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kFirst.palette.size() == 2 && !kFirst.draws.empty() && kFirst.draws[0].previousPalette == 0);
    const Matrix kHipBefore = kFirst.palette[0];
    // The hip steps a meter on: this frame's palette, then the last's.
    poses.poses[kLegged].set(1, {.translation = {6, 0, 0}});
    poses.poses[kLegged].stand();
    scene->extract(rig.world, &poses);
    const SceneFrame& kSecond = scene->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kSecond.palette.size() == 4 && !kSecond.draws.empty());
    if (kSecond.palette.size() != 4 || kSecond.draws.empty()) {
        return;
    }
    RAWFRAME_EXPECT(kSecond.draws[0].palette == 0 && kSecond.draws[0].previousPalette == 2);
    RAWFRAME_EXPECT(near(kSecond.palette[0][12], 6) && kSecond.palette[2] == kHipBefore);
    // Without the room for both, it is drawn as bound.
    auto tight = sceneOf(rig, {.maximumPalette = 3});
    tight->extract(rig.world, &poses);
    static_cast<void>(tight->queue({.fovY = 1, .near = 0.1F, .aspect = 1}));
    tight->extract(rig.world, &poses);
    const SceneFrame& kTight = tight->queue({.fovY = 1, .near = 0.1F, .aspect = 1});
    RAWFRAME_EXPECT(kTight.paletteOverLimit == 1 && kTight.palette.empty());
}

RAWFRAME_TEST(AFigureIsPosedForThePictureThatShowsIt) {
    // Before the eye; behind it, where the light comes from; and behind it out of reach.
    Rig rig;
    const world::EntityHandle kAhead = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = -10, .qw = 1});
    const world::EntityHandle kBehind = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = 4, .qw = 1});
    const world::EntityHandle kFar = rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.z = 900, .qw = 1});
    Sun sun{.directionY = -0.5F, .directionZ = -1, .illuminance = 1000};
    const world::EntityHandle kSun = *rig.world.create();
    RAWFRAME_EXPECT(rig.world.insertErased(kSun, *rig.schema->find(kSunId), &sun).has_value());
    const std::unique_ptr<Scene> kScene =
        *Scene::create(*rig.schema,
                       {.models = {kModelId},
                        .sun = kSunId,
                        .mirror = kMirrorId,
                        .meshes = {{.id = kLeg, .mesh = leg()}, {.id = kSheet, .mesh = sheet()}}});
    Poses poses;
    for (const world::EntityHandle kEach : {kAhead, kBehind, kFar}) {
        pose(poses, kEach);
        poses.poses[kEach].set(1, {.translation = {static_cast<double>(kEach.slot + 20), 0, 0}});
        poses.poses[kEach].stand();
    }
    // Whether each of `draws` that is `entity` is posed as its hip stands.
    const auto kStands = [](const SceneFrame& frame, std::span<const SceneDraw> draws, world::EntityHandle entity) {
        std::size_t found = 0;
        for (const SceneDraw& kDraw : draws) {
            if (kDraw.entity == entity) {
                const bool kPosed = kDraw.joints == 2 && kDraw.previousPalette + 2 <= frame.palette.size() &&
                                    near(frame.palette[kDraw.palette][12], static_cast<float>(entity.slot + 20));
                found += kPosed ? 1 : 0;
                RAWFRAME_EXPECT(kPosed);
            }
        }
        return found > 0;
    };
    const SceneCamera kLooks{.fovY = 1, .near = 0.1F, .aspect = 1};
    SceneCamera turned = kLooks;
    turned.yaw = std::numbers::pi_v<float>;
    turned.eye = {0.25, 0, 0};
    kScene->extract(rig.world, &poses);
    const SceneFrame& kFirst = kScene->queue(kLooks);
    RAWFRAME_EXPECT(kFirst.drawn == 1 && kStands(kFirst, kFirst.draws, kAhead));
    RAWFRAME_EXPECT(kStands(kFirst, kFirst.shadows.casters, kBehind));
    RAWFRAME_EXPECT((poses.asked == std::set{kAhead, kBehind}));
    // Where that picture had the far one, had it shown it: past its edge.
    const std::array<float, 3> kWas = clipOf(kFirst.projection, clipOf(kFirst.view, {0, 0, 900}));
    // Turned about, a step aside, it stands right in its first picture. It has not moved, by
    // itself, and by the camera's motion it comes from where it would have been.
    kScene->extract(rig.world, &poses);
    const SceneFrame& kTurned = kScene->queue(turned);
    RAWFRAME_EXPECT(kStands(kTurned, kTurned.draws, kFar) && kStands(kTurned, kTurned.draws, kBehind));
    RAWFRAME_EXPECT(kTurned.temporal.history);
    for (const SceneDraw& kDraw : kTurned.draws) {
        RAWFRAME_EXPECT(kDraw.palette == kDraw.previousPalette && kDraw.previous == kDraw.model);
        const std::array<float, 3> kFrom = clipOf(kTurned.temporal.previousViewProjection,
                                                  {kDraw.previous[12], kDraw.previous[13], kDraw.previous[14]});
        for (std::size_t axis = 0; axis < 3 && kDraw.entity == kFar; ++axis) {
            RAWFRAME_EXPECT(std::abs(kFrom[axis] - kWas[axis]) < 0.01F);
        }
    }
    // In the dark, only a mirror before the eye shows what is behind it.
    RAWFRAME_EXPECT(rig.world.destroy(kSun).has_value() && rig.world.destroy(kFar).has_value());
    const world::EntityHandle kGlass = rig.spawn({.mesh = kSheet, .scaleX = 4, .scaleZ = 4},
                                                 physics3d::Pose3D{.z = -3, .qx = 0.70710678F, .qw = 0.70710678F});
    Mirror mirror{.resolution = 0.5F};
    RAWFRAME_EXPECT(rig.world.insertErased(kGlass, *rig.schema->find(kMirrorId), &mirror).has_value());
    poses.asked.clear();
    kScene->extract(rig.world, &poses);
    const SceneFrame& kSeen = kScene->queue(kLooks);
    RAWFRAME_EXPECT(kSeen.mirror.has_value() && !std::ranges::contains(kSeen.draws, kBehind, &SceneDraw::entity) &&
                    kStands(*kSeen.mirror->frame, kSeen.mirror->frame->draws, kBehind));
}

RAWFRAME_TEST(WhatHangsOnAFigureIsHungWhereAPictureShowsItLarge) {
    // Large in the picture; half as large as one that has all of it; small; and out of it.
    Rig rig;
    const auto kAt = [&rig](double x, double z) {
        return rig.spawn(Model{.mesh = kLeg, .scaleX = 2, .scaleY = 2, .scaleZ = 2},
                         physics3d::Pose3D{.x = x, .z = z, .qw = 1});
    };
    const world::EntityHandle kLarge = kAt(0, -10);
    const world::EntityHandle kLess = kAt(2, -74);
    const world::EntityHandle kSmall = kAt(-8, -150);
    const world::EntityHandle kOut = kAt(0, 30);
    Poses poses;
    poses.lifts = 0.25;
    for (const world::EntityHandle kEach : {kLarge, kLess, kSmall, kOut}) {
        pose(poses, kEach);
        poses.poses[kEach].set(1, {});
        poses.poses[kEach].stand();
    }
    const auto kScene = sceneOf(rig);
    kScene->blow({.velocity = {3, 0}});
    kScene->extract(rig.world, &poses);
    const SceneFrame& kFrame = kScene->queue({.fovY = 1, .near = 0.1F, .aspect = 1, .lines = 1080});
    for (const auto& [kEntity, kHung] : poses.hung) {
        std::printf("figure %u hung by %.2f\n", kEntity.slot, kHung.first);
    }
    RAWFRAME_EXPECT(poses.asked.contains(kSmall) && !poses.asked.contains(kOut));
    RAWFRAME_EXPECT(poses.hung.size() == 2 && poses.hung.contains(kLarge) && poses.hung.contains(kLess));
    RAWFRAME_EXPECT(poses.hung[kLarge].first == 1 && poses.hung[kLess].first > 0.1 && poses.hung[kLess].first < 0.9);
    RAWFRAME_EXPECT(poses.hung[kLarge].second.position == (std::array<double, 3>{0, 0, -10}) &&
                    poses.hung[kLarge].second.scale == 2 && poses.hung[kLarge].second.wind[0] == 3);
    for (const SceneDraw& kDraw : kFrame.draws) {
        RAWFRAME_EXPECT(near(kFrame.palette[kDraw.palette][13], kDraw.entity == kSmall ? 0.0F : 0.25F));
    }
}

RAWFRAME_TEST(AFrameIsQueuedBesideTheStepsThatFollowIt) {
    // Walkers of two graphs, drawn between their steps, while the World goes on: it steps
    // once or twice, gives some the other graph, and loses one now and then. The picture is
    // that of a scene queued before the World went on.
    using namespace animation;
    const Skeleton kLegs{.bones = {Bone{.target = kHip, .name = "hip", .parent = std::nullopt, .bind = {}},
                                   Bone{.target = kKnee, .name = "knee", .parent = BoneIndex{0}, .bind = {}}}};
    constexpr base::Bits128 kSkeleton{7, 7};
    const auto kGoing = [&kLegs, kSkeleton](double far, double seconds) {
        const std::vector<NamedClip> kClips{
            {{8, 8},
             std::make_shared<const Clip>(
                 Clip{.skeleton = kSkeleton,
                      .duration = seconds,
                      .loop = Loop::Loop,
                      .tracks = {Track{.bone = kHip,
                                       .channel = Channel::Translation,
                                       .keys = {Key{.value = {}}, Key{.time = seconds / 2, .value = {far, 0, 0}}}}}})}};
        return *CompiledGraph::compile(Graph{.parameters = {},
                                             .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = {8, 8}}},
                                                       GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
                                             .presentation = {}},
                                       kLegs,
                                       kSkeleton,
                                       kClips);
    };
    const std::unique_ptr<world_animation::WorldAnimation> kPlays = *world_animation::WorldAnimation::create(
        {.animators = {{.id = 1, .graph = kGoing(0.5, 1.0)}, {.id = 2, .graph = kGoing(-0.3, 0.7)}}});
    Rig rig;
    RAWFRAME_EXPECT(kPlays->bind(*rig.schema).has_value());
    std::vector<world::EntityHandle> walkers;
    const auto kAnimator = *rig.schema->key<world_animation::Animator>();
    for (int each = 0; each < 24; ++each) {
        walkers.push_back(
            rig.spawn(Model{.mesh = kLeg}, physics3d::Pose3D{.x = (each % 6) - 2.5, .z = -10.0 - (each / 6), .qw = 1}));
        RAWFRAME_EXPECT(
            rig.world.insert(walkers.back(), kAnimator, {.graph = 1U + (static_cast<unsigned>(each) % 2)}).has_value());
    }
    const auto kBeside = sceneOf(rig);
    const auto kInRow = sceneOf(rig);
    world_animation::Figures besideFigures;
    world_animation::Figures inRowFigures;
    const SceneCamera kLooks{.fovY = 1, .near = 0.1F, .aspect = 1};
    const auto kStep = [&] {
        RAWFRAME_EXPECT(kPlays->play(rig.world, *world::TickRate::of(60)).has_value());
    };
    kPlays->show(0.5);
    kStep();
    for (std::size_t frame = 0; frame < 40; ++frame) {
        for (const auto& [kScene, kFigures] :
             {std::pair{kBeside.get(), &besideFigures}, std::pair{kInRow.get(), &inRowFigures}}) {
            kFigures->take(*kPlays);
            kScene->extract(rig.world, kFigures);
        }
        const SceneFrame& kWanted = kInRow->queue(kLooks);
        const SceneFrame* made = nullptr;
        const auto kDraw = [&] {
            made = &kBeside->queue(kLooks);
        };
#if RAWFRAME_THREADS
        std::thread drawing{kDraw};
#endif
        if (frame % 4 == 3) {
            RAWFRAME_EXPECT(rig.world.destroy(walkers.back()).has_value());
            walkers.pop_back();
        }
        rig.world.get(walkers[frame % walkers.size()], kAnimator)->graph = 1 + (frame % 2);
        for (std::size_t step = 0; step <= frame % 3; ++step) {
            kStep();
        }
#if RAWFRAME_THREADS
        drawing.join();
#else
        kDraw();
#endif
        RAWFRAME_EXPECT(made->skinned > 0 && made->palette == kWanted.palette && made->draws == kWanted.draws);
    }
}

RAWFRAME_TEST(APosedWindowCountsAsFarAsItsBonesMayTakeIt) {
    // A pane with a reach, and past it glass on bones, whose sphere as bound stops
    // short of the pane's plane: posed, it may stand in that and show the picture too.
    constexpr std::uint64_t kFilm = 0xF1;
    Rig rig;
    const std::unique_ptr<Scene> kScene =
        *Scene::create(*rig.schema,
                       {.models = {kModelId},
                        .sun = kSunId,
                        .mirror = kMirrorId,
                        .meshes = {{.id = kLeg, .mesh = leg()}, {.id = kSheet, .mesh = sheet()}},
                        .materials = {{.id = kFilm, .blob = blending(noMaterial())}}});
    const world::EntityHandle kPane = rig.spawn({.mesh = kSheet, .scaleX = 4, .scaleZ = 4, .material = kFilm},
                                                physics3d::Pose3D{.z = -3, .qx = 0.70710678F, .qw = 0.70710678F});
    Mirror mirror{.resolution = 0.5F, .reach = 4};
    RAWFRAME_EXPECT(rig.world.insertErased(kPane, *rig.schema->find(kMirrorId), &mirror).has_value());
    const world::EntityHandle kDoor = rig.spawn(
        {.mesh = kLeg, .scaleX = 5, .scaleY = 5, .scaleZ = 5, .material = kFilm}, physics3d::Pose3D{.z = -15});
    Sun sun{.directionY = -0.5F, .directionZ = 1, .illuminance = 1000};
    RAWFRAME_EXPECT(rig.world.insertErased(*rig.world.create(), *rig.schema->find(kSunId), &sun).has_value());
    Poses poses;
    const auto kEnd = [&] {
        kScene->extract(rig.world, &poses);
        const SceneFrame& kFrame = kScene->queue({.fovY = 1, .near = 0.1F, .aspect = 1.5F});
        const bool kShows = kFrame.mirror.has_value() && kFrame.mirror->frame->shadows.count > 0;
        const SceneShadows& kShadows = kShows ? kFrame.mirror->frame->shadows : kFrame.shadows;
        return kShows ? kShadows.cascades[kShadows.count - 1].far : 0;
    };
    const float kBound = kEnd();
    RAWFRAME_EXPECT(kBound > 0 && kBound <= 12);
    pose(poses, kDoor);
    RAWFRAME_EXPECT(kEnd() > 24);
}
