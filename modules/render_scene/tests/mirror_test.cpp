// A view's mirror: which surface is it, what its view shows and leaves out,
// and that a point on the surface is where its picture has what the eye
// sees in it.

#include "rawframe/light_volume/volume.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/test/test.h"
#include "scene_rig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::render_scene;
using namespace rawframe::render_scene::test_rig;

namespace {

constexpr std::uint64_t kSheet = 0x5E;
constexpr std::uint64_t kFilm = 0xF1;
constexpr std::uint64_t kFramed = 0x5F;
constexpr std::uint64_t kRoom = 0xA0;
constexpr std::uint64_t kPieced = 0x1E;
constexpr std::uint64_t kFloor = 0xF7;

/// A square a meter a side, flat, about its middle.
std::shared_ptr<const mesh::Mesh> sheet() {
    mesh::Mesh made{.positions = {{-0.5F, 0, -0.5F}, {0.5F, 0, -0.5F}, {0.5F, 0, 0.5F}, {-0.5F, 0, 0.5F}},
                    .indices = {0, 2, 1, 0, 3, 2}};
    made.parts.push_back({.firstIndex = 0, .indexCount = 6});
    return std::make_shared<const mesh::Mesh>(std::move(made));
}

/// The sheet with one half of glass and the other its frame.
std::shared_ptr<const mesh::Mesh> framed() {
    mesh::Mesh made = *sheet();
    made.parts = {{.firstIndex = 0, .indexCount = 3, .material = kFilm}, {.firstIndex = 3, .indexCount = 3}};
    return std::make_shared<const mesh::Mesh>(std::move(made));
}

/// The rock with one triangle for all of it, nine centimeters off.
std::shared_ptr<const mesh::Mesh> pieced() {
    mesh::Mesh made = *rock();
    made.parts = {made.parts.front()};
    made.parts.front().indexCount = static_cast<std::uint32_t>(made.indices.size());
    made.parts.front().pieces = 2;
    made.coarser = {made.indices.begin(), made.indices.begin() + 3};
    const mesh::Piece kFinest{.indexCount = made.parts.front().indexCount, .radius = 1};
    made.pieces = {kFinest, kFinest};
    made.pieces.front().firstIndex = kFinest.indexCount;
    made.pieces.front().indexCount = 3;
    made.pieces.front().error = 0.09F;
    made.pieces.front().beneath = 1;
    return std::make_shared<const mesh::Mesh>(std::move(made));
}

/// A flat ground of 32 cells a side, each a meter, of one clear layer.
std::shared_ptr<const terrain::Ground> flat() {
    terrain::Ground made;
    made.terrain.columns = 33;
    made.terrain.rows = 33;
    made.terrain.heights.assign(std::size_t{33} * 33, 0);
    made.terrain.layers.push_back({.name = "ice", .material = kFilm});
    made.terrain.weights.assign(std::size_t{33} * 33, 255);
    return std::make_shared<const terrain::Ground>(std::move(made));
}

/// A room of its own four meters wide each way, one place in each corner.
std::shared_ptr<const light_volume::Volume> room() {
    return std::make_shared<const light_volume::Volume>(
        light_volume::Volume{.half = {2, 2, 2}, .count = {2, 2, 2}, .seen = std::vector<light_volume::Seen>(8)});
}

struct Water : Rig {
    explicit Water(bool rest = false) {
        scene = *Scene::create(*schema,
                               {.models = {kModelId},
                                .castings = {kCastingId},
                                .sun = kSunId,
                                .stars = kStarsId,
                                .clouds = kCloudsId,
                                .mirror = kMirrorId,
                                .mirrorsRest = rest,
                                .points = {kPointId},
                                .volumes = {kVolumeId},
                                .volumeDocuments = {{.id = kRoom, .volume = room()}},
                                .meshes = {{.id = kSheet, .mesh = sheet()},
                                           {.id = kRock, .mesh = rock()},
                                           {.id = kFramed, .mesh = framed()},
                                           {.id = kPieced, .mesh = pieced()},
                                           {.id = kFloor, .ground = flat()}},
                                .materials = {{.id = kFilm, .blob = blending(noMaterial())}}});
    }

