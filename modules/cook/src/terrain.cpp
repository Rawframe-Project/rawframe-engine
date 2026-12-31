#include "rawframe/cook/terrain.h"

#include "rawframe/content/named_path.h"
#include "rawframe/cook/errors.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/terrain/terrain.h"

#include <filesystem>
#include <functional>
#include <map>
#include <string>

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
    // The terrains round this one, each read once, by its path from this
    // one's directory: a line names one from the directory of the document
    // it is in. Each is an input: a neighbor shaped again is met again.
    std::map<std::string, terrain::Terrain, std::less<>> read;
    std::map<const terrain::Terrain*, std::filesystem::path> directories = {{&kRead, {}}};
    const auto kBeside = [&](const terrain::Terrain& of,
                             terrain::Side side) -> result::Result<const terrain::Terrain*> {
        const std::string& kName = of.beside[static_cast<std::size_t>(side)];
        if (kName.empty()) {
            return nullptr;
        }
        if (!content::portablePath(kName)) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kCookDomain,
                             code(CookError::BadRead),
                             "a terrain beside this one by a name not every system has")
                    .error()
                    .withContext("path", kName)};
        }
        const std::string kPath = (directories.at(&of) / kName).lexically_normal().generic_string();
        auto found = read.find(kPath);
        if (found == read.end()) {
            RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBytes, reads.file(kPath));
            auto parsed = terrain::parseTerrain(textOf(kBytes));
            if (!parsed.has_value()) {
                return std::unexpected<result::Error>{std::move(parsed).error().withContext("beside", kPath)};
            }
            found = read.emplace(kPath, std::move(*parsed)).first;
            directories.emplace(&found->second, std::filesystem::path{kPath}.parent_path());
        }
        return &found->second;
    };
    RAWFRAME_TRY_ASSIGN(const terrain::Ground kGround, terrain::join(kRead, kBeside));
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
