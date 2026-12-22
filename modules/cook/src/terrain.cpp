#include "rawframe/cook/terrain.h"

#include "rawframe/cook/errors.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/terrain/terrain.h"

#include <array>
#include <optional>

namespace rawframe::cook {

namespace {

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kCookDomain,
                            code(CookError::BadSidecar),
                            "a terrain takes no settings");
    }
    return std::string{};
}

std::string_view textOf(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

result::Result<Artifact> cookTerrain(std::span<const std::byte> source, std::string_view, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const terrain::Terrain kRead, terrain::parseTerrain(textOf(source)));
    // The terrain past each side, beside this one as its line names it, is
    // an input: a neighbor shaped again is met again.
    std::array<std::optional<terrain::Terrain>, terrain::kSides> beside;
    std::array<const terrain::Terrain*, terrain::kSides> met{};
    for (std::size_t side = 0; side < terrain::kSides; ++side) {
        if (!kRead.beside[side].empty()) {
            RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBeside, reads.file(kRead.beside[side]));
            auto parsed = terrain::parseTerrain(textOf(kBeside));
            if (!parsed.has_value()) {
                return std::unexpected<result::Error>{
                    std::move(parsed).error().withContext("beside", kRead.beside[side])};
            }
            beside[side] = std::move(*parsed);
            met[side] = &*beside[side];
        }
    }
    RAWFRAME_TRY_ASSIGN(const terrain::Ground kGround, terrain::join(kRead, met));
    std::vector<std::byte> bytes = terrain::encode(kGround);
    return Artifact{.type = content::ResourceTypeId{mesh::kMeshType},
                    .representation = *content::RepresentationId::parse(terrain::kGroundRepresentation),
                    .bytes = std::move(bytes)};
}

} // namespace

Importer terrainImporter() noexcept {
    return Importer{.identity = "rawframe.terrain", .normalize = &normalize, .cook = &cookTerrain};
}

} // namespace rawframe::cook
