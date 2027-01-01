#include "game_scenes.h"

#include "rawframe/base/elementary.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/scene/resolve.h"
#include "rawframe/scene/scene.h"
#include "rawframe/world/persistent.h"
#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <string>

namespace rawframe::world_kest {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, WorldKestError error, std::string_view why) {
    return result::fail(errorClass, kWorldKestDomain, code(error), why);
}

/// Writes `text` as a value of `field` at `into`: a number, a truth, or, for
/// an enum's tag, one of its cases by name. False when it does not
/// parse or does not fit.
bool writeField(const kest::Field& field, std::string_view text, std::byte* into) {
    const kest::FieldKind kind = field.kind;
    const auto kParse = [text](auto& value) {
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        return error == std::errc{} && end == text.data() + text.size();
    };
    const auto kStore = [into](auto value) {
        std::memcpy(into, &value, sizeof value);
        return true;
    };
    const auto kWhole = [&]<typename T>(T) {
        T value{};
        return kParse(value) && kStore(value);
    };
    switch (kind) {
    case kest::FieldKind::I8:
        return kWhole(std::int8_t{});
    case kest::FieldKind::I16:
        return kWhole(std::int16_t{});
    case kest::FieldKind::I32:
        return kWhole(std::int32_t{});
    case kest::FieldKind::I64:
        return kWhole(std::int64_t{});
    case kest::FieldKind::U8:
        return kWhole(std::uint8_t{});
    case kest::FieldKind::U16:
        return kWhole(std::uint16_t{});
    case kest::FieldKind::U32:
        return kWhole(std::uint32_t{});
    case kest::FieldKind::U64:
        return kWhole(std::uint64_t{});
    case kest::FieldKind::F32:
        return kWhole(float{});
    case kest::FieldKind::F64:
        return kWhole(double{});
    case kest::FieldKind::Bool:
        // A bool is one byte, nought or one.
        if (text == "true" || text == "false") {
            return kStore(static_cast<std::uint8_t>(text == "true" ? 1 : 0));
        }
        return false;
    case kest::FieldKind::Tag: {
        // By name only: a case's number is its place, which an edited enum
        // moves.
        const auto kCase = std::ranges::find(field.cases, text);
        return kCase != field.cases.end() &&
               kStore(static_cast<std::int32_t>(std::distance(field.cases.begin(), kCase)));
    }
    case kest::FieldKind::Payload:
    case kest::FieldKind::Held:
    case kest::FieldKind::Other:
        return false;
    }
    return false;
}

} // namespace

const GameComponent* GameScenes::componentNamed(std::string_view name) const noexcept {
    // parseGame has checked every name.
    const GameComponent* const kFound = world_kest::componentNamed(game_, name);
    return kFound != nullptr ? kFound : game_.components.data();
}

result::Result<SceneReference>
GameScenes::referenceIn(std::string_view component, std::string_view field, std::string_view scene) const {
    const bool kDeclared = std::ranges::any_of(game_.entityFields, [&](const GameEntityField& declared) {
        return declared.component == component && declared.field == field;
    });
    const GameComponent* const kComponent = componentNamed(component);
    const kest::TypeLayout& layout = layouts_[static_cast<std::size_t>(kComponent - game_.components.data())];
    const auto kPart = [&layout, field](std::string_view part) -> const kest::Field* {
        const std::string kName = std::string{field} + "." + std::string{part};
        const auto kFound = std::ranges::find(layout.fields, kName, &kest::Field::name);
        return kFound != layout.fields.end() && kFound->kind == kest::FieldKind::U32 ? &*kFound : nullptr;
    };
    const kest::Field* const kSlot = kPart("slot");
    const kest::Field* const kGeneration = kPart("generation");
    if (!kDeclared || kSlot == nullptr || kGeneration == nullptr) {
        return std::unexpected<result::Error>{refuse(result::ErrorClass::InvalidArgument,
                                                     WorldKestError::UnknownName,
                                                     "a scene's reference is a field the game declares with an "
                                                     "entity line, holding a rawframe.world Entity")
                                                  .error()
                                                  .withContext("scene", scene)
                                                  .withContext("name", field)};
    }
    return SceneReference{.component = kComponent->id, .slot = kSlot->offset, .generation = kGeneration->offset};
}

