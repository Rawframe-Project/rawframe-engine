#include "stands.h"

#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/errors.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rawframe::render_scene {

result::Result<StandFeed> StandFeed::create(const schema::SchemaRegistry& registry, const SceneSettings& settings) {
    StandFeed made;
    for (const SceneStandDocument& kDocument : settings.standDocuments) {
        for (const stand::PackedKind& kKind : kDocument.stand->kinds) {
            for (const auto& [kMesh, kMaterialId] : stand::drawnBy(kKind)) {
                const auto kMaterial = std::ranges::find(settings.materials, kMaterialId, &SceneMaterial::id);
                if (kMaterial != settings.materials.end() && blends(kMaterial->blob)) {
                    return result::fail(result::ErrorClass::InvalidArgument,
                                        kRenderSceneDomain,
                                        code(RenderSceneError::BadStand),
                                        "a stand's plants are drawn solid or cut out, never blended");
                }
            }
        }
        made.documents_.insert_or_assign(kDocument.id, kDocument.stand);
    }
    for (const schema::ComponentTypeId kId : settings.stands) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kStand, registry.find(kId));
        if (registry.descriptor(kStand).size != sizeof(Stand)) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                kRenderSceneDomain,
                                code(RenderSceneError::BadComponents),
                                "a component of a stand is not its module's size");
        }
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{kStand, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kTerms, registry));
        made.stands_.push_back(std::move(query));
    }
    return made;
}

void StandFeed::extract(world::World& world, std::optional<schema::ComponentRuntimeId> pose) {
    shown_.clear();
    for (world::ColumnQuery& query : stands_) {
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                Stand stand;
                std::memcpy(&stand, chunk.columns[0] + (row * sizeof(Stand)), sizeof(Stand));
                Shown shown{.entity = chunk.entities[row], .stand = stand.stand};
                if (pose.has_value()) {
                    if (const auto* at =
                            static_cast<const physics3d::Pose3D*>(world.getErased(chunk.entities[row], *pose))) {
                        shown.position = {at->x, at->y, at->z};
                    }
                }
                shown_.push_back(shown);
            }
        });
    }
    // By entity, so that past the limit it is the same ones every frame.
    std::ranges::sort(shown_, {}, &Shown::entity);
}

void StandFeed::into(const std::map<std::uint64_t, std::uint32_t>& materials,
                     const SceneLimits& limits,
                     SceneFrame& frame) const {
    for (const Shown& kShown : shown_) {
        if (kShown.stand == 0) {
            continue;
        }
        const auto kDocument = documents_.find(kShown.stand);
        if (kDocument == documents_.end()) {
            ++frame.unknownStands;
            continue;
        }
        if (!std::ranges::all_of(kShown.position, [](double each) {
                return std::isfinite(each);
            })) {
            ++frame.malformed;
            continue;
        }
        if (frame.stands.size() == limits.maximumStands) {
            ++frame.standsOverLimit;
            continue;
        }
        SceneStand& made = frame.stands.emplace_back();
        made.stand = kDocument->second;
        made.position = kShown.position;
        for (const stand::PackedKind& kKind : made.stand->kinds) {
            for (const auto& [kMesh, kMaterialId] : stand::drawnBy(kKind)) {
                if (const auto kPlace = materials.find(kMaterialId); kPlace != materials.end()) {
                    made.materials.insert(*kPlace);
                } else {
                    ++frame.unknownMaterials;
                }
            }
        }
    }
}

} // namespace rawframe::render_scene
