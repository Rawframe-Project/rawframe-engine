// A program material from its cooked file to what the scene binds: each
// texture in the slot the cook gave it, the scene's own four and the
// material's table's, an instance's overrides in their base's slots, and
// every one of them named to what loads them.

#include "rawframe/material/instance.h"
#include "rawframe/material/material.h"
#include "rawframe/render_scene/materials.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/test/test.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::render_scene;

namespace {

constexpr base::Bits128 kBaseId{.high = 0, .low = 0xc1};
constexpr base::Bits128 kInstanceId{.high = 0, .low = 0xc2};

/// Fourteen textures, as many as a program material reads: 0xa0 to 0xa5 in
/// the fragment stage and 0xb0 to 0xb7 in the vertex stage, every second
/// one read by the texel, the odd ones held to their edge.
material::ProgramMaterial full() {
    material::ProgramMaterial made{.shading = material::Shading::Lit, .moves = true};
    for (std::size_t at = 0; at < material::kProgramTextures; ++at) {
        const bool kVertex = at >= material::kFragmentTextures;
        made.textures.push_back(
            {.texture = {.id = kVertex ? 0xb0 + (at - material::kFragmentTextures) : 0xa0 + at,
                         .address = at % 2 == 1 ? material::Address::Clamp : material::Address::Repeat},
             .stage = kVertex ? material::TextureStage::Vertex : material::TextureStage::Fragment,
             .read = at % 2 == 0 ? material::TextureRead::Sampled : material::TextureRead::Texel,
             .input = static_cast<std::uint8_t>(at < 8 ? at + 1 : 0)});
    }
    const std::vector<std::byte> kContainer = {std::byte{'M'}, std::byte{'R'}, std::byte{'S'}, std::byte{'C'}};
    made.containers.fill(kContainer);
    made.shadows.fill(kContainer);
    return made;
}

CookedMaterial cooked(std::string_view representation, std::vector<std::byte> bytes) {
    return {.representation = std::string{representation}, .revision = {}, .bytes = std::move(bytes)};
}

std::vector<std::uint64_t> named(const SceneTextures& textures) {
    std::vector<std::uint64_t> ids;
    textures.forEach([&ids](const SceneTexture& texture) {
        ids.push_back(texture.id);
    });
    return ids;
}

} // namespace

RAWFRAME_TEST(AProgramsTexturesLieInTheSlotsItsCookGaveThem) {
    const CookedMaterial kProgram = cooked(material::kProgramRepresentation, material::encodeProgram(full()));
    const CookedMaterials kNoBase = [](base::Bits128) -> result::Result<CookedMaterial> {
        RAWFRAME_EXPECT(false);
        return CookedMaterial{};
    };
    Programs programs;
    const auto kMade = sceneMaterialOf(7, kBaseId, kProgram, material::Quality::High, programs, kNoBase);
    RAWFRAME_EXPECT(kMade.has_value());
    if (!kMade.has_value()) {
        return;
    }
    // The first four at the scene's slots, then the rest in order.
    const SceneTextures& kTextures = kMade->textures;
    RAWFRAME_EXPECT(kTextures.base.id == 0xa0 && kTextures.packed.id == 0xa1 && kTextures.emission.id == 0xa2 &&
                    kTextures.normal.id == 0xa3);
    RAWFRAME_EXPECT(kTextures.packed.address == material::Address::Clamp &&
                    kTextures.base.address == material::Address::Repeat);
    std::vector<std::uint64_t> own;
    for (const SceneTexture& kTexture : kTextures.own) {
        own.push_back(kTexture.id);
    }
    RAWFRAME_EXPECT(
        own == (std::vector<std::uint64_t>{0xa4, 0xa5, 0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0, 0, 0, 0}));
    // Each is named to what loads a material's textures, once.
    RAWFRAME_EXPECT(named(kTextures) ==
                    (std::vector<std::uint64_t>{
                        0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7}));
}

RAWFRAME_TEST(AnInstancesTexturesTakeTheirBasesSlots) {
    // One of the scene's slots, one of the fragment stage's in the material's
    // own table, and one the vertex stage reads.
    material::MaterialInstance instance{.base = kBaseId};
    instance.textures[1] = 0xe1;
    instance.textures[5] = 0xe5;
    instance.textures[7] = 0xe7;
    const CookedMaterials kBases = [](base::Bits128 id) -> result::Result<CookedMaterial> {
        RAWFRAME_EXPECT(id == kBaseId);
        return cooked(material::kProgramRepresentation, material::encodeProgram(full()));
    };
    Programs programs;
    const auto kMade = sceneMaterialOf(8,
                                       kInstanceId,
                                       cooked(material::kInstanceRepresentation, material::encodeInstance(instance)),
                                       material::Quality::High,
                                       programs,
                                       kBases);
    RAWFRAME_EXPECT(kMade.has_value() && kMade->program != nullptr);
    if (!kMade.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(named(kMade->textures) ==
                    (std::vector<std::uint64_t>{
                        0xa0, 0xe1, 0xa2, 0xa3, 0xa4, 0xe5, 0xb0, 0xe7, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7}));
    // Its sampler state stays its base's.
    RAWFRAME_EXPECT(kMade->textures.packed.address == material::Address::Clamp &&
                    kMade->textures.own[1].address == material::Address::Clamp);
}

RAWFRAME_TEST(ACookedMaterialSaysInItsOwnDataThatItBlends) {
    // Whoever puts it into a frame by hand, as the thumbnail tool does, has it
    // with the blob: a model of it is glass there, not a solid ball.
    const CookedMaterials kNoBase = [](base::Bits128) -> result::Result<CookedMaterial> {
        RAWFRAME_EXPECT(false);
        return CookedMaterial{};
    };
    std::uint64_t next = 0;
    const auto kSeenThrough = [&](std::string_view representation, std::vector<std::byte> bytes) {
        Programs programs;
        const auto kMade = sceneMaterialOf(
            ++next, kBaseId, cooked(representation, std::move(bytes)), material::Quality::High, programs, kNoBase);
        RAWFRAME_EXPECT(kMade.has_value());
        return kMade.has_value() && blends(kMade->blob);
    };
    material::ProgramMaterial program = full();
    RAWFRAME_EXPECT(!kSeenThrough(material::kProgramRepresentation, material::encodeProgram(program)));
    program.transmits = true;
    RAWFRAME_EXPECT(kSeenThrough(material::kProgramRepresentation, material::encodeProgram(program)));
    program.transmits = false;
    program.blend = material::Blend::Translucent;
    RAWFRAME_EXPECT(kSeenThrough(material::kProgramRepresentation, material::encodeProgram(program)));
    material::Material plain;
    RAWFRAME_EXPECT(!kSeenThrough(material::kMaterialRepresentation, material::encode(plain)));
    plain.blend = material::Blend::Translucent;
    RAWFRAME_EXPECT(kSeenThrough(material::kMaterialRepresentation, material::encode(plain)));
}