    world::EntityHandle
    lay(physics3d::Pose3D at, float side, Mirror mirror = {.resolution = 0.5F}, std::uint64_t mesh = kSheet) {
        const world::EntityHandle kEntity = spawn(Model{.mesh = mesh, .scaleX = side, .scaleZ = side}, at);
        RAWFRAME_EXPECT(world.insertErased(kEntity, *schema->find(kMirrorId), &mirror).has_value());
        return kEntity;
    }
};

/// Where a place of the World is on the picture of `frame`, x and y over
/// how far ahead it is, and its depth.
std::array<float, 3> onPicture(const SceneFrame& frame, const std::array<double, 3>& place) {
    const Matrix kThrough = frame.view;
    std::array<float, 3> away{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        away[axis] = static_cast<float>(place[axis] - frame.eye[axis]);
    }
    const std::array<float, 3> kSeen = clipOf(kThrough, away);
    const std::array<float, 3> kClip = clipOf(frame.projection, kSeen);
    return {kClip[0] / -kSeen[2], kClip[1] / -kSeen[2], kClip[2] / -kSeen[2]};
}

bool draws(const SceneFrame& frame, world::EntityHandle entity) {
    return std::ranges::any_of(frame.draws, [entity](const SceneDraw& draw) {
        return draw.entity == entity;
    });
}

SceneCamera across() {
    return {.eye = {3, 10, 40}, .yaw = 0.2F, .pitch = -0.2F, .fovY = 1, .near = 0.1F, .aspect = 1.5F};
}

} // namespace

RAWFRAME_TEST(AMirrorShowsWhatTheEyeSeesInItWhereItSeesIt) {
    Water rig;
    static_cast<void>(rig.lay({.y = 2}, 200));
    LightVolume lit{.volume = kRoom};
    RAWFRAME_EXPECT(
        rig.world
            .insertErased(rig.spawn({.mesh = kRock}, physics3d::Pose3D{.y = 5}), *rig.schema->find(kVolumeId), &lit)
            .has_value());
    const world::EntityHandle kSky = *rig.world.create();
    Clouds heaps{.cover = 0.5F, .size = 100, .height = 1010};
    Stars night{.luminance = 1, .count = 9000};
    RAWFRAME_EXPECT(rig.world.insertErased(kSky, *rig.schema->find(kCloudsId), &heaps).has_value() &&
                    rig.world.insertErased(kSky, *rig.schema->find(kStarsId), &night).has_value());
    rig.scene->carryClouds({-250, 0});
    // A lamp far off, and one near that takes the largest squares.
    for (const double kZ : {-60.0, 20.0}) {
        const world::EntityHandle kLamp = *rig.world.create();
        PointLight lamp{.lumens = 800, .range = 20, .color = 0xFFFFFFFF, .shadows = true};
        RAWFRAME_EXPECT(
            rig.world.insertErased(kLamp, *rig.schema->find(kPointId), &lamp).has_value() &&
            rig.world.insert(kLamp, *rig.schema->key<physics3d::Pose3D>(), {.y = 8, .z = kZ, .qw = 1}).has_value());
    }
    const SceneFrame& kFrame = rig.frame(across());
    RAWFRAME_EXPECT(kFrame.mirror.has_value() && kFrame.mirror->frame != nullptr);
    if (!kFrame.mirror.has_value()) {
        return;
    }
    const SceneFrame& kShown = *kFrame.mirror->frame;
    // Its lamps cast from the squares they have in the view.
    RAWFRAME_EXPECT(kShown.lights3d.size() == 2 && kShown.lightShadows.slots.empty());
    for (std::size_t lamp = 0; lamp < std::min(kShown.lights3d.size(), kFrame.lights3d.size()); ++lamp) {
        RAWFRAME_EXPECT(kShown.lights3d[lamp].shadowSlots == 6 &&
                        kShown.lights3d[lamp].shadowSlot == kFrame.lights3d[lamp].shadowSlot);
    }
    // Its sky has the view's clouds and stars, from its own eye 16 m lower.
    RAWFRAME_EXPECT(kShown.stars == kFrame.stars && kShown.stars.luminance == 1 &&
                    kShown.clouds.place == kFrame.clouds.place && near(kFrame.clouds.above, 10) &&
                    near(kShown.clouds.above, 10.16F));
    RAWFRAME_EXPECT(near(kFrame.mirror->offset, 8) && near(kFrame.mirror->resolution, 0.5F) &&
                    std::abs(kShown.eye[1] + 6) < 1e-5);
    // A room lit by place is so in the mirror, by the same places.
    RAWFRAME_EXPECT(kFrame.probes.size() == 1 && kShown.probes.size() == 1 && kShown.unknownVolumes == 0 &&
                    kShown.probes[0].places != nullptr && kShown.probes[0].places == kFrame.probes[0].places);
    // A place over the water, and where the way from the eye to its image
    // goes through the surface: the mirror's picture has both on one place.
    for (const std::array<double, 3>& kPlace :
         {std::array<double, 3>{-6, 9, -30}, std::array<double, 3>{4, 2.5, 5}, std::array<double, 3>{-40, 60, -200}}) {
        const std::array<double, 3> kImage = {kPlace[0], 4 - kPlace[1], kPlace[2]};
        const double kWay = 8 / (10 - kImage[1]);
        const std::array<double, 3> kMet = {3 + ((kImage[0] - 3) * kWay), 2, 40 + ((kImage[2] - 40) * kWay)};
        const std::array<float, 3> kThere = onPicture(kShown, kPlace);
        const std::array<float, 3> kOn = onPicture(kShown, kMet);
        RAWFRAME_EXPECT(near(kThere[0], kOn[0], 1e-3F) && near(kThere[1], kOn[1], 1e-3F));
        // The surface is the near plane, and what is before it is in front
        // of nought.
        RAWFRAME_EXPECT(near(kOn[2], 1, 1e-3F) && kThere[2] > 0 && kThere[2] < 1);
    }
    // A turn, not a turning over: nothing is drawn inside out.
    const Matrix& kView = kShown.view;
    const float kTurns = (kView[0] * ((kView[5] * kView[10]) - (kView[6] * kView[9]))) -
                         (kView[4] * ((kView[1] * kView[10]) - (kView[2] * kView[9]))) +
                         (kView[8] * ((kView[1] * kView[6]) - (kView[2] * kView[5])));
    RAWFRAME_EXPECT(near(kTurns, 1, 1e-3F));
}

