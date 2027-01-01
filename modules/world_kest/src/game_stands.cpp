#include "rawframe/stand/packed.h"
#include "rawframe/stand/stand.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/game_files.h"

#include <algorithm>
#include <set>
#include <utility>

namespace rawframe::world_kest {

namespace {

/// The stand as it is packed, which is what the picture is drawn from too.
result::Result<stand::Packed> packedOf(const GameStandResource& stand) {
    if (stand.cooked) {
        return stand::packedFrom(std::as_bytes(std::span{stand.bytes}));
    }
    RAWFRAME_TRY_ASSIGN(const stand::Stand kParsed, stand::parseStand(stand.bytes));
    return stand::packed(kParsed);
}

std::vector<physics3d::Trunk> trunksOf(const stand::Packed& stand) {
    std::vector<physics3d::Trunk> made;
    for (std::size_t each = 0; each < stand.plants.size(); ++each) {
        const stand::Standing kStanding =
            stand::standingOf(stand.chunks[each / stand::kChunkPlants], stand.plants[each]);
        const stand::PackedKind& kKind = stand.kinds[kStanding.kind];
        if (kKind.solidRadius > 0) {
            made.push_back({.at = kStanding.at,
                            .radius = kKind.solidRadius * kStanding.wide,
                            .height = kKind.solidHeight * kStanding.high});
        }
    }
    return made;
}

} // namespace

result::Status GameFiles::readBodyStands() {
    std::set<std::uint64_t> meshes;
    for (const GameMesh& mesh : description_.meshes) {
        meshes.insert(mesh.id);
    }
    for (const GameStandResource& kStand : stands_) {
        // A document is long to read, and most have nothing solid.
        if (!kStand.cooked && !kStand.bytes.contains("solid")) {
            continue;
        }
        auto read = packedOf(kStand);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", kStand.path)};
        }
        std::vector<physics3d::Trunk> trunks = trunksOf(*read);
        if (trunks.empty()) {
            continue;
        }
        // A Mesh3D names either.
        if (meshes.contains(kStand.id)) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kWorldKestDomain,
                             code(WorldKestError::BadGameLine),
                             "a stand that is solid has an identity no mesh of the game has")
                    .error()
                    .withContext("name", kStand.path)};
        }
        bodyStands_.push_back(
            {.id = kStand.id, .trunks = std::make_shared<const std::vector<physics3d::Trunk>>(std::move(trunks))});
    }
    return {};
}

} // namespace rawframe::world_kest
