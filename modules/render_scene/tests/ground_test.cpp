// A terrain in the scene: listed in the frame with its textures.

#include "rawframe/render_scene/scene.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/test/test.h"
#include "scene_rig.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <utility>

using namespace rawframe;
using namespace rawframe::render_scene;
using namespace rawframe::render_scene::test_rig;

namespace {

constexpr std::uint64_t kLand = 0x1A;

/// Hills of 193 samples a side, a meter apart.
std::shared_ptr<const terrain::Ground> hills() {
    terrain::Ground made;
    made.terrain.columns = 193;
    made.terrain.rows = 193;
    for (std::uint32_t row = 0; row < 193; ++row) {
        for (std::uint32_t column = 0; column < 193; ++column) {
            made.terrain.heights.push_back(
                static_cast<std::int32_t>(std::lround((1500 * std::sin(column * 0.3)) + (1500 * std::cos(row * 0.2)))));
        }
    }
    return std::make_shared<const terrain::Ground>(std::move(made));
}

} // namespace

RAWFRAME_TEST(AFrameListsTheGroundsItShowsWithTheirTextures) {
    Rig rig;
    terrain::Ground made = *hills();
    made.terrain.cell = 2;
    for (const char* const kName : {"a", "b", "c", "d", "e"}) {
        made.terrain.layers.push_back({.name = kName});
    }
    for (std::size_t sample = 0; sample < made.terrain.heights.size(); ++sample) {
        made.terrain.weights.insert(made.terrain.weights.end(), {255, 0, 0, 0, 0});
    }
    const auto kGround = std::make_shared<const terrain::Ground>(std::move(made));
    rig.scene = *Scene::create(*rig.schema,
                               {.models = {kModelId},
                                .meshes = {{.id = kLand,
                                            .mesh = std::make_shared<const mesh::Mesh>(*terrain::meshOf(*kGround)),
                                            .ground = kGround}}});
    const world::EntityHandle kShown = rig.spawn(Model{.mesh = kLand}, physics3d::Pose3D{.x = 1000, .y = 3, .z = -96});
    rig.spawn(Model{.mesh = kLand, .scaleY = 2}, physics3d::Pose3D{});
    // Listed where it is, in view or behind the eye; one scaled is not.
    const SceneFrame& kFrame = rig.frame({.eye = {0, 2, 0}, .fovY = 1, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.grounds.size() == 1 && kFrame.groundsAskew == 1);
    if (kFrame.grounds.size() != 1) {
        return;
    }
    const SceneGround& kListed = kFrame.grounds.front();
    RAWFRAME_EXPECT(kListed.entity == kShown && kListed.position == (std::array<double, 3>{1000, 3, -96}));
    RAWFRAME_EXPECT(kListed.columns == 193 && kListed.rows == 193 && kListed.cell == 2 && kListed.ground == kGround);
    // A texture of heights, and one for each four of its five layers.
    const auto kHeight = rig.scene->texture(kListed.height);
    RAWFRAME_EXPECT(kHeight != nullptr && kHeight->format == texture::Format::R32Float &&
                    kHeight->levels[0].width == 193);
    RAWFRAME_EXPECT(rig.scene->texture(kListed.weights[0]) != nullptr &&
                    rig.scene->texture(kListed.weights[1]) != nullptr && kListed.weights[2] == 0);
    RAWFRAME_EXPECT(rig.scene->texture(0) == nullptr && rig.scene->texture(kLand) == nullptr &&
                    rig.scene->texture(kListed.weights[1] + 1) == nullptr);
}