RAWFRAME_TEST(AMirrorsModelsAreAsFineAsItsPictureShows) {
    Water rig;
    static_cast<void>(rig.lay({}, 200));
    const world::EntityHandle kFar = rig.spawn({.mesh = kPieced}, physics3d::Pose3D{.y = 5, .z = -60});
    // Whether the view, and its mirror of half its lines, draw the one.
    const auto kCoarse = [&](float lines) {
        SceneCamera camera = across();
        camera.lines = lines;
        const SceneFrame& kFrame = rig.frame(camera);
        const auto kIn = [kFar](const SceneFrame& frame) {
            return std::ranges::any_of(frame.draws, [kFar](const SceneDraw& draw) {
                return draw.entity == kFar && draw.indexCount == 3;
            });
        };
        RAWFRAME_EXPECT(draws(kFrame, kFar) && kFrame.mirror.has_value() && draws(*kFrame.mirror->frame, kFar));
        return std::array{kIn(kFrame), kFrame.mirror.has_value() && kIn(*kFrame.mirror->frame)};
    };
    RAWFRAME_EXPECT((kCoarse(800) == std::array{false, true}));
    RAWFRAME_EXPECT((kCoarse(2160) == std::array{false, false}));
}

RAWFRAME_TEST(AMirrorLeavesOutItselfAndWhatIsBehindIt) {
    Water rig;
    const world::EntityHandle kLake = rig.lay({}, 200);
    const world::EntityHandle kOver = rig.spawn({.mesh = kRock}, physics3d::Pose3D{.y = 3, .z = -10});
    const world::EntityHandle kUnder = rig.spawn({.mesh = kRock}, physics3d::Pose3D{.y = -8, .z = -10});
    const world::EntityHandle kThrough = rig.spawn({.mesh = kRock}, physics3d::Pose3D{.y = -0.5, .z = -10});
    // A smaller lake as high, whose sphere reaches far over it.
    const world::EntityHandle kBeside = rig.lay({.x = 150}, 90);
    const SceneFrame& kFrame = rig.frame(across());
    RAWFRAME_EXPECT(draws(kFrame, kLake) && draws(kFrame, kUnder) && kFrame.mirror.has_value());
    if (!kFrame.mirror.has_value()) {
        return;
    }
    const SceneFrame& kShown = *kFrame.mirror->frame;
    RAWFRAME_EXPECT(!draws(kShown, kLake) && draws(kShown, kOver) && !draws(kShown, kUnder) &&
                    draws(kShown, kThrough) && !draws(kShown, kBeside));
    RAWFRAME_EXPECT(!kShown.temporal.enabled && kShown.shadows.count == 0 && !kShown.mirror.has_value());
    // The view's own history goes on as without a mirror: nothing moved.
    const SceneFrame& kNext = rig.frame(across());
    RAWFRAME_EXPECT(std::ranges::all_of(kNext.draws, [](const SceneDraw& draw) {
        return draw.previous == draw.model;
    }));
}