result::Result<SceneSpawns>
GameScenes::sceneSpawns(const GameFiles& files, const std::string& path, scene::ResolvedScenes& kept) const {
    RAWFRAME_TRY(files.scene(path));
    return sceneSpawns(files, files.takeScene(path), path, kept);
}

result::Result<SceneSpawns> GameScenes::sceneSpawns(const GameFiles& files,
                                                    result::Result<scene::Scene> authored,
                                                    const std::string& path,
                                                    scene::ResolvedScenes& kept) const {
    const auto kRefuse = [&path](WorldKestError error, std::string_view why, std::string_view name) {
        return std::unexpected<result::Error>{refuse(result::ErrorClass::InvalidArgument, error, why)
                                                  .error()
                                                  .withContext("scene", path)
                                                  .withContext("name", name)};
    };
    // Its instances resolved: what spawns is the scene's entities and
    // every entity its instances bring.
    if (!authored.has_value()) {
        return std::unexpected<result::Error>{std::move(authored).error().withContext("scene", path)};
    }
    auto read = scene::resolveInstances(
        *authored,
        [&files](base::Bits128 source) -> result::Result<scene::Scene> {
            RAWFRAME_TRY_ASSIGN(const std::string_view kText, files.sceneById(source));
            return scene::readScene(kText);
        },
        kept);
    if (!read.has_value()) {
        return std::unexpected<result::Error>{std::move(read).error().withContext("scene", path)};
    }
    for (const scene::SchemaMark& mark : read->schema) {
        const GameComponent* const kComponent = world_kest::componentNamed(game_, mark.component);
        if (kComponent == nullptr) {
            return kRefuse(
                WorldKestError::UnknownName, "a scene names a component the game does not declare", mark.component);
        }
        const std::size_t kIndex = static_cast<std::size_t>(kComponent - game_.components.data());
        if (layouts_[kIndex].mark != mark.mark) {
            // The mark the game's layout has, as a scene writes it, so an
            // author writing one by hand learns it.
            std::array<char, 16> digits{};
            const auto [kEnd, kError] =
                std::to_chars(digits.data(), digits.data() + digits.size(), layouts_[kIndex].mark, 16);
            std::string expected(digits.data(), kEnd);
            expected.insert(0, 16 - expected.size(), '0');
            auto refused = kRefuse(
                WorldKestError::BadGameLine,
                "a scene was authored against another layout of a component: `rawframe-author migrate <game>.game "
                "<scene>` brings it to the game's",
                mark.component);
            return std::unexpected<result::Error>{std::move(refused).error().withContext("layout", expected)};
        }
    }
    SceneSpawns made;
    made.bytes = scene::bytesOf(*read);
    std::map<base::Bits128, std::size_t> places;
    for (const scene::SceneEntity& entity : read->entities) {
        places.emplace(entity.id, places.size());
    }
    // Past the last for one an override removed.
    const auto kPlaceOf = [&places](base::Bits128 entity) {
        const auto kFound = places.find(entity);
        return kFound == places.end() ? places.size() : kFound->second;
    };
    // Where a component's field holds its entity, looked up once.
    std::map<std::pair<std::string_view, std::string_view>, SceneReference> known;
    for (const scene::SceneEntity& entity : read->entities) {
        GameSpawn spawn{.count = 1, .components = {}};
        for (const scene::SceneComponent& component : entity.components) {
            GameSpawnComponent part{.component = component.name, .fields = {}};
            for (const scene::SceneField& field : component.fields) {
                if (field.value.kind == scene::FieldValue::Kind::Entity) {
                    auto at = known.find({component.name, field.name});
                    if (at == known.end()) {
                        RAWFRAME_TRY_ASSIGN(const SceneReference kFound, referenceIn(component.name, field.name, path));
                        at = known
                                 .emplace(std::pair<std::string_view, std::string_view>{component.name, field.name},
                                          kFound)
                                 .first;
                    }
                    SceneReference reference = at->second;
                    reference.spawn = made.spawns.size();
                    reference.target = kPlaceOf(field.value.entity);
                    made.references.push_back(std::move(reference));
                    continue;
                }
                // A case goes by its name, as a spawn line writes one.
                part.fields.push_back(
                    GameFieldValue{.field = field.name,
                                   .value = field.value.kind == scene::FieldValue::Kind::True   ? std::string{"true"}
                                            : field.value.kind == scene::FieldValue::Kind::Case ? field.value.caseName
                                                                                                : field.value.number});
            }
            spawn.components.push_back(std::move(part));
        }
        made.spawns.push_back(std::move(spawn));
        made.ids.push_back(entity.id);
    }
    // Each instance streamed as a district: the entities it brings, by the
    // ids it gives them, that are still there once resolved.
    for (const scene::SceneInstance& instance : authored->instances) {
        if (instance.streaming == scene::Streaming::Each) {
            continue;
        }
        SceneUnit unit{.persistent = instance.streaming == scene::Streaming::Persistent, .spawns = {}};
        for (const scene::IdentityMapping& mapping : instance.entities) {
            if (const std::size_t kPlace = kPlaceOf(mapping.instance); kPlace < made.spawns.size()) {
                unit.spawns.push_back(kPlace);
            }
        }
        made.units.push_back(std::move(unit));
    }
    return made;
}

