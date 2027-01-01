// What a description's names stand for: a component, a file beside it, and a
// spawn's value.

#include "description_words.h"
#include "navigation.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/world_animation/components.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/layouts.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

std::string pathBeside(std::string_view document, std::string_view named) {
    // From a root it is beside nothing, and what reads it refuses it.
    if (named.starts_with('/')) {
        return std::string{named};
    }
    const std::size_t kSlash = document.rfind('/');
    const std::string kJoined =
        (kSlash == std::string_view::npos ? std::string{} : std::string{document.substr(0, kSlash + 1)}) +
        std::string{named};
    std::vector<std::string_view> parts;
    std::size_t at = 0;
    const std::string_view kWhole = kJoined;
    while (at <= kWhole.size()) {
        const std::size_t kEnd = std::min(kWhole.find('/', at), kWhole.size());
        const std::string_view kPart = kWhole.substr(at, kEnd - at);
        if (kPart == ".." && !parts.empty() && parts.back() != "..") {
            parts.pop_back();
        } else if (!kPart.empty() && kPart != ".") {
            parts.push_back(kPart);
        }
        at = kEnd + 1;
    }
    std::string made;
    for (const std::string_view kPart : parts) {
        made += (made.empty() ? "" : "/") + std::string{kPart};
    }
    return made;
}

std::vector<std::string> sceneNames(const GameDescription& game) {
    std::vector<std::string> names = game.scenes;
    Taken taken;
    for (const std::string& kScene : names) {
        static_cast<void>(taken.takeFile(kScene));
    }
    for (const GamePrefab& prefab : game.prefabs) {
        if (taken.takeFile(prefab.path)) {
            names.push_back(prefab.path);
        }
    }
    return names;
}

const GameComponent* componentNamed(const GameDescription& game, std::string_view name) {
    return game.names.components.find(game.components, &GameComponent::name, name);
}

std::map<std::string_view, std::set<std::string_view>> entityFieldsOf(const GameDescription& game) {
    std::map<std::string_view, std::set<std::string_view>> fields;
    for (const GameEntityField& each : game.entityFields) {
        fields[each.component].insert(each.field);
    }
    return fields;
}

std::string spawnValue(const GameDescription& game, std::string_view component, const GameFieldValue& value) {
    if (value.field == "collisionClass" &&
        (component == physics2d::Body2D::kComponentName || component == physics3d::Body3D::kComponentName)) {
        const auto kClass = std::ranges::find(game.collision.classes, value.value, &GameCollisionClass::name);
        if (kClass != game.collision.classes.end()) {
            return std::to_string(kClass->id);
        }
    }
    if (value.field == "mesh" && component == physics3d::Mesh3D::kComponentName) {
        const GameMesh* const kMesh = game.names.meshes.find(game.meshes, &GameMesh::path, value.value);
        if (kMesh != nullptr) {
            return std::to_string(kMesh->id);
        }
        // A stand's trunks the same way.
        const GameStand* const kStand = game.names.stands.find(game.stands, &GameStand::path, value.value);
        if (kStand != nullptr) {
            return std::to_string(kStand->id);
        }
    }
    // A surface's or a volume's area by its name.
    if (value.field == "area" &&
        (component == NavigationSurface::kComponentName || component == NavigationVolume::kComponentName) &&
        game.navigation.has_value()) {
        const auto kArea = std::ranges::find(game.navigation->areas, value.value, &GameArea::name);
        if (kArea != game.navigation->areas.end()) {
            return std::to_string(2 + (kArea - game.navigation->areas.begin()));
        }
    }
    // A tilemap by its file, for a tiles body and for a canvas's tiles.
    if (value.field == "tilemap") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameTilemap* const kTilemap = game.names.tilemaps.find(game.tilemaps, &GameTilemap::path, value.value);
        if (kTilemap != nullptr && (component == physics2d::Tiles2D::kComponentName ||
                                    (kComponent != nullptr && ofEngineType(*kComponent, "rawframe.canvas.Tilemap")))) {
            return std::to_string(kTilemap->id);
        }
    }
    // A sequence by its file, for a player of it.
    if (value.field == "sequence") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameSequence* const kSequence =
            game.names.sequences.find(game.sequences, &GameSequence::path, value.value);
        if (kSequence != nullptr && kComponent != nullptr && ofEngineType(*kComponent, "rawframe.sequence.Player")) {
            return std::to_string(kSequence->id);
        }
    }
    // A visual effect by its file, for a player of it.
    if (value.field == "vfx") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameVfx* const kVfx = game.names.vfx.find(game.vfx, &GameVfx::path, value.value);
        if (kVfx != nullptr && kComponent != nullptr && ofEngineType(*kComponent, "rawframe.model.Vfx")) {
            return std::to_string(kVfx->id);
        }
    }
    // A cover by its file, for the entity that shows it.
    if (value.field == "cover") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameCover* const kCover = game.names.covers.find(game.covers, &GameCover::path, value.value);
        if (kCover != nullptr && kComponent != nullptr && ofEngineType(*kComponent, "rawframe.model.Cover")) {
            return std::to_string(kCover->id);
        }
    }
    // And a stand by its file.
    if (value.field == "stand") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameStand* const kStand = game.names.stands.find(game.stands, &GameStand::path, value.value);
        if (kStand != nullptr && kComponent != nullptr && ofEngineType(*kComponent, "rawframe.model.Stand")) {
            return std::to_string(kStand->id);
        }
    }
    // And a volume by its file.
    if (value.field == "volume") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameVolume* const kVolume = game.names.volumes.find(game.volumes, &GameVolume::path, value.value);
        if (kVolume != nullptr && kComponent != nullptr && ofEngineType(*kComponent, "rawframe.model.LightVolume")) {
            return std::to_string(kVolume->id);
        }
    }
    if (value.field == "texture") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameTexture* const kTexture = game.names.textures.find(game.textures, &GameTexture::path, value.value);
        if (kComponent != nullptr && ofEngineType(*kComponent, "rawframe.canvas.Sprite") && kTexture != nullptr) {
            return std::to_string(kTexture->id);
        }
    }
    if (value.field == "material") {
        const GameComponent* const kComponent = componentNamed(game, component);
        const GameMaterial* const kMaterial =
            game.names.materials.find(game.materials, &GameMaterial::path, value.value);
        if (kComponent != nullptr && ofEngineType(*kComponent, "rawframe.model.Model") && kMaterial != nullptr) {
            return std::to_string(kMaterial->id);
        }
    }
    if (value.field == "graph" && component == world_animation::Animator::kComponentName) {
        const GameAnimator* const kAnimator =
            game.names.animators.find(game.animators, &GameAnimator::path, value.value);
        if (kAnimator != nullptr) {
            return std::to_string(kAnimator->id);
        }
    }
    return value.value;
}

} // namespace rawframe::world_kest