RAWFRAME_TEST(AMirrorLeavesOutWhatItIsAskedAndWhatIsBesideIt) {
    // A pond seen from above; over it a rock, one far up, a pebble, and one on
    // a layer. A rock well beside it is in the mirror's picture, but not in the part
    // the pond shows.
    const auto kShows = [](Mirror mirror) {
        Water rig;
        static_cast<void>(rig.lay({}, 4, mirror));
        const std::array<world::EntityHandle, 5> kRocks = {
            rig.spawn({.mesh = kRock}, physics3d::Pose3D{.x = 2, .y = 5}),
            rig.spawn({.mesh = kRock}, physics3d::Pose3D{.y = 60}),
            rig.spawn({.mesh = kRock, .scaleX = 0.05F, .scaleY = 0.05F, .scaleZ = 0.05F}, physics3d::Pose3D{.y = 5}),
            rig.spawn({.mesh = kRock}, physics3d::Pose3D{.x = -2, .y = 5}),
            rig.spawn({.mesh = kRock}, physics3d::Pose3D{.x = 13, .y = 5})};
        world::Layer leaves{.layer = 3};
        RAWFRAME_EXPECT(
            rig.world.insertErased(kRocks[3], *rig.schema->find(world::Layer::kComponentTypeId), &leaves).has_value());
        const SceneFrame& kFrame =
            rig.frame({.eye = {0, 15, 0}, .pitch = -std::numbers::pi_v<float> / 2 + 0.001F, .fovY = 1.5F, .aspect = 1});
        RAWFRAME_EXPECT(kFrame.mirror.has_value());
        std::array<bool, 5> shown{};
        std::ranges::transform(kRocks, shown.begin(), [&](world::EntityHandle each) {
            return kFrame.mirror.has_value() && draws(*kFrame.mirror->frame, each);
        });
        return shown;
    };
    RAWFRAME_EXPECT((kShows({.resolution = 0.5F}) == std::array{true, true, false, true, false}));
    RAWFRAME_EXPECT((kShows({.resolution = 0.5F, .reach = 50, .smallest = -1, .withoutLayer = 3}) ==
                     std::array{true, false, true, false, false}));
}