result::Result<SceneSpawns>
GameScenes::namedSceneSpawns(const GameFiles& files, std::string_view sceneText, const std::string& path) const {
    scene::ResolvedScenes kept;
    RAWFRAME_TRY_ASSIGN(SceneSpawns scene, sceneSpawns(files, scene::readScene(sceneText), path, kept));
    RAWFRAME_TRY(namePersistent(files, path, scene));
    return scene;
}

result::Status GameScenes::addScenes(const GameFiles& files,
                                     scene::ResolvedScenes& kept,
                                     std::vector<GameSpawn>& spawns,
                                     std::vector<SceneReference>& references,
                                     std::vector<SceneRange>* ranges) const {
    for (const std::string& path : game_.scenes) {
        RAWFRAME_TRY_ASSIGN(SceneSpawns scene, sceneSpawns(files, path, kept));
        RAWFRAME_TRY(namePersistent(files, path, scene));
        const std::size_t kFirst = spawns.size();
        if (ranges != nullptr) {
            ranges->push_back(SceneRange{.path = path, .first = kFirst, .ids = scene.ids, .units = scene.units});
        }
        for (SceneReference& reference : scene.references) {
            reference.spawn += kFirst;
            reference.target += kFirst;
            references.push_back(reference);
        }
        std::ranges::move(scene.spawns, std::back_inserter(spawns));
    }
    return {};
}

result::Status
GameScenes::addModScenes(const GameFiles& files, scene::ResolvedScenes& kept, std::vector<GameSpawn>& spawns) const {
    for (const GameModScene& contributed : files.modScenes()) {
        const std::string kLabel = contributed.mod + ":" + contributed.point;
        const auto kPoint = std::ranges::find(game_.mods.points, contributed.point, &GameExtensionPoint::name);
        RAWFRAME_TRY_ASSIGN(const SceneSpawns kScene,
                            sceneSpawns(files, scene::readScene(contributed.text), kLabel, kept));
        const bool kOnlyThePoints =
            kPoint != game_.mods.points.end() && kScene.references.empty() &&
            std::ranges::all_of(kScene.spawns, [&kPoint](const GameSpawn& spawn) {
                return spawn.components.size() == 1 && spawn.components[0].component == kPoint->accepts;
            });
        if (!kOnlyThePoints) {
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::InvalidArgument,
                       WorldKestError::ModRefused,
                       "every entity a mod contributes holds the point's component and nothing else")
                    .error()
                    .withContext("mod", contributed.mod)
                    .withContext("point", contributed.point)};
        }
        std::ranges::copy(kScene.spawns, std::back_inserter(spawns));
    }
    return {};
}

result::Status GameScenes::namePersistent(const GameFiles& files, const std::string& path, SceneSpawns& scene) const {
    const std::optional<base::Bits128> kScene = files.sceneIdentity(path);
    for (std::size_t index = 0; index < scene.spawns.size(); ++index) {
        const auto kPart = std::ranges::find(
            scene.spawns[index].components, world::Persistent::kComponentName, &GameSpawnComponent::component);
        if (kPart == scene.spawns[index].components.end()) {
            continue;
        }
        if (!kScene.has_value()) {
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::InvalidArgument,
                       WorldKestError::BadGameLine,
                       "a scene with persistent entities needs a resource identity, from its sidecar")
                    .error()
                    .withContext("scene", path)};
        }
        const world::PersistentEntityId kId = world::persistentFromSource(*kScene, scene.ids[index]);
        kPart->fields = {GameFieldValue{.field = "high", .value = std::to_string(kId.value.high)},
                         GameFieldValue{.field = "low", .value = std::to_string(kId.value.low)}};
    }
    return {};
}

