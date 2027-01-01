#include "game_persistence.h"

#include "field_kinds.h"
#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace rawframe::world_kest {

namespace {

/// Each component's entity fields (`entityFieldsOf`).
using EntityFields = std::map<std::string_view, std::set<std::string_view>>;

/// Whether `piece` of a component's layout is the slot or generation of one
/// of its entity fields, `named`, and of which.
std::optional<std::string_view> entityPiece(const std::set<std::string_view>& named, const kest::Field& piece) {
    for (const std::string_view kPart : {".slot", ".generation"}) {
        const std::string_view kName = piece.name;
        if (kName.ends_with(kPart)) {
            const auto kFound = named.find(kName.substr(0, kName.size() - kPart.size()));
            return kFound == named.end() ? std::nullopt : std::optional{*kFound};
        }
    }
    return std::nullopt;
}

/// A component's fields as a save names them: each scalar by its Kest path,
/// and each entity field an `entity` line names as one entity field in place
/// of its slot and generation. None, and so no migration, for a layout with
/// a field a save cannot name.
std::vector<world_save::SavedField> savedFields(const std::set<std::string_view>& named,
                                                const kest::TypeLayout& layout) {
    std::vector<world_save::SavedField> fields;
    for (const kest::Field& field : layout.fields) {
        if (const auto kEntity = entityPiece(named, field); kEntity.has_value()) {
            if (field.name.ends_with(".slot")) {
                fields.push_back(world_save::SavedField{.name = std::string{*kEntity},
                                                        .offset = static_cast<std::uint32_t>(field.offset),
                                                        .kind = world_save::FieldKind::Entity});
            }
            continue;
        }
        const auto kKind = savedKind(field.kind);
        if (!kKind.has_value()) {
            return {};
        }
        fields.push_back(world_save::SavedField{
            .name = field.name, .offset = static_cast<std::uint32_t>(field.offset), .kind = *kKind});
    }
    return fields;
}

world_save::SaveDeclaration declaredSave(const GameDescription& game,
                                         std::span<const kest::TypeLayout> layouts,
                                         EntityFields& entities,
                                         const GameSave& line) {
    world_save::SaveDeclaration save{.document = line.document, .components = {}};
    for (const std::string& name : line.components) {
        const GameComponent* const kComponent = componentNamed(game, name);
        const kest::TypeLayout& layout = layouts[static_cast<std::size_t>(kComponent - game.components.data())];
        save.components.push_back(world_save::SavedComponent{
            .id = kComponent->id, .mark = layout.mark, .fields = savedFields(entities[kComponent->name], layout)});
    }
    return save;
}

} // namespace

result::Result<GamePersistence> planPersistence(const GameDescription& game,
                                                std::span<const kest::TypeLayout> layouts) {
    EntityFields entities = entityFieldsOf(game);
    // The pieces of each component that has entity fields, by their names.
    std::map<std::size_t, std::map<std::string_view, const kest::Field*>> pieces;
    for (const GameEntityField& field : game.entityFields) {
        const GameComponent* const kComponent = componentNamed(game, field.component);
        const std::size_t kIndex = static_cast<std::size_t>(kComponent - game.components.data());
        const auto [kPieces, kNew] = pieces.try_emplace(kIndex);
        if (kNew) {
            for (const kest::Field& piece : layouts[kIndex].fields) {
                if (piece.kind == kest::FieldKind::U32) {
                    kPieces->second.emplace(piece.name, &piece);
                }
            }
        }
        const auto kPiece = [&](std::string_view suffix) -> const kest::Field* {
            const auto kFound = kPieces->second.find(field.field + std::string{suffix});
            return kFound == kPieces->second.end() ? nullptr : kFound->second;
        };
        const kest::Field* slot = kPiece(".slot");
        const kest::Field* generation = kPiece(".generation");
        if (slot == nullptr || generation == nullptr || generation->offset != slot->offset + 4) {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                               kWorldKestDomain,
                                                               code(WorldKestError::UnknownName),
                                                               "an entity line names a field that is not an Entity")
                                                      .error()
                                                      .withContext("field", field.field)};
        }
    }
    GamePersistence persistence;
    for (std::size_t index = 0; index < game.components.size() && !persistence.unwritable.has_value(); ++index) {
        const GameComponent& component = game.components[index];
        const kest::TypeLayout& layout = layouts[index];
        world_snapshot::SnapshotComponent projected{.id = component.id, .size = layout.size, .fields = {}};
        for (const kest::Field& piece : layout.fields) {
            if (entityPiece(entities[component.name], piece).has_value()) {
                if (piece.name.ends_with(".slot")) {
                    projected.fields.push_back({piece.offset, world_snapshot::FieldKind::Entity});
                }
                continue;
            }
            const std::optional<world_snapshot::FieldKind> kKind = snapshotKind(piece.kind);
            if (!kKind.has_value()) {
                persistence.unwritable = GameEntityField{.component = component.name, .field = piece.name};
                break;
            }
            projected.fields.push_back({piece.offset, *kKind});
        }
        if (!persistence.unwritable.has_value()) {
            persistence.projection.components.push_back(std::move(projected));
        }
    }
    persistence.save = declaredSave(game, layouts, entities, game.save);
    persistence.playerSave = declaredSave(game, layouts, entities, game.playerSave);
    return persistence;
}

} // namespace rawframe::world_kest