RAWFRAME_TEST(AViewsMirrorIsTheSurfaceThatFillsMostOfIt) {
    Water rig;
    // Seen from above: a pond, a lake twice as wide, and a slope none sees.
    const world::EntityHandle kPond = rig.lay({.x = -6}, 4);
    const world::EntityHandle kLake = rig.lay({.x = 6}, 8);
    static_cast<void>(rig.lay({.y = 20}, 100));
    SceneCamera camera{.eye = {0, 15, 0},
                       .pitch = -std::numbers::pi_v<float> / 2 + 0.001F,
                       .fovY = 1.5F,
                       .aspect = 1,
                       .elapsed = 0.1F};
    const SceneFrame& kFrame = rig.frame(camera);
    RAWFRAME_EXPECT(kFrame.mirror.has_value() && kFrame.mirrorsLeftOut == 1 && !draws(*kFrame.mirror->frame, kLake) &&
                    kFrame.mirrorsBent == 0);
    // From beside the pond, a little nearer it than the lake: the one of the
    // frame before stays until the other fills a quarter more.
    camera.eye = {-6, 15, 0};
    camera.fovY = 0.4F;
    RAWFRAME_EXPECT(!draws(*rig.frame(camera).mirror->frame, kPond));
    // One that casts unseen is none: from above again, the pond is left.
    camera.eye = {0, 15, 0};
    camera.fovY = 1.5F;
    Casting unseen{.kind = 2};
    RAWFRAME_EXPECT(rig.world.insertErased(kLake, *rig.schema->find(kCastingId), &unseen).has_value());
    const SceneFrame& kLeft = rig.frame(camera);
    RAWFRAME_EXPECT(kLeft.mirror.has_value() && kLeft.mirrorsLeftOut == 0);
    // From below, or with nothing asked of it, a surface is no mirror.
    camera = {.eye = {0, -5, 0}, .pitch = 1.5F, .fovY = 1.5F, .aspect = 1};
    RAWFRAME_EXPECT(!rig.frame(camera).mirror.has_value());
    Water dull;
    static_cast<void>(dull.lay({}, 100, {}));
    static_cast<void>(dull.lay({}, 100, {.resolution = 0.5F}, kRock));
    const SceneFrame& kDull = dull.frame(across());
    RAWFRAME_EXPECT(!kDull.mirror.has_value() && kDull.mirrorsBent == 1);
}

