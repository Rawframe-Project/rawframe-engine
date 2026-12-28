#pragma once

// The textures a scene's materials sample, read together and held,
// and the pictures its World names (the sky's, a reflection probe's, a
// decal's, a grading table), each read alone
// on its first naming, so a game's other textures are never read for one.
// What cannot be read is said so and sampled as white, or is none.

#include "rawframe/composition/participant.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/game_textures/asked.h"
#include "rawframe/game_textures/game_textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/world_kest/game_files.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::render_scene {

class ScenePictures {
public:
    /// At load: asks for the textures `materials` and `postProcesses`
    /// sample, of those the game declares, decoded on a CPU worker; a
    /// material sampling one it does not declare samples white (its
    /// texture made nought), and is said so at start. A render texture is
    /// drawn, not read, and a ground's is held as the cut of its mesh, one of
    /// `meshes`, has it. Their decoded levels take at most `budgetBytes`, and
    /// each picture's at most as much.
    [[nodiscard]] result::Status read(composition::ParticipantContext& context,
                                      const world_kest::GameFiles& files,
                                      std::span<const SceneMesh> meshes,
                                      std::uint64_t budgetBytes,
                                      std::vector<SceneMaterial>& materials,
                                      std::vector<ScenePostProcessMaterial>& postProcesses);
    /// At start: says what load could not ask for, and says through
    /// `emitter` from then on.
    void start(const diagnostics::Emitter& emitter);
    /// The materials and post processes read again from new revisions:
    /// a texture one
    /// samples that load did not read is asked for alone, as a picture is,
    /// so it is not sampled as white until the game is played again.
    void follow(const world_kest::GameFiles& files,
                const std::vector<SceneMaterial>& materials,
                const std::vector<ScenePostProcessMaterial>& postProcesses) noexcept;

    /// Asks for picture `id` on its first naming; nought is none. One the
    /// game does not declare, or that cannot be asked for, is none, and is
    /// said so once.
    void ask(std::uint64_t id, bool awaited = true) noexcept;
    /// Every picture `frame` names, and those its mirror shows.
    void askAll(const SceneFrame& frame) noexcept;
    /// A texture asked for that is still being read, if one is.
    [[nodiscard]] std::optional<std::uint64_t> reading() const noexcept;
    /// Takes finished reads and reloads at `tick`.
    void update(std::uint64_t tick) noexcept;
    /// Texture or picture `id` as it is at `tick`; none before it is read.
    [[nodiscard]] std::shared_ptr<const texture::Texture> texture(std::uint64_t id, std::uint64_t tick) const;

    /// What the textures the game declares take of the memory a device shares
    /// among them, those no material samples too, since a World may come to name
    /// one: what the catalog says of each, before any is read.
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return bytes_;
    }
    /// The materials' textures sampled and ready; the pictures asked for
    /// and ready.
    [[nodiscard]] std::uint64_t sampled() const noexcept {
        return sampled_;
    }
    [[nodiscard]] std::uint64_t texturesReady() const noexcept;
    [[nodiscard]] std::uint64_t picturesRead() const noexcept {
        return pictures_.read();
    }
    [[nodiscard]] std::uint64_t picturesReady() const noexcept {
        return pictures_.ready();
    }

private:
    diagnostics::Emitter emitter_;
    std::unique_ptr<game_textures::GameTextures> textures_;
    std::uint64_t sampled_ = 0;
    std::uint64_t bytes_ = 0;
    /// The textures load read for the materials.
    std::set<std::uint64_t> read_;
    /// The materials naming a texture the game does not declare, and why
    /// the textures could not be asked for.
    std::vector<std::pair<std::string, std::string>> unknownTextures_;
    std::optional<std::string> unreadTextures_;
    /// The pictures asked for.
    game_textures::AskedTextures pictures_{std::nullopt, {}, 0};
    /// The game's ground textures, made at load, and the file and identity
    /// of each whose terrain has no such layers.
    std::map<std::uint64_t, std::shared_ptr<const texture::Texture>> grounds_;
    std::vector<std::pair<std::string, std::string>> bareGrounds_;
};

} // namespace rawframe::render_scene
