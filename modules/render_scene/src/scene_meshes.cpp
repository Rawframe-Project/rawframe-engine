// What a scene gives of its meshes to who draws them, and takes back.

#include "bounded.h"
#include "rawframe/render_scene/scene.h"
#include "scene_state.h"

#include <utility>

namespace rawframe::render_scene {

std::shared_ptr<const mesh::Mesh> Scene::mesh(std::uint64_t id) const {
    const auto kFound = state_->meshes.find(id);
    return kFound != state_->meshes.end() && kFound->second.shared != nullptr ? kFound->second.shared->mesh : nullptr;
}

bool Scene::lacks(std::uint64_t id) const {
    return mesh(id) == nullptr && extent(id).has_value();
}

std::optional<mesh::Extent> Scene::extent(std::uint64_t id) const {
    const auto kFound = state_->meshes.find(id);
    return kFound != state_->meshes.end() && kFound->second.shared != nullptr &&
                   kFound->second.shared->extent.vertices != 0
               ? std::optional{kFound->second.shared->extent}
               : std::nullopt;
}

std::vector<mesh::Extent> Scene::extents() const {
    std::vector<mesh::Extent> made;
    made.reserve(state_->meshes.size());
    for (const auto& [id, held] : state_->meshes) {
        if (held.shared != nullptr && held.shared->extent.vertices != 0) {
            made.push_back(held.shared->extent);
        }
    }
    return made;
}

void Scene::letGo(std::uint64_t id) noexcept {
    const auto kFound = state_->meshes.find(id);
    if (kFound != state_->meshes.end() && kFound->second.shared != nullptr && kFound->second.shared->readable) {
        kFound->second.shared->mesh.reset();
    }
}

void Scene::giveBack(std::uint64_t id, std::shared_ptr<const mesh::Mesh> mesh) noexcept {
    const auto kFound = state_->meshes.find(id);
    if (kFound == state_->meshes.end() || kFound->second.shared == nullptr) {
        return;
    }
    SharedMesh& shared = *kFound->second.shared;
    if (mesh == nullptr) {
        // Nothing of it: no draw waits for it, and nobody asks for it again.
        shared.extent = {};
    }
    shared.mesh = std::move(mesh);
}

} // namespace rawframe::render_scene
