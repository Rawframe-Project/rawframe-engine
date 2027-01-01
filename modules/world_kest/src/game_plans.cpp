#include "game_plans.h"

#include "physics_facts.h"
#include "rawframe/physics/motion.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_replication/perception.h"

#include <algorithm>

namespace rawframe::world_kest {

physics::CollisionDocument collisionDocumentOf(const GameDescription& game) {
    physics::CollisionDocument document;
    const auto kId = [&game](const std::string& name) {
        return std::ranges::find(game.collision.classes, name, &GameCollisionClass::name)->id;
    };
    for (const GameCollisionClass& declared : game.collision.classes) {
        document.classes.push_back({.id = declared.id, .name = declared.name});
    }
    for (const GameCollisionRule& rule : game.collision.rules) {
        document.rules.push_back({.first = kId(rule.first), .second = kId(rule.second), .rule = rule.rule});
    }
    document.fallback = game.collision.fallback;
    return document;
}

namespace {

/// A body may be made of many shapes, as a tilemap is, so a game with few bodies has
/// room for as many shapes as one that says nothing.
std::uint32_t shapesFor(std::uint32_t bodies) noexcept {
    return std::max(bodies, GamePhysics{}.bodies);
}

} // namespace

physics2d::Physics2DSettings physics2dSettingsOf(const GameDescription& game,
                                                 const std::vector<GameTilemapResource>& tilemaps) {
    physics2d::Physics2DSettings settings{.gravityX = game.physics->gravityX,
                                          .gravityY = game.physics->gravityY,
                                          .substeps = game.physics->substeps,
                                          .bodyCapacity = game.physics->bodies,
                                          .shapeCapacity = shapesFor(game.physics->bodies),
                                          .collision = collisionDocumentOf(game)};
    for (const GameTilemapResource& each : tilemaps) {
        if (each.map != nullptr) {
            settings.tilemaps.push_back(physics2d::BodyTilemap{.id = each.id, .map = each.map});
        }
    }
    return settings;
}

physics3d::Physics3DSettings physics3dSettingsOf(const GameDescription& game, const GameFiles& files) {
    // What is solid is all a World needs, and a plan outlives the start.
    std::vector<physics3d::BodyMesh> meshes = files.meshes();
    for (physics3d::BodyMesh& mesh : meshes) {
        if (mesh.solid != nullptr) {
            mesh = {.id = mesh.id, .mesh = nullptr, .ground = nullptr, .solid = std::move(mesh.solid)};
        }
    }
    return physics3d::Physics3DSettings{.gravityX = game.physics->gravityX,
                                        .gravityY = game.physics->gravityY,
                                        .gravityZ = game.physics->gravityZ,
                                        .substeps = game.physics->substeps,
                                        .bodyCapacity = game.physics->bodies,
                                        .shapeCapacity = shapesFor(game.physics->bodies),
                                        .meshes = std::move(meshes),
                                        .stands = files.bodyStands(),
                                        .collision = collisionDocumentOf(game)};
}

result::Status roomForBodies(const GameDescription& game) {
    const PhysicsFacts kFacts = physicsFacts(game.physics->dimensions);
    std::uint64_t bodies = 0;
    for (const GameSpawn& spawn : game.spawns) {
        // A body, its pose and its velocity, which the facts name first: the step makes
        // a body of what has all three.
        const bool kBody =
            std::ranges::all_of(kFacts.components.first(3), [&spawn](const schema::ComponentLayout& part) {
                return std::ranges::contains(spawn.components, part.name, &GameSpawnComponent::component);
            });
        bodies += kBody ? spawn.count : 0;
    }
    if (bodies <= game.physics->bodies) {
        return {};
    }
    return std::unexpected{
        result::fail(result::ErrorClass::InvalidArgument,
                     kWorldKestDomain,
                     code(WorldKestError::BadGameLine),
                     "a game's spawn lines and scenes make more bodies than its World has room for: its physics line "
                     "says how many, `bodies <count>`")
            .error()
            .withContext("made", std::to_string(bodies))
            .withContext("bodies", std::to_string(game.physics->bodies))};
}

result::Result<std::optional<world_replication::InterestSettings>>
interestOf(const GameDescription& game, std::span<const kest::TypeLayout> layouts) {
    if (!game.interest.has_value()) {
        return std::optional<world_replication::InterestSettings>{};
    }
    const GameInterest& interest = *game.interest;
    // parseGame has checked the name.
    const GameComponent* const kComponent = componentNamed(game, interest.component);
    const kest::TypeLayout& layout = layouts[static_cast<std::size_t>(kComponent - game.components.data())];
    world_replication::InterestSettings settings{
        .position = kComponent->id, .axes = {}, .radius = interest.radius, .leaveRadius = interest.radius * 1.125};
    for (const std::string& axis : interest.axes) {
        const auto kField = std::ranges::find(layout.fields, axis, &kest::Field::name);
        if (kField == layout.fields.end() ||
            (kField->kind != kest::FieldKind::F32 && kField->kind != kest::FieldKind::F64)) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kWorldKestDomain,
                             code(WorldKestError::UnknownName),
                             "an interest line names a field that is not a floating-point number of its component")
                    .error()
                    .withContext("field", axis)};
        }
        settings.axes.push_back(world_replication::WireField{.offset = kField->offset,
                                                             .kind = kField->kind == kest::FieldKind::F32
                                                                         ? world_replication::WireKind::F32
                                                                         : world_replication::WireKind::F64});
    }
    return std::optional{std::move(settings)};
}

