#pragma once

// The meshes a device let go of and draws again, each read from the game's
// content by itself, on workers, at the revision the game was read with.

#include "rawframe/assets/assets.h"
#include "rawframe/game_textures/asked.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/result/result.h"
#include "rawframe/world_kest/game_files.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::render_scene {

class AskedMeshes {
public:
    /// One that was asked for: read, or why it could not be.
    struct Answer {
        std::uint64_t id = 0;
        result::Result<std::shared_ptr<const mesh::Mesh>> mesh;
    };

    AskedMeshes() = default;
    AskedMeshes(const game_textures::TextureReading& reading, const world_kest::GameFiles& files);

    /// Asks for mesh `id`, one of the game's; nothing while it is on its way.
    void ask(std::uint64_t id);
    /// What was answered since, by `tick`.
    [[nodiscard]] std::vector<Answer> update(std::uint64_t tick);

private:
    struct Read {
        std::unique_ptr<assets::AssetSet> set;
        assets::RequesterId requester;
    };

    [[nodiscard]] result::Result<Read> read(const content::PinnedResourceRef& resource) const;

    std::optional<game_textures::TextureReading> reading_;
    std::map<std::uint64_t, content::PinnedResourceRef> resources_;
    std::map<std::uint64_t, result::Result<Read>> asked_;
};

} // namespace rawframe::render_scene