namespace {

/// A spawn's field as a number, nought where it does not give it.
double fieldOf(const GameSpawnComponent& component, std::string_view field) {
    const auto kField = std::ranges::find(component.fields, field, &GameFieldValue::field);
    double value = 0;
    if (kField != component.fields.end()) {
        std::from_chars(kField->value.data(), kField->value.data() + kField->value.size(), value);
    }
    return value;
}

void setField(GameSpawnComponent& component, std::string_view field, double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", value);
    const auto kField = std::ranges::find(component.fields, field, &GameFieldValue::field);
    if (kField != component.fields.end()) {
        kField->value = text;
    } else {
        component.fields.push_back(GameFieldValue{.field = std::string{field}, .value = text});
    }
}

/// A pose put where a placement stands: moved by it, and turned about the
/// vertical by its turn after its own rotation, all noughts being none.
void place(GameSpawnComponent& pose, const scatter::Placement& at, bool threeDimensions) {
    if (threeDimensions) {
        setField(pose, "x", fieldOf(pose, "x") + at.x);
        setField(pose, "y", fieldOf(pose, "y") + at.y);
        setField(pose, "z", fieldOf(pose, "z") + at.z);
        if (at.yaw == 0) {
            return;
        }
        const double kQx = fieldOf(pose, "qx");
        const double kQy = fieldOf(pose, "qy");
        const double kQz = fieldOf(pose, "qz");
        double qw = fieldOf(pose, "qw");
        qw = kQx == 0 && kQy == 0 && kQz == 0 && qw == 0 ? 1 : qw;
        // The turn's quaternion, (0, sin, 0, cos) of half the angle, times
        // the pose's.
        const double kS = base::sin(at.yaw / 2);
        const double kC = base::cos(at.yaw / 2);
        setField(pose, "qx", (kC * kQx) + (kS * kQz));
        setField(pose, "qy", (kC * kQy) + (kS * qw));
        setField(pose, "qz", (kC * kQz) - (kS * kQx));
        setField(pose, "qw", (kC * qw) - (kS * kQy));
        return;
    }
    // In two dimensions the area's second axis is Y.
    setField(pose, "x", fieldOf(pose, "x") + at.x);
    setField(pose, "y", fieldOf(pose, "y") + at.z);
    if (at.yaw == 0) {
        return;
    }
    double c = fieldOf(pose, "c");
    const double kS0 = fieldOf(pose, "s");
    c = c == 0 && kS0 == 0 ? 1 : c;
    setField(pose, "c", (base::cos(at.yaw) * c) - (base::sin(at.yaw) * kS0));
    setField(pose, "s", (base::sin(at.yaw) * c) + (base::cos(at.yaw) * kS0));
}

} // namespace

result::Status GameScenes::addScatters(const GameFiles& files,
                                       scene::ResolvedScenes& kept,
                                       std::vector<GameSpawn>& spawns,
                                       std::vector<SceneReference>& references) const {
    // A prefab many scatters place is read once.
    std::map<std::string, SceneSpawns> placed;
    for (const GameScatterResource& kScattered : files.scatters()) {
        const std::string kPrefab = pathBeside(kScattered.path, kScattered.placed.prefab);
        if (!game_.physics.has_value() || !std::ranges::contains(game_.prefabs, kPrefab, &GamePrefab::path)) {
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::InvalidArgument,
                       WorldKestError::BadGameLine,
                       "a scatter's prefab is one of the game's prefabs, placed by its pose in a game with physics")
                    .error()
                    .withContext("name", kScattered.path)};
        }
        auto read = placed.find(kPrefab);
        if (read == placed.end()) {
            RAWFRAME_TRY_ASSIGN(SceneSpawns scene, sceneSpawns(files, kPrefab, kept));
            read = placed.emplace(kPrefab, std::move(scene)).first;
        }
        const SceneSpawns& kScene = read->second;
        if (auto taken = kept.take(kScene.bytes, kScattered.placed.placements.size()); !taken.has_value()) {
            return std::unexpected<result::Error>{std::move(taken).error().withContext("name", kScattered.path)};
        }
        const bool kThree = game_.physics->dimensions == 3;
        const std::string_view kPose = kThree ? physics3d::Pose3D::kComponentName : physics2d::Pose2D::kComponentName;
        for (const scatter::Placement& kAt : kScattered.placed.placements) {
            const std::size_t kFirst = spawns.size();
            for (const GameSpawn& kSpawn : kScene.spawns) {
                GameSpawn copy = kSpawn;
                const auto kPosed = std::ranges::find(copy.components, kPose, &GameSpawnComponent::component);
                if (kPosed != copy.components.end()) {
                    place(*kPosed, kAt, kThree);
                }
                spawns.push_back(std::move(copy));
            }
            for (SceneReference reference : kScene.references) {
                reference.spawn += kFirst;
                reference.target += kFirst;
                references.push_back(reference);
            }
        }
    }
    return {};
}

