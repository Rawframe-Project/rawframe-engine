// A terrain in the scene: drawn in chunks, each culled alone, near ones as
// the ground is and far ones in fewer triangles, casting where the sun is.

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

/// Hills of 193 samples a side, a meter apart: nine chunks.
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

std::size_t trianglesOf(const SceneFrame& frame) {
    std::size_t made = 0;
    for (const SceneDraw& kDraw : frame.draws) {
        made += kDraw.indexCount / 3;
    }
    return made;
}

} // namespace

RAWFRAME_TEST(ATerrainIsDrawnInChunksByHowFarTheyAre) {
    Rig rig;
    const auto kGround = hills();
    rig.scene = *Scene::create(*rig.schema,
                               {.models = {kModelId},
                                .meshes = {{.id = kLand,
                                            .mesh = std::make_shared<const mesh::Mesh>(*terrain::meshOf(*kGround)),
                                            .ground = kGround}}});
    rig.spawn(Model{.mesh = kLand}, physics3d::Pose3D{.x = -96, .z = -96});
    // From above its middle, looking straight down: every chunk, none of
    // them the whole ground's mesh, each within a mesh the scene gives.
    SceneCamera camera{.eye = {0, 200, 0}, .pitch = -1.57F, .fovY = 1.4F, .aspect = 1};
    const SceneFrame& kAbove = rig.frame(camera);
    RAWFRAME_EXPECT(kAbove.drawn == 1 && kAbove.chunks == 9 && kAbove.chunksCulled == 0 && kAbove.draws.size() == 9);
    std::set<std::pair<std::uint64_t, std::uint32_t>> drawn;
    std::set<std::uint64_t> meshes;
    for (const SceneDraw& kDraw : kAbove.draws) {
        meshes.insert(kDraw.mesh);
        drawn.emplace(kDraw.mesh, kDraw.firstIndex);
        const auto kMesh = rig.scene->mesh(kDraw.mesh);
        RAWFRAME_EXPECT(kDraw.mesh != kLand && kMesh != nullptr &&
                        kDraw.firstIndex + kDraw.indexCount <= kMesh->indices.size());
    }
    // Nine places in one mesh: a device holds a ground as a mesh, not a
    // mesh a chunk.
    RAWFRAME_EXPECT(drawn.size() == 9 && meshes.size() == 1);
    // Standing on it: the chunk underfoot whole, 64 cells a side and its
    // skirt, and what is behind left out.
    camera = {.eye = {-64, 4, -64}, .fovY = 1, .aspect = 1};
    const SceneFrame& kStanding = rig.frame(camera);
    const auto kMost = std::ranges::max(kStanding.draws, {}, &SceneDraw::indexCount).indexCount / 3;
    RAWFRAME_EXPECT(kMost == (2 * 64 * 64) + (2 * 4 * 64));
    RAWFRAME_EXPECT(kStanding.chunksCulled > 0 && kStanding.chunks + kStanding.chunksCulled == 9);
    // The farther the fewer. The hills' coarser levels are about 0.1, 0.4 and
    // 1.4 m off, and half a line of this view is 0.8 mm high for each meter to
    // the nearest point: from 70 m the chunk below is still whole, and from
    // 400, 800 and 3,000 m each is at its second, third and last level.
    std::size_t before = SIZE_MAX;
    for (const double kHigh : {70.0, 400.0, 800.0, 3000.0}) {
        camera = {.eye = {0, kHigh, 0}, .pitch = -1.57F, .fovY = 1.4F, .aspect = 1};
        const std::size_t kTriangles = trianglesOf(rig.frame(camera));
        RAWFRAME_EXPECT(kTriangles < before);
        before = kTriangles;
    }
    // The last has an eighth of the cells each way, however far.
    RAWFRAME_EXPECT(before == std::size_t{9} * ((2 * 8 * 8) + (2 * 4 * 8)));
    camera = {.eye = {0, 100000, 0}, .pitch = -1.57F, .fovY = 1.4F, .aspect = 1};
    RAWFRAME_EXPECT(trianglesOf(rig.frame(camera)) == before);
    // Looking away from all of it, the model is culled.
    camera = {.eye = {0, 200, 0}, .pitch = 1.57F, .fovY = 1, .aspect = 1};
    const SceneFrame& kAway = rig.frame(camera);
    RAWFRAME_EXPECT(kAway.drawn == 0 && kAway.culled == 1 && kAway.chunks == 0 && kAway.draws.empty());
}

