#pragma once

// A game's scenes read as spawns: its own scenes, the scenes its
// mods contribute, and its prefabs, each read against the game's components
// and the layouts its program gives them.

#include "rawframe/base/bits128.h"
#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"
#include "rawframe/scene/resolve.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/kest_systems.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

/// The values a spawn gives each of its components, laid out as the
/// program lays each out.
using SpawnValues = std::vector<std::pair<schema::ComponentTypeId, std::vector<std::byte>>>;

/// A scene entity's field that names another: the spawn it is written into,
/// the component and where its entity's slot and generation lie, and the
/// spawn it names.
struct SceneReference {
    std::size_t spawn = 0;
    schema::ComponentTypeId component;
    std::size_t slot = 0;
    std::size_t generation = 0;
    std::size_t target = 0;
};

/// A district of the scene streamed as one: whether it is
/// persistent, and its entities by their places among the spawns.
struct SceneUnit {
    bool persistent = false;
    std::vector<std::size_t> spawns;
};

/// A scene's entities as spawns of one each, and the references among them
/// by their places in that list.
struct SceneSpawns {
    std::vector<GameSpawn> spawns;
    std::vector<SceneReference> references;
    /// Each spawn's entity id in the resolved scene.
    std::vector<base::Bits128> ids;
    /// Its instances streamed as districts, each with the entities it
    /// brings that the scene keeps.
    std::vector<SceneUnit> units;
    /// What the scene takes in memory (`scene::bytesOf`).
    std::size_t bytes = 0;
};

/// Of references in the order of their spawns, as every list of them is made,
/// those written into `spawn`.
[[nodiscard]] inline auto referencesOf(std::span<const SceneReference> references, std::size_t spawn) {
    return std::ranges::equal_range(references, spawn, {}, &SceneReference::spawn);
}

/// Where one of the game's scenes lies among the spawns `addScenes`
/// appends: its path, its first spawn, and each spawn's entity id in
/// the scene, in order.
struct SceneRange {
    std::string path;
    std::size_t first = 0;
    std::vector<base::Bits128> ids;
    /// Its districts, their spawns counted from `first`.
    std::vector<SceneUnit> units;
};

/// Reads scenes for one game: `layouts` in the order of `game.components`.
/// Both must outlive it.
class GameScenes {
public:
    GameScenes(const GameDescription& game, std::span<const kest::TypeLayout> layouts)
        : game_(game), layouts_(layouts), fields_(layouts.size()) {
        for (std::size_t at = 0; at < layouts.size(); ++at) {
            fields_[at].make(layouts[at].fields, &kest::Field::name);
        }
    }

    /// The scene the description names `path`, read with its instances
    /// resolved: its components must be the game's, laid out as the scene
    /// was authored against. `kept` holds the scenes it instances for the
    /// next that names them.
    [[nodiscard]] result::Result<SceneSpawns>
    sceneSpawns(const GameFiles& files, const std::string& path, scene::ResolvedScenes& kept) const;
    /// The same of a scene read already, or refused, named `path` in what
    /// refuses it.
    [[nodiscard]] result::Result<SceneSpawns> sceneSpawns(const GameFiles& files,
                                                          result::Result<scene::Scene> authored,
                                                          const std::string& path,
                                                          scene::ResolvedScenes& kept) const;

    /// A scene's text read as `sceneSpawns` reads it, its persistent
    /// entities named as `addScenes` names them.
    [[nodiscard]] result::Result<SceneSpawns>
    namedSceneSpawns(const GameFiles& files, std::string_view sceneText, const std::string& path) const;

    /// `kept` is one for all that a game makes: these take from its sum, and
    /// are refused past it.
    ///
    /// Appends each scene the description names to `spawns`, its persistent
    /// entities named and its references to `references`, and where each
    /// scene lies among them to `ranges` if given.
    [[nodiscard]] result::Status addScenes(const GameFiles& files,
                                           scene::ResolvedScenes& kept,
                                           std::vector<GameSpawn>& spawns,
                                           std::vector<SceneReference>& references,
                                           std::vector<SceneRange>* ranges = nullptr) const;
    /// Appends each scene a mod contributes: every entity one spawn
    /// holding the point's component and nothing else, so a mod adds values
    /// and never a behavior, a reference, or a persistent name.
    [[nodiscard]] result::Status
    addModScenes(const GameFiles& files, scene::ResolvedScenes& kept, std::vector<GameSpawn>& spawns) const;
    /// Appends each scatter's copies of its prefab: the prefab's
    /// entities once for each placement, each that has a pose placed there,
    /// its own offset and turn within the prefab kept, and each copy's
    /// references among its own entities. A copy is not persistent, as a
    /// prefab's is not.
    [[nodiscard]] result::Status addScatters(const GameFiles& files,
                                             scene::ResolvedScenes& kept,
                                             std::vector<GameSpawn>& spawns,
                                             std::vector<SceneReference>& references) const;
    /// Appends each prefab the description names, as a program spawns it.
    [[nodiscard]] result::Status
    addPrefabs(const GameFiles& files, scene::ResolvedScenes& kept, std::vector<KestPrefab>& prefabs) const;

    /// Takes from `kept` what the values of `spawns` will hold, each
    /// component whole, with what holds it in memory, and once for each
    /// entity: to ask before they are made.
    [[nodiscard]] result::Status takeValues(std::span<const GameSpawn> spawns, scene::ResolvedScenes& kept) const;
    /// The values one spawn gives each of its components.
    [[nodiscard]] result::Result<SpawnValues> spawnValues(const GameSpawn& spawn) const;

private:
    /// Where `field` of `component` holds an entity: a field the description
    /// declares with an `entity` line, laid out as rawframe.world's Entity.
    [[nodiscard]] result::Result<SceneReference>
    referenceIn(std::string_view component, std::string_view field, std::string_view scene) const;
    /// A scene entity that is persistent is named from the scene's identity
    /// and its own id, so the same level in a new World names it the same
    /// (world/persistent.h). A prefab's are not: each copy is named where it
    /// is made.
    [[nodiscard]] result::Status
    namePersistent(const GameFiles& files, const std::string& path, SceneSpawns& scene) const;
    [[nodiscard]] const GameComponent* componentNamed(std::string_view name) const noexcept;

    const GameDescription& game_;
    std::span<const kest::TypeLayout> layouts_;
    /// Each layout's fields by their names.
    std::vector<NameIndex> fields_;
};

} // namespace rawframe::world_kest
