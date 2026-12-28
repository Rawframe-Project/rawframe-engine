// A game bringing a textured model whole: the plaza cooked, its
// crate's glTF made a mesh, its materials, and its texture, and the game
// read from its cooked description and from its sources both know each
// subasset by its resource's first half, under the crate's path.

#include "rawframe/cook/animation.h"
#include "rawframe/cook/audio.h"
#include "rawframe/cook/cook.h"
#include "rawframe/cook/game.h"
#include "rawframe/cook/kest.h"
#include "rawframe/cook/material.h"
#include "rawframe/cook/mesh.h"
#include "rawframe/cook/mod.h"
#include "rawframe/cook/scene.h"
#include "rawframe/cook/text.h"
#include "rawframe/cook/texture.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/game_content/cooked_content.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/scene/scene.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/loading_picture.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;

namespace fs = std::filesystem;

namespace {

std::string hexOf(std::uint64_t id) {
    std::string made(16, '0');
    for (std::size_t at = 16; at > 0; --at, id >>= 4U) {
        made[at - 1] = "0123456789abcdef"[id & 0xFU];
    }
    return made;
}

/// What a game's materials and textures are, as `id path` lines in order.
std::vector<std::string> resourcesOf(const world_kest::GameFiles& files) {
    std::vector<std::string> made;
    for (const world_kest::GameMaterialResource& each : files.materials()) {
        made.push_back(hexOf(each.id) + " " + each.path + (each.subasset ? " subasset" : ""));
    }
    for (const world_kest::GameTextureResource& each : files.textures()) {
        made.push_back(hexOf(each.id) + " " + each.path);
    }
    std::ranges::sort(made);
    return made;
}

} // namespace