result::Status
GameScenes::addPrefabs(const GameFiles& files, scene::ResolvedScenes& kept, std::vector<KestPrefab>& prefabs) const {
    for (const GamePrefab& declared : game_.prefabs) {
        RAWFRAME_TRY_ASSIGN(const SceneSpawns kScene, sceneSpawns(files, declared.path, kept));
        RAWFRAME_TRY(takeValues(kScene.spawns, kept));
        KestPrefab& prefab = prefabs.emplace_back();
        prefab.id = declared.id;
        for (std::size_t index = 0; index < kScene.spawns.size(); ++index) {
            RAWFRAME_TRY_ASSIGN(const SpawnValues kValues, spawnValues(kScene.spawns[index]));
            KestPrefab::Entity& entity = prefab.entities.emplace_back();
            for (const auto& [kComponent, kBytes] : kValues) {
                entity.parts.push_back(KestPrefab::Part{.component = kComponent, .value = kBytes, .references = {}});
            }
            for (const SceneReference& reference : referencesOf(kScene.references, index)) {
                // A program's Entity is its slot and then its generation.
                if (reference.generation != reference.slot + sizeof(std::uint32_t)) {
                    return refuse(result::ErrorClass::InvalidArgument,
                                  WorldKestError::BadGameLine,
                                  "a prefab's reference is an Entity laid out as rawframe.world's");
                }
                const auto kPart = std::ranges::find(entity.parts, reference.component, &KestPrefab::Part::component);
                kPart->references.push_back(
                    KestPrefab::Reference{.offset = reference.slot, .target = reference.target});
            }
        }
    }
    return {};
}

result::Status GameScenes::takeValues(std::span<const GameSpawn> spawns, scene::ResolvedScenes& kept) const {
    for (const GameSpawn& spawn : spawns) {
        std::uint64_t bytes = 0;
        for (const GameSpawnComponent& part : spawn.components) {
            // And what holds it: a pair, and a block of its own.
            bytes += layouts_[static_cast<std::size_t>(componentNamed(part.component) - game_.components.data())].size +
                     sizeof(SpawnValues::value_type) + 16;
        }
        RAWFRAME_TRY(kept.take(bytes, spawn.count));
    }
    return {};
}

result::Result<SpawnValues> GameScenes::spawnValues(const GameSpawn& spawn) const {
    SpawnValues values;
    for (const GameSpawnComponent& part : spawn.components) {
        const std::size_t kIndex = static_cast<std::size_t>(componentNamed(part.component) - game_.components.data());
        const kest::TypeLayout& layout = layouts_[kIndex];
        std::vector<std::byte> bytes(layout.size);
        for (GameFieldValue value : part.fields) {
            value.value = spawnValue(game_, part.component, value);
            const kest::Field* const field = fields_[kIndex].find(layout.fields, &kest::Field::name, value.field);
            if (field == nullptr || !writeField(*field, value.value, bytes.data() + field->offset)) {
                return std::unexpected<result::Error>{refuse(result::ErrorClass::InvalidArgument,
                                                             WorldKestError::UnknownName,
                                                             "a spawn names a field its component lacks, or "
                                                             "gives a value that does not fit it")
                                                          .error()
                                                          .withContext("field", value.field)};
            }
        }
        values.emplace_back(game_.components[kIndex].id, std::move(bytes));
    }
    return values;
}

} // namespace rawframe::world_kest