RAWFRAME_TEST(AFlatGroundMirrorsInItsOwnPlaneAsAnyFlatModel) {
    // The skirts its chunks hang below it are none of it, and it is seen through
    // where all its layers are.
    Water rig;
    static_cast<void>(rig.lay({.x = -16, .y = 2, .z = -16}, 1, {.resolution = 0.5F}, kFloor));
    const SceneFrame& kFrame = rig.frame({.eye = {0, 10, 20}, .pitch = -0.5F, .fovY = 1, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.mirrorsBent == 0 && kFrame.mirror.has_value());
    RAWFRAME_EXPECT(kFrame.mirror.has_value() && kFrame.mirror->pane && std::abs(kFrame.mirror->offset - 8) < 1e-4F);
}

RAWFRAME_TEST(APaneGoesBeforeALargerMirrorAndEachComesAndGoesByAndBy) {
    // A lake that fills the view, and a small pane before it.
    Water rig;
    static_cast<void>(rig.lay({}, 100));
    const world::EntityHandle kPane =
        rig.spawn({.mesh = kSheet, .scaleX = 4, .scaleZ = 4, .material = kFilm}, physics3d::Pose3D{.y = 1});
    const auto kAsk = [&](float resolution) {
        Mirror pane{.resolution = resolution, .reach = 4, .priority = 1};
        RAWFRAME_EXPECT(rig.world.insertErased(kPane, *rig.schema->find(kMirrorId), &pane).has_value());
    };
    // A tenth of a second a frame.
    const SceneCamera kCamera{
        .eye = {0, 15, 0}, .pitch = (-std::numbers::pi_v<float> / 2) + 0.001F, .fovY = 1, .aspect = 1, .elapsed = 0.1F};
    std::vector<std::pair<bool, float>> seen;
    const auto kSee = [&](int frames) {
        for (int at = 0; at < frames; ++at) {
            const SceneFrame& kFrame = rig.frame(kCamera);
            RAWFRAME_EXPECT(kFrame.mirror.has_value());
            seen.emplace_back(kFrame.mirror->pane, kFrame.mirror->share);
        }
    };
    // First the lake alone, at once. Then the pane asks: the lake goes, the
    // pane comes. Then it rests: it goes, and the lake is back.
    kAsk(0);
    kSee(2);
    kAsk(1);
    kSee(6);
    kAsk(0);
    kSee(6);
    const std::vector<std::pair<bool, float>> kWanted = {{false, 1.0F},
                                                         {false, 1.0F},
                                                         {false, 0.6F},
                                                         {false, 0.2F},
                                                         {true, 0.4F},
                                                         {true, 0.8F},
                                                         {true, 1.0F},
                                                         {true, 1.0F},
                                                         {true, 0.6F},
                                                         {true, 0.2F},
                                                         {false, 0.4F},
                                                         {false, 0.8F},
                                                         {false, 1.0F},
                                                         {false, 1.0F}};
    const auto kLike = [](const auto& left, const auto& right) {
        return left.first == right.first && std::abs(left.second - right.second) < 1e-4F;
    };
    RAWFRAME_EXPECT(std::ranges::equal(seen, kWanted, kLike));
    // The pane has the mirror and is taken out of the view: the lake, in view
    // all along, has its own by and by.
    kAsk(1);
    kSee(6);
    seen.clear();
    RAWFRAME_EXPECT(rig.world.insert(kPane, *rig.schema->key<physics3d::Pose3D>(), {.x = 100, .y = 1}).has_value());
    kSee(3);
    RAWFRAME_EXPECT(std::ranges::equal(
        seen, std::vector<std::pair<bool, float>>{{false, 0.4F}, {false, 0.8F}, {false, 1.0F}}, kLike));
}

RAWFRAME_TEST(AMirrorThatNobodySeesRestsUntilItIsAboutToBeSeen) {
    // A pond and a lake twice as wide, seen from above.
    Water rig{true};
    static_cast<void>(rig.lay({.x = -6}, 4));
    static_cast<void>(rig.lay({.x = 6}, 8));
    SceneCamera camera{.eye = {0, 15, 0},
                       .pitch = (-std::numbers::pi_v<float> / 2) + 0.001F,
                       .fovY = 1.5F,
                       .aspect = 1,
                       .elapsed = 0.1F};
    // The lake, to the right, is seen in the left of its picture.
    const auto kLakes = [](const SceneFrame& frame) {
        return frame.mirror->window[0] + frame.mirror->window[2] < 0;
    };
    // Whether the frame shows the lake's, and by how much, the device having
    // told who sees which of the two; or not a word.
    const auto kSee = [&](bool told, bool pond, bool lake) {
        const SceneFrame& kFrame = rig.frame(camera);
        RAWFRAME_EXPECT(kFrame.mirror.has_value() && kFrame.mirrorsAsked.size() == 2 && kFrame.mirrorsSeen != nullptr);
        std::uint32_t seen = 0;
        for (std::size_t at = 0; at < kFrame.mirrorsAsked.size(); ++at) {
            const MirrorAsked& kAsked = kFrame.mirrorsAsked[at];
            const bool kWide = std::abs(kAsked.across[0]) > 3;
            RAWFRAME_EXPECT(std::abs(kAsked.middle[0] - (kWide ? 6.0F : -6.0F)) < 1e-4F &&
                            std::abs(kAsked.offset - 15) < 1e-4F);
            seen |= (kWide ? lake : pond) ? 1U << at : 0U;
        }
        if (told) {
            *kFrame.mirrorsSeen = seen;
        }
        return std::pair{kLakes(kFrame), kFrame.mirror->share};
    };
    // As long as nothing is told, the larger is drawn.
    for (int at = 0; at < 20; ++at) {
        RAWFRAME_EXPECT(kSee(false, true, false).first);
    }
    // After eight frames that did not see it, it leaves the other its place;
    // seen again, it is back, and either comes by and by.
    for (int at = 0; at < 8; ++at) {
        RAWFRAME_EXPECT(kSee(true, true, false).first);
    }
    std::pair<bool, float> now = kSee(true, true, false);
    RAWFRAME_EXPECT(!now.first && std::abs(now.second - 0.4F) < 1e-4F);
    int waited = 0;
    while (!(now = kSee(true, true, true)).first && waited < 10) {
        ++waited;
    }
    RAWFRAME_EXPECT(waited > 0 && waited < 10 && now.second < 1);
    // Behind a cut it is there at once, whatever was told before.
    for (int at = 0; at < 12; ++at) {
        static_cast<void>(kSee(true, true, false));
    }
    RAWFRAME_EXPECT(!kSee(true, true, false).first);
    camera.eye[1] = 60;
    const SceneFrame& kCut = rig.frame(camera);
    RAWFRAME_EXPECT(kCut.mirror.has_value() && kLakes(kCut) && kCut.mirror->share == 1);
}

RAWFRAME_TEST(APanesReachIsFromThePaneAndNotFromTheEye) {
    // Windows along a wall, one flat model, the eye beside it; a rock half a
    // meter before the far end of them, and one seven meters before it.
    Water rig;
    const world::EntityHandle kPanes = rig.spawn({.mesh = kSheet, .scaleX = 40, .scaleZ = 4, .material = kFilm},
                                                 physics3d::Pose3D{.z = -2, .qx = 0.70710678F, .qw = 0.70710678F});
    Mirror asked{.resolution = 1, .reach = 4, .smallest = -1};
    RAWFRAME_EXPECT(rig.world.insertErased(kPanes, *rig.schema->find(kMirrorId), &asked).has_value());
    const world::EntityHandle kNear = rig.spawn({.mesh = kRock, .scaleX = 0.2F, .scaleY = 0.2F, .scaleZ = 0.2F},
                                                physics3d::Pose3D{.x = 12, .z = -1.5});
    const world::EntityHandle kFar =
        rig.spawn({.mesh = kRock, .scaleX = 0.2F, .scaleY = 0.2F, .scaleZ = 0.2F}, physics3d::Pose3D{.x = 12, .z = 5});
    const SceneFrame& kFrame = rig.frame({.yaw = -0.9F, .fovY = 1.5F, .near = 0.1F, .aspect = 1.5F});
    RAWFRAME_EXPECT(kFrame.mirror.has_value() && kFrame.mirror->pane);
    if (kFrame.mirror.has_value()) {
        RAWFRAME_EXPECT(draws(*kFrame.mirror->frame, kNear) && !draws(*kFrame.mirror->frame, kFar));
    }
}

RAWFRAME_TEST(AnUprightMirrorHasTheSunsShadowsOfWhatIsBehindTheEye) {
    // A glass three meters ahead; behind the eye a rock, which it shows, and
    // behind the glass one that it does not, with the sun over that.
    Water rig;
    const world::EntityHandle kGlass = rig.lay({.z = -3, .qx = 0.70710678F, .qw = 0.70710678F}, 4);
    const world::EntityHandle kBehind = rig.spawn({.mesh = kRock}, physics3d::Pose3D{.z = 20});
    const world::EntityHandle kPast = rig.spawn({.mesh = kRock}, physics3d::Pose3D{.y = 1, .z = -8});
    const world::EntityHandle kSun = *rig.world.create();
    Sun sun{.directionY = -0.5F, .directionZ = 1, .illuminance = 1000};
    RAWFRAME_EXPECT(rig.world.insertErased(kSun, *rig.schema->find(kSunId), &sun).has_value());
    const SceneCamera kAhead{.fovY = 1, .near = 0.1F, .aspect = 1.5F};
    const auto kCasts = [](const SceneFrame& frame, world::EntityHandle entity) {
        return std::ranges::contains(frame.shadows.casters, entity, &SceneDraw::entity);
    };
    const SceneFrame& kFrame = rig.frame(kAhead);
    RAWFRAME_EXPECT(kFrame.mirror.has_value());
    if (!kFrame.mirror.has_value()) {
        return;
    }
    const SceneFrame& kShown = *kFrame.mirror->frame;
    RAWFRAME_EXPECT(kShown.shadows.count == kFrame.shadows.count && kShown.shadows.side == kFrame.shadows.side / 2);
    RAWFRAME_EXPECT(draws(kShown, kBehind) && kCasts(kShown, kBehind) && !draws(kShown, kPast) &&
                    kCasts(kShown, kPast));
    // One that leaves out what is far off shows the whole of a floor that begins
    // near it, so its maps reach as far.
    Mirror near{.resolution = 0.5F, .reach = 4};
    RAWFRAME_EXPECT(rig.world.insertErased(kGlass, *rig.schema->find(kMirrorId), &near).has_value());
    const auto kMaps = [&] {
        const SceneFrame& kNow = rig.frame(kAhead);
        return kNow.mirror.has_value() && kNow.shadows.count > 1 ? kNow.mirror->frame->shadows.count : 0;
    };
    RAWFRAME_EXPECT(kMaps() == kFrame.shadows.count);
    // A pane shows nothing past its reach and has maps of that and no farther. What
    // stands beside it there casts from its place toward the sun all the same.
    Model seen{.mesh = kSheet, .scaleX = 4, .scaleZ = 4, .material = kFilm};
    RAWFRAME_EXPECT(rig.world.insertErased(kGlass, *rig.schema->find(kModelId), &seen).has_value());
    const std::size_t kFew = kMaps();
    RAWFRAME_EXPECT(kFew > 0 && kFew < kFrame.shadows.count);
    RAWFRAME_EXPECT(kFew > 0 && kShown.shadows.cascades[kFew - 1].far <= 12 && !kCasts(kShown, kBehind) &&
                    kCasts(kShown, kPast));
    // Other glass in its plane shows that picture too, that of a window with its
    // frame as well, so they reach as far as it does.
    const world::EntityHandle kBeside = rig.spawn({.mesh = kFramed, .scaleX = 60, .scaleZ = 1},
                                                  physics3d::Pose3D{.z = -3, .qx = 0.70710678F, .qw = 0.70710678F});
    RAWFRAME_EXPECT(kMaps() > kFew && kShown.shadows.cascades[kShown.shadows.count - 1].far >= 34);
    RAWFRAME_EXPECT(rig.world.destroy(kBeside).has_value());
    seen.material = 0;
    RAWFRAME_EXPECT(rig.world.insertErased(kGlass, *rig.schema->find(kModelId), &seen).has_value());
    // A lamp between the two casts in the glass from the squares it has in the
    // view.
    const world::EntityHandle kLamp = *rig.world.create();
    PointLight light{.lumens = 800, .range = 10, .color = 0xFFFFFFFF, .shadows = true};
    RAWFRAME_EXPECT(rig.world.insertErased(kLamp, *rig.schema->find(kPointId), &light).has_value() &&
                    rig.world.insert(kLamp, *rig.schema->key<physics3d::Pose3D>(), {.y = 1, .z = -1}).has_value());
    const SceneFrame& kLamplit = rig.frame(kAhead);
    RAWFRAME_EXPECT(kLamplit.mirror.has_value() && kLamplit.lights3d.size() == 1 &&
                    kLamplit.lights3d[0].shadowSlots == 6);
    if (kLamplit.mirror.has_value()) {
        const std::vector<SceneLight>& kIn = kLamplit.mirror->frame->lights3d;
        RAWFRAME_EXPECT(kIn.size() == 1 && kIn[0].shadowSlots == 6 &&
                        kIn[0].shadowSlot == kLamplit.lights3d[0].shadowSlot);
    }
    // A lake shows what lies ahead, however steep one looks into it: the
    // view's own shadows hold that.
    RAWFRAME_EXPECT(rig.world.destroy(kGlass).has_value());
    const world::EntityHandle kLake = rig.lay({.y = -2}, 40);
    const SceneFrame& kSteep = rig.frame({.pitch = -1.4F, .fovY = 1, .near = 0.1F, .aspect = 1.5F});
    RAWFRAME_EXPECT(kSteep.mirror.has_value() && kSteep.shadows.count > 0 && kSteep.mirror->frame->shadows.count == 0);
    // So a rock high above, by a sun on the horizon, casts for the lake alone.
    const world::EntityHandle kAbove = rig.spawn({.mesh = kRock}, physics3d::Pose3D{.x = 5, .y = 10, .z = -2});
    Sun level{.directionX = 1, .illuminance = 1000};
    RAWFRAME_EXPECT(rig.world.insertErased(kSun, *rig.schema->find(kSunId), &level).has_value());
    const SceneCamera kDown{.pitch = -1.4F, .fovY = 1, .near = 0.1F, .aspect = 1.5F};
    RAWFRAME_EXPECT(kCasts(rig.frame(kDown), kAbove));
    RAWFRAME_EXPECT(rig.world.destroy(kLake).has_value());
    RAWFRAME_EXPECT(!kCasts(rig.frame(kDown), kAbove));
}