RAWFRAME_TEST(AGameKnowsItsMeshesSubassetsCookedOrNot) {
    const fs::path kBase = test::scratchDirectory("game_subassets");
    fs::remove_all(kBase);
    const fs::path kOutput = kBase / "content";
    static const std::array<cook::Importer, 12> kImporters = {cook::animationImporter(),
                                                              cook::audioImporter(),
                                                              cook::canvasImporter(),
                                                              cook::gameImporter(),
                                                              cook::kestImporter(),
                                                              cook::materialImporter(),
                                                              cook::meshImporter(),
                                                              cook::modImporter(),
                                                              cook::postProcessImporter(),
                                                              cook::sceneImporter(),
                                                              cook::textImporter(),
                                                              cook::textureImporter()};
    // With a loading picture of the paving, which only this case gives it.
    const fs::path kPlaza = kBase / "plaza";
    fs::create_directories(kBase);
    fs::copy(fs::path{RAWFRAME_SAMPLE_GAMES} / "plaza", kPlaza, fs::copy_options::recursive);
    std::ofstream{kPlaza / "plaza.game", std::ios::app | std::ios::binary} << "loading first.loading\n";
    std::ofstream{kPlaza / "first.loading", std::ios::binary}
        << "{\n  \"kind\": \"ui.loading\",\n  \"formatVersion\": 1,\n  \"ground\": \"#1b1420ff\",\n"
           "  \"layers\": [\n    {\n      \"name\": \"paving\",\n      \"image\": \"9f822820a44af4fc\"\n    }\n  "
           "]\n}\n";
    const auto kCooked =
        cook::cookSources(cook::CookRequest{.sources = kPlaza, .output = kOutput, .importers = kImporters});
    RAWFRAME_EXPECT(kCooked.has_value() && kCooked->failures.empty());

    execution::ManualClock clock;
    execution::CancellationScope scope{clock};
    execution::Executor io{execution::ExecutorSettings{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    RAWFRAME_EXPECT(io.admitOwner(execution::OwnerId{1}, {.maximumPendingTasks = 64}).has_value());
    {
        auto content = game_content::CookedContent::open(io, execution::OwnerId{1}, scope, clock, kOutput);
        RAWFRAME_EXPECT(content.has_value());
        if (content.has_value()) {
            auto fromCooked = world_kest::GameFiles::fromContent(
                **content, content::ResourceId{base::parseBits128Hex("9c729ea87f092246fec883d1a3f8d6cf").value});
            const auto kFromSources = world_kest::GameFiles::fromDirectory(kPlaza / "plaza.game", content->get());
            RAWFRAME_EXPECT(fromCooked.has_value() && kFromSources.has_value());
            if (fromCooked.has_value() && kFromSources.has_value()) {
                const std::vector<std::string> kKnown = resourcesOf(*fromCooked);
                RAWFRAME_EXPECT(kKnown == resourcesOf(*kFromSources));
                // The crate's planks and iron, the mound's grass, and the
                // planks' texture, beside the materials and textures the
                // game's lines name, the sky's picture and the hall's among
                // them, the warmth, a post process, and
                // the monitor's screen; the render texture it shines
                // with is drawn, not read.
                for (const std::string_view kSubasset : {"4fa8f5945fc4b1ae crate.gltf#material/Iron subasset",
                                                         "ea67406491ff8d5d crate.gltf#material/Planks subasset",
                                                         "3aa889e544dcfceb mound.gltf#material/Grass subasset",
                                                         "71cc8dbcf82d6cfa crate.gltf#texture/Planks",
                                                         "9f822820a44af4fc paving.png",
                                                         "a97797a3a58f6d7a sky.hdr",
                                                         "ac452b5e41f745bf hall.hdr",
                                                         "8d099ac296f9483e warmth.rfmaterial",
                                                         "a09d6b8277396fcd monitor.rfmaterial"}) {
                    RAWFRAME_EXPECT(std::ranges::contains(kKnown, kSubasset));
                }
                RAWFRAME_EXPECT(kKnown.size() == 12);
            }
            // For a server the same game, of whose meshes it holds what is solid
            // and nothing that is only drawn.
            const auto kForServer = world_kest::GameFiles::fromContent(
                **content,
                content::ResourceId{base::parseBits128Hex("9c729ea87f092246fec883d1a3f8d6cf").value},
                {},
                nullptr,
                world_kest::MeshReading::Solid);
            RAWFRAME_EXPECT(kForServer.has_value() && fromCooked.has_value() &&
                            kForServer->digest() == fromCooked->digest() && !kForServer->meshes().empty() &&
                            std::ranges::all_of(kForServer->meshes(), [](const physics3d::BodyMesh& mesh) {
                                return mesh.id != 0 && mesh.solid != nullptr && mesh.mesh == nullptr;
                            }));
            // A client lets go of its meshes once they are drawn, and reads those
            // again that it needs: what they are is still what was read.
            if (fromCooked.has_value()) {
                std::vector<std::optional<mesh::Extent>> before;
                const auto kExtents = [&] {
                    std::vector<std::optional<mesh::Extent>> made;
                    for (const physics3d::BodyMesh& kEach : fromCooked->meshes()) {
                        made.push_back(kEach.mesh != nullptr ? std::optional{mesh::extentOf(*kEach.mesh)}
                                                             : std::nullopt);
                    }
                    return made;
                };
                before = kExtents();
                fromCooked->letMeshesGo();
                RAWFRAME_EXPECT(std::ranges::all_of(fromCooked->meshes(), [](const physics3d::BodyMesh& mesh) {
                    return mesh.mesh == nullptr && (mesh.solid != nullptr || mesh.ground != nullptr);
                }));
                RAWFRAME_EXPECT(fromCooked->readMeshesAgain((*content)->store(), {}).has_value() &&
                                kExtents() == before);
            }
            // Its picture is there for whoever waits for one, once. One that
            // cannot be read, here for its image is asked for as a scene, is said and
            // keeps no game from starting.
            world_kest::LoadingPlace place;
            const auto kShownAs = [&](const base::Bits128& type) {
                place.ask({.type = content::ResourceTypeId{type},
                           .representation = *content::RepresentationId::parse(texture::kTextureRepresentation)});
                const auto kGame = world_kest::GameFiles::fromContent(
                    **content,
                    content::ResourceId{base::parseBits128Hex("9c729ea87f092246fec883d1a3f8d6cf").value},
                    {},
                    &place);
                RAWFRAME_EXPECT(kGame.has_value());
                return place.take();
            };
            const auto kShown = kShownAs(texture::kTextureType);
            RAWFRAME_EXPECT(kShown.has_value() && kShown->has_value() && **kShown != nullptr &&
                            (**kShown)->images.size() == 1 && !place.take().has_value());
            const auto kBroken = kShownAs(scene::kSceneType);
            RAWFRAME_EXPECT(kBroken.has_value() && !kBroken->has_value());
        }
    }
    io.stop();
    fs::remove_all(kBase);
}
