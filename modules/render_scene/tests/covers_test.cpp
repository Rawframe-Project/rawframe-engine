// What grows, as a frame has it: the cover an entity names, as thin as it
// says, with its materials' places; kept clear of the splines the World
// has, by the points a client has of them.

#include "rawframe/cover/cover.h"
#include "rawframe/test/test.h"
#include "scene_rig.h"

#include <map>
#include <memory>

using namespace rawframe;
using namespace rawframe::render_scene;

RAWFRAME_TEST(ACoverKeepsClearOfTheSplinesItNames) {
    test_rig::Rig rig;
    constexpr std::uint64_t kField = 0xF1;
    constexpr std::uint64_t kStraw = 0x57;
    const auto kDocument = std::make_shared<const cover::Cover>(
        *cover::parseCover("cover 1\nring 0.5 20 30\nclear test.road 3.5\nclear test.river 9\nkind grass\n"
                           "on turf 1 0.2 0.4\ndraw 0 0000000000000001 0000000000000057\n"
                           "draw 0 0000000000000001 0000000000000099\n"));
    rig.scene = *Scene::create(*rig.schema,
                               {.models = {test_rig::kModelId},
                                .covers = {test_rig::kCoverId},
                                .coverDocuments = {{.id = kField, .cover = kDocument}},
                                .splines = {{"test.road", test_rig::kRoadId}},
                                .splinePoints = {test_rig::kBendId},
                                .materials = {{.id = kStraw}}});
    const auto kSpawn = [&rig](schema::ComponentTypeId id, void* value, std::optional<physics3d::Pose3D> pose) {
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(id), value).has_value());
        if (pose.has_value()) {
            RAWFRAME_EXPECT(rig.world.insert(kEntity, *rig.schema->key<physics3d::Pose3D>(), *pose).has_value());
        }
        return kEntity;
    };
    bool open = false;
    const world::EntityHandle kRoad = kSpawn(test_rig::kRoadId, &open, std::nullopt);
    // Of the road's points this World has the first three and the ninth and
    // tenth, in no order.
    for (const std::uint32_t kIndex : {9U, 1U, 0U, 2U, 10U}) {
        SplinePoint point{.spline = kRoad, .index = kIndex};
        kSpawn(test_rig::kBendId, &point, physics3d::Pose3D{.x = kIndex * 20.0, .y = 4, .z = -5});
    }
    // One by no spline's name clears nothing.
    const world::EntityHandle kPath = *rig.world.create();
    for (const std::uint32_t kIndex : {0U, 1U}) {
        SplinePoint point{.spline = kPath, .index = kIndex};
        kSpawn(test_rig::kBendId, &point, physics3d::Pose3D{.x = 0, .z = kIndex * 20.0});
    }
    RAWFRAME_EXPECT(rig.frame({.fovY = 1, .aspect = 1}).covers.empty());
    Cover shown{.cover = kField, .thinned = 0.25F};
    const world::EntityHandle kEntity = kSpawn(test_rig::kCoverId, &shown, std::nullopt);
    const SceneFrame& kFrame = rig.frame({.fovY = 1, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.covers.size() == 1 && kFrame.unknownMaterials == 1);
    if (kFrame.covers.size() != 1) {
        return;
    }
    const SceneCover& kCover = kFrame.covers.front();
    RAWFRAME_EXPECT(kCover.cover == kDocument && kCover.density == 0.75F);
    RAWFRAME_EXPECT(kCover.materials == (std::map<std::uint64_t, std::uint32_t>{{kStraw, 1}}));
    // Two lines, with nothing between the points it does not have.
    RAWFRAME_EXPECT(kCover.clears.size() == 2);
    for (const cover::Cleared& kEach : kCover.clears) {
        const double kFrom = kEach.points.front()[0];
        RAWFRAME_EXPECT(kEach.meters == 3.5 && kEach.points.size() == 2 && (kFrom == 0 || kFrom == 180) &&
                        kEach.points.back()[0] == (kFrom == 0 ? 40 : 200) && kEach.points.front()[1] == -5);
    }
    // Thinned away, or of a document the game has not, none is shown.
    for (const Cover& kNone : {Cover{.cover = kField, .thinned = 1}, Cover{.cover = 0x77}}) {
        *static_cast<Cover*>(rig.world.getErased(kEntity, *rig.schema->find(test_rig::kCoverId))) = kNone;
        RAWFRAME_EXPECT(rig.frame({.fovY = 1, .aspect = 1}).covers.empty());
    }
}