RAWFRAME_TEST(ATerrainCastsWithoutItsSkirts) {
    // Upright under the ground, a skirt cast with it is before sloping
    // ground a shadow map set back from a low sun: a dark line at each seam.
    Rig rig;
    const auto kGround = hills();
    rig.scene = *Scene::create(*rig.schema,
                               {.models = {kModelId},
                                .sun = kSunId,
                                .meshes = {{.id = kLand,
                                            .mesh = std::make_shared<const mesh::Mesh>(*terrain::meshOf(*kGround)),
                                            .ground = kGround}}});
    rig.spawn(Model{.mesh = kLand}, physics3d::Pose3D{.x = -96, .z = -96});
    const SceneFrame& kFrame = rig.frame({.eye = {0, 20, 0}, .pitch = -1.57F, .fovY = 1.4F, .aspect = 1});
    RAWFRAME_EXPECT(!kFrame.shadows.casters.empty() && !kFrame.draws.empty());
    // Two triangles a cell of a square of `side` by `side`, and two more for each
    // on the border with a skirt. A map may take a chunk in fewer cells than the
    // eye sees.
    const auto kCells = [](const SceneDraw& draw) {
        return static_cast<std::size_t>(std::sqrt(draw.indexCount / 6.0));
    };
    RAWFRAME_EXPECT(std::ranges::all_of(kFrame.draws, [&](const SceneDraw& draw) {
        // The root of side * side + 4 * side is less than two more than the side.
        const std::size_t kSide = kCells(draw) - 1;
        return draw.indexCount == 6 * ((kSide * kSide) + (4 * kSide));
    }));
    RAWFRAME_EXPECT(std::ranges::all_of(kFrame.shadows.casters, [&](const SceneDraw& draw) {
        return draw.indexCount > 0 && draw.indexCount == 6 * kCells(draw) * kCells(draw);
    }));
}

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
                                .castings = {kCastingId},
                                .meshes = {{.id = kLand,
                                            .mesh = std::make_shared<const mesh::Mesh>(*terrain::meshOf(*kGround)),
                                            .ground = kGround}}});
    const world::EntityHandle kShown = rig.spawn(Model{.mesh = kLand}, physics3d::Pose3D{.x = 1000, .y = 3, .z = -96});
    rig.spawn(Model{.mesh = kLand, .scaleY = 2}, physics3d::Pose3D{});
    const auto kOfKind = [&](std::uint32_t kind) {
        Casting casting{.kind = kind};
        const world::EntityHandle kMade = rig.spawn(Model{.mesh = kLand}, physics3d::Pose3D{});
        RAWFRAME_EXPECT(rig.world.insertErased(kMade, *rig.schema->find(kCastingId), &casting).has_value());
        return kMade;
    };
    const world::EntityHandle kBare = kOfKind(1);
    const world::EntityHandle kUnseen = kOfKind(2);
    // Listed where it is, in view or behind the eye; one scaled is not.
    const SceneFrame& kFrame = rig.frame({.eye = {0, 2, 0}, .fovY = 1, .aspect = 1});
    RAWFRAME_EXPECT(kFrame.grounds.size() == 3 && kFrame.groundsAskew == 1);
    const auto kOf = [&](world::EntityHandle entity) {
        const auto kAt = std::ranges::find(kFrame.grounds, entity, &SceneGround::entity);
        return kAt == kFrame.grounds.end() ? SceneGround{} : *kAt;
    };
    // One that casts nothing is planted and shades nothing; one there only to
    // cast shades, and nothing grows on it.
    const SceneGround kListed = kOf(kShown);
    RAWFRAME_EXPECT(kListed.casts && !kOf(kBare).casts && kOf(kBare).weights == kListed.weights);
    RAWFRAME_EXPECT(kOf(kUnseen).casts && kOf(kUnseen).height == kListed.height && kOf(kUnseen).weights[0] == 0);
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