result::Result<std::vector<schema::ComponentTypeId>>
replicatedAmong(const GameDescription& game, std::span<const std::string> names, std::string_view why) {
    std::vector<schema::ComponentTypeId> made;
    const std::set<std::string_view> kReplicated{game.replicated.begin(), game.replicated.end()};
    for (const std::string& name : names) {
        const GameComponent* const kComponent = componentNamed(game, name);
        if (!kReplicated.contains(name) || kComponent == nullptr) {
            return std::unexpected<result::Error>{
                result::fail(
                    result::ErrorClass::InvalidArgument, kWorldKestDomain, code(WorldKestError::BadGameLine), why)
                    .error()
                    .withContext("name", name)};
        }
        made.push_back(kComponent->id);
    }
    return made;
}

result::Result<PredictionPlan> predictionOf(const GameDescription& game,
                                            const world_replication::ReplicationTable& table,
                                            std::span<const kest::TypeLayout> layouts,
                                            const GameFiles& files) {
    PredictionPlan plan;
    if (game.predicted.empty()) {
        return plan;
    }
    const std::set<std::string_view> kReplicated{game.replicated.begin(), game.replicated.end()};
    const std::set<std::string_view> kPlayers{game.player.begin(), game.player.end()};
    const std::set<std::string_view> kPredicted{game.predicted.begin(), game.predicted.end()};
    const auto kRefuse = [](std::string_view why, std::string_view subject) {
        return std::unexpected<result::Error>{
            result::fail(result::ErrorClass::InvalidArgument, kWorldKestDomain, code(WorldKestError::BadGameLine), why)
                .error()
                .withContext("name", subject)};
    };
    // parseGame has checked every name.
    const auto kId = [&game](const std::string& name) {
        return componentNamed(game, name)->id;
    };
    if (game.input.empty()) {
        return kRefuse("a game that predicts needs input to predict from", "input");
    }
    // An entity a replicated value names is the mirror's on a client and
    // the predictor's own there: never the same bits to compare.
    std::set<schema::ComponentTypeId> naming;
    for (const world_replication::ComponentCodec& codec : table.components) {
        if (codec.namesEntities()) {
            naming.insert(codec.component);
        }
    }
    const auto kNamesEntities = [&](const std::string& name) {
        return naming.contains(kId(name));
    };
    for (const std::string& name : game.predicted) {
        if (!kPlayers.contains(name) || !kReplicated.contains(name)) {
            return kRefuse("a predicted component is one of the player's and replicates", name);
        }
        if (kNamesEntities(name)) {
            return kRefuse("a predicted component names no entity", name);
        }
        plan.predicted.push_back(kId(name));
    }
    for (const GameSystem& system : game.systems) {
        if (!system.predicted) {
            continue;
        }
        if (!system.randomStreams.empty()) {
            return kRefuse("a predicted system draws from no World stream: a client does not have its state",
                           system.identity);
        }
        for (const GameColumn& column : system.columns) {
            // The moment a player saw is the server's to know: a client
            // stepping its own command does not have it.
            if (column.component == world_replication::Perception::kComponentName) {
                return kRefuse("a predicted system reads no Perception", system.identity);
            }
            if (column.access == world::Access::Write && kReplicated.contains(column.component) &&
                !kPredicted.contains(column.component)) {
                return kRefuse("a predicted system writes no replicated component that is not predicted",
                               system.identity);
            }
        }
    }
    // A predicting client steps its player's body among the level's static
    // bodies; everything that moves besides it is the server's.
    if (game.physics.has_value()) {
        if (game.physics->dimensions == 3) {
            plan.physics3d = physics3dSettingsOf(game, files);
        } else {
            plan.physics2d = physics2dSettingsOf(game, files.tilemaps());
        }
        const PhysicsFacts kFacts = physicsFacts(game.physics->dimensions);
        const GameScenes kScenes{game, layouts};
        for (const GameSpawn& spawn : game.spawns) {
            RAWFRAME_TRY_ASSIGN(SpawnValues values, kScenes.spawnValues(spawn));
            const auto kBody = std::ranges::find(values, kFacts.body, &SpawnValues::value_type::first);
            if (kBody == values.end() || static_cast<std::uint8_t>(kBody->second[kFacts.motion]) !=
                                             static_cast<std::uint8_t>(physics::Motion::Static)) {
                continue;
            }
            for (std::uint32_t made = 0; made < spawn.count; ++made) {
                plan.level.push_back(values);
            }
        }
    }
    for (const std::string& name : game.nearby) {
        if (!kReplicated.contains(name)) {
            return kRefuse("a nearby component replicates", name);
        }
        if (kNamesEntities(name)) {
            return kRefuse("a nearby component names no entity", name);
        }
        plan.nearby.push_back(kId(name));
    }
    return plan;
}

std::set<std::string_view> clientComponents(const GameDescription& game) {
    std::set<std::string_view> reaching{game.replicated.begin(), game.replicated.end()};
    for (const GamePresentation& presentation : game.presentation) {
        reaching.insert(presentation.components.begin(), presentation.components.end());
    }
    return reaching;
}

} // namespace rawframe::world_kest
