#include "rawframe/world_kest/game_files.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rawframe::world_kest {

namespace {

/// A field of the digest: its length, then its bytes, so no two games read
/// as one.
void field(base::Sha256& digest, std::string_view text) {
    const auto kLength = static_cast<std::uint64_t>(text.size());
    std::array<std::byte, 8> prefix{};
    for (std::size_t at = 0; at < prefix.size(); ++at) {
        prefix[at] = static_cast<std::byte>(kLength >> (8U * (7U - at)));
    }
    digest.update(prefix);
    digest.update(text);
}

std::string hexOf(base::Bits128 id) {
    std::array<char, base::kBits128HexDigits> digits{};
    base::formatBits128Hex(id, digits);
    return std::string{digits.data(), digits.size()};
}

} // namespace

void GameFiles::seal() {
    base::Sha256 digest;
    field(digest, "rawframe.world_kest.game_files.v1");
    field(digest, text_);
    for (const Named& document : documents_) {
        field(digest, document.name);
        field(digest, document.text);
    }
    for (const Named& scene : scenes_) {
        field(digest, scene.name);
        field(digest, scene.text);
    }
    for (const auto& [kId, kText] : instanced_) {
        std::array<char, base::kBits128HexDigits> digits{};
        base::formatBits128Hex(kId, digits);
        field(digest, std::string_view{digits.data(), digits.size()});
        field(digest, kText);
    }
    for (std::size_t at = 0; at < meshes_.size(); ++at) {
        field(digest, description_.meshes[at].path);
        digest.update(meshResources_[at].digest.bytes);
    }
    for (const GameScatterResource& scattered : scatters_) {
        field(digest, scattered.path);
        field(digest, scatter::writePlaced(scattered.placed));
    }
    for (const GameSequenceResource& each : sequences_) {
        field(digest, each.path);
        field(digest, sequence::writeSequence(*each.timeline));
    }
    // What of a stand the simulation meets, and nothing of how it looks.
    for (const physics3d::BodyStand& each : bodyStands_) {
        std::string trunks;
        trunks.reserve(each.trunks->size() * 20);
        for (const physics3d::Trunk& kTrunk : *each.trunks) {
            for (const float kNumber : {kTrunk.at[0], kTrunk.at[1], kTrunk.at[2], kTrunk.radius, kTrunk.height}) {
                for (std::uint32_t at = 0; at < 4; ++at) {
                    trunks.push_back(static_cast<char>((std::bit_cast<std::uint32_t>(kNumber) >> (8U * at)) & 0xFFU));
                }
            }
        }
        field(digest, "solid");
        field(digest, trunks);
    }
    for (const GameVfxResource& each : vfx_) {
        field(digest, each.path);
        field(digest, each.text);
    }
    for (std::size_t at = 0; at < tilemapDigests_.size(); ++at) {
        field(digest, tilemaps_[at].path);
        digest.update(tilemapDigests_[at]);
    }
    for (std::size_t at = 0; at < analysisDigests_.size(); ++at) {
        field(digest, analyses_[at].path);
        digest.update(analysisDigests_[at]);
    }
    for (const GameText& text : texts_) {
        field(digest, text.path);
        field(digest, hexOf(text.document));
    }
    for (const GameTextureResource& texture : textures_) {
        field(digest, texture.path);
        field(digest, hexOf(texture.texture));
    }
    for (const GameMaterialResource& material : materials_) {
        field(digest, material.path);
        field(digest, hexOf(material.material));
    }
    for (const Named& graph : graphs_) {
        field(digest, graph.name);
        field(digest, graph.text);
    }
    for (const auto& [kId, kText] : animations_) {
        field(digest, hexOf(kId));
        field(digest, kText);
    }
    for (const std::vector<kest::SourceFile>& files : sources_) {
        for (const kest::SourceFile& file : files) {
            field(digest, file.path);
            field(digest, file.text);
        }
    }
    for (const GameModScene& scene : modScenes_) {
        field(digest, scene.mod);
        field(digest, scene.point);
        field(digest, scene.text);
    }
    for (const GameModProgram& program : modPrograms_) {
        field(digest, program.mod);
        field(digest, program.entry);
        for (const kest::SourceFile& file : program.files) {
            field(digest, file.path);
            field(digest, file.text);
        }
        for (const ModHandler& handler : program.handlers) {
            field(digest, handler.point);
            field(digest, handler.function);
        }
        for (const ModProvider& provider : program.providers) {
            field(digest, "provide");
            field(digest, provider.point);
            field(digest, provider.function);
        }
        for (const ModReplacement& replacement : program.replacements) {
            field(digest, "replace");
            field(digest, replacement.point);
            field(digest, replacement.function);
        }
    }
    digest_ = digest.finish();
}

} // namespace rawframe::world_kest
