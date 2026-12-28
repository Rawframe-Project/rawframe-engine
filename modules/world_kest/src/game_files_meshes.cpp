#include "game_reads.h"
#include "rawframe/content/reads_ahead.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/world_kest/game_files.h"

#include <array>
#include <cstddef>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

namespace {

/// The bytes of meshes decoded together: more hold more of them in memory twice.
constexpr std::size_t kDecodedTogether = 32ULL << 20U;

/// The mesh `read` holds, for the caller to name, with what is solid of it
/// where it `collides`; and that alone where nothing is `drawn`.
result::Result<physics3d::BodyMesh> decodedMesh(const content::VerifiedContent& read, bool collides, bool drawn) {
    // A terrain is kept as the ground it is: a body collides with that, and a
    // scene cuts what it draws from it.
    physics3d::BodyMesh made;
    if (read.descriptor().representation.text() == terrain::kGroundRepresentation) {
        RAWFRAME_TRY_ASSIGN(terrain::Ground kept, terrain::decode(read.bytes()));
        made.ground = std::make_shared<const terrain::Ground>(std::move(kept));
    }
    if (made.ground == nullptr) {
        RAWFRAME_TRY_ASSIGN(mesh::Mesh decoded, mesh::decode(read.bytes()));
        made.mesh = std::make_shared<const mesh::Mesh>(std::move(decoded));
    }
    if (collides) {
        made.solid = physics3d::solidOf(made);
    }
    return drawn ? made : physics3d::BodyMesh{.solid = std::move(made.solid)};
}

/// `count` resources, each verified by `next` in turn and then `take`n on a
/// worker, by its place: so many bytes at a time, decoded together while the
/// next are read.
result::Status decodedTogether(std::size_t count, const execution::Helpers& helpers, auto&& next, auto&& take) {
    std::vector<content::VerifiedContent> read;
    std::size_t bytes = 0;
    for (std::size_t at = 0; at < count; ++at) {
        RAWFRAME_TRY_ASSIGN(content::VerifiedContent one, next(at));
        bytes += one.bytes().size();
        read.push_back(std::move(one));
        if (bytes < kDecodedTogether && at + 1 < count) {
            continue;
        }
        const std::size_t kFirst = at + 1 - read.size();
        RAWFRAME_TRY(execution::share(helpers, read.size(), [&](std::size_t each) -> result::Status {
            return take(kFirst + each, read[each]);
        }));
        read.clear();
        bytes = 0;
    }
    return {};
}

} // namespace

result::Status GameFiles::readMeshes(game_content::GameContent* content,
                                     const std::vector<base::Bits128>& resources,
                                     const execution::Helpers& helpers,
                                     MeshReading reading) {
    if (description_.meshes.empty()) {
        return {};
    }
    if (content == nullptr) {
        return unreadable("a game's meshes are read cooked, from the Runtime's content",
                          description_.meshes.front().path);
    }
    const content::ResourceTypeId kMeshType{mesh::kMeshType};
    const std::array<content::AdmittedRepresentation, 2> kAdmitted = {
        content::AdmittedRepresentation{.type = kMeshType,
                                        .representation = *content::RepresentationId::parse(mesh::kMeshRepresentation)},
        content::AdmittedRepresentation{
            .type = kMeshType, .representation = *content::RepresentationId::parse(terrain::kGroundRepresentation)}};
    RAWFRAME_TRY(content->admit(kAdmitted));
    meshesReadable_ = !content->followed();
    std::vector<content::ResourceRef> references;
    references.reserve(resources.size());
    for (const base::Bits128 kMesh : resources) {
        references.push_back({.id = content::ResourceId{kMesh}, .type = kMeshType});
    }
    content::ReadsAhead reads{content->store(), std::move(references)};
    const bool kCollides = description_.physics.has_value() && description_.physics->dimensions == 3;
    meshes_.resize(resources.size());
    const auto kNamed = [this](std::size_t at) {
        return [this, at](result::Error error) {
            return std::move(error).withContext("name", description_.meshes[at].path);
        };
    };
    return decodedTogether(
        resources.size(),
        helpers,
        [&](std::size_t at) -> result::Result<content::VerifiedContent> {
            auto next = waitedFor(reads.next());
            if (next.has_value()) {
                // What the store has just checked the bytes against.
                meshResources_.push_back({.resource = {.id = content::ResourceId{resources[at]}, .type = kMeshType},
                                          .digest = next->descriptor().digest});
            }
            return std::move(next).transform_error(kNamed(at));
        },
        [&](std::size_t at, const content::VerifiedContent& read) -> result::Status {
            const std::uint64_t kId = description_.meshes[at].id;
            if (reading == MeshReading::Solid && !kCollides) {
                meshes_[at].id = kId;
                return {};
            }
            RAWFRAME_TRY_ASSIGN(
                meshes_[at], decodedMesh(read, kCollides, reading != MeshReading::Solid).transform_error(kNamed(at)));
            meshes_[at].id = kId;
            return {};
        });
}

void GameFiles::letMeshesGo() noexcept {
    if (!meshesReadable_) {
        return;
    }
    for (physics3d::BodyMesh& each : meshes_) {
        each.mesh.reset();
    }
}

result::Status GameFiles::readMeshesAgain(content::ContentStore& store, const execution::Helpers& helpers) {
    std::vector<std::size_t> gone;
    for (std::size_t at = 0; at < meshes_.size(); ++at) {
        if (meshes_[at].mesh == nullptr && meshes_[at].ground == nullptr) {
            gone.push_back(at);
        }
    }
    return decodedTogether(
        gone.size(),
        helpers,
        [&](std::size_t at) {
            return waitedFor(store.read(meshResources_[gone[at]]));
        },
        [&](std::size_t at, const content::VerifiedContent& read) -> result::Status {
            RAWFRAME_TRY_ASSIGN(physics3d::BodyMesh made, decodedMesh(read, false, true));
            meshes_[gone[at]].mesh = std::move(made.mesh);
            return {};
        });
}

} // namespace rawframe::world_kest
