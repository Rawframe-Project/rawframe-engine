// What stands, as a frame has it: the stand an entity names, where its pose
// is, with its materials' places; and what is counted in place of one.

#include "rawframe/stand/packed.h"
#include "rawframe/stand/stand.h"
#include "rawframe/test/test.h"
#include "scene_rig.h"

#include <array>
#include <limits>
#include <map>
#include <memory>
#include <utility>

using namespace rawframe;
using namespace rawframe::render_scene;

RAWFRAME_TEST(AStandStandsWhereItsEntityIs) {
    test_rig::Rig rig;
    constexpr std::uint64_t kWood = 0xF2;
    constexpr std::uint64_t kLeaves = 0x57;
    const auto kDocument = std::make_shared<const stand::Packed>(
        stand::packed(*stand::parseStand("stand 1\nkind oak 14 6\nlevel 90 6 0000000000000001 0000000000000057\n"
                                         "level 200 6 0000000000000001 0000000000000099\nplant oak 1 2 3\n")));
    SceneSettings settings{.models = {test_rig::kModelId},
                           .stands = {test_rig::kStandId},
                           .standDocuments = {{.id = kWood, .stand = kDocument}},
                           .materials = {{.id = kLeaves}}};
    settings.limits.maximumStands = 1;
    rig.scene = *Scene::create(*rig.schema, settings);
    // One it shows, one past the limit, one nowhere, and one the game has not.
    const std::array<std::pair<std::uint64_t, double>, 4> kShown = {
        {{kWood, 40}, {kWood, 50}, {kWood, std::numeric_limits<double>::quiet_NaN()}, {0x77, 0}}};
    for (const auto& [kStand, kAcross] : kShown) {
        const world::EntityHandle kEntity = *rig.world.create();
        Stand stand{.stand = kStand};
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(test_rig::kStandId), &stand).has_value());
        RAWFRAME_EXPECT(rig.world
                            .insert(kEntity,
                                    *rig.schema->key<physics3d::Pose3D>(),
                                    physics3d::Pose3D{.x = kAcross, .y = 1, .z = -7})
                            .has_value());
    }
    const SceneFrame& kFrame = rig.frame({.fovY = 1, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.stands.size() == 1 && kFrame.standsOverLimit == 1 && kFrame.unknownStands == 1 &&
                    kFrame.malformed == 1 && kFrame.unknownMaterials == 1);
    RAWFRAME_EXPECT(!kFrame.stands.empty() && kFrame.stands[0].stand == kDocument &&
                    kFrame.stands[0].position == (std::array<double, 3>{40, 1, -7}) &&
                    kFrame.stands[0].materials == (std::map<std::uint64_t, std::uint32_t>{{kLeaves, 1}}));
    // Plants are drawn solid or cut out: no material of theirs blends.
    settings.materials[0].blob = blending(settings.materials[0].blob);
    RAWFRAME_EXPECT(!Scene::create(*rig.schema, settings).has_value());
}
