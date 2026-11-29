#pragma once

// The game Studio edits, run in Studio's own process to be drawn in its
// viewport: an inner composition of the game's runtime set, made when a
// game is opened with that game's settings and stopped whole when it
// closes, so each game's World, content and renderers come and go
// together. Its World is an editor's (`world.edited`): nothing plays, and
// it is lent to the scene as a client's with no player, drawn from where
// its preview camera looks. It draws into Studio's own frames.

#include "rawframe/composition/participant.h"
#include "rawframe/composition/registrar.h"
#include "rawframe/result/result.h"
#include "rawframe/view/preview.h"
#include "rawframe/view/view.h"
#include "rawframe/world_tooling/direct.h"
#include "rawframe/world_tooling/window_input.h"

#include <filesystem>
#include <string>

namespace rawframe::studio {

/// What an edited game is run with.
struct EditedGameSettings {
    /// The game description.
    std::filesystem::path game;
    /// The game's content as Studio cooked it, where it holds a
    /// manifest; empty for none.
    std::filesystem::path content;
    /// Further settings lines: its tooling's (`tooling.grants`, what the
    /// session's preview may do) and the scene's (`scene.*`).
    std::string settings;
};

class EditedGame {
public:
    EditedGame() = default;
    EditedGame(const EditedGame&) = delete;
    EditedGame& operator=(const EditedGame&) = delete;
    virtual ~EditedGame() = default;

    /// Runs `settings`'s game, edited, in place of any before. Refuses one
    /// whose runtime set cannot be composed or started, saying why; none
    /// then runs.
    [[nodiscard]] virtual result::Status open(const EditedGameSettings& settings) = 0;
    /// Stops the game running, if one is.
    virtual void close() noexcept = 0;
    [[nodiscard]] virtual bool running() const noexcept = 0;
    /// Where its scene is drawn from and placed in the frame.
    [[nodiscard]] virtual view::PreviewCamera& camera() noexcept = 0;
    /// What landed on the viewport its scene is drawn in, `size` logical
    /// pixels, its points from the viewport's top left, steering the camera
    /// as an editor's viewport camera is flown: the view moves in the
    /// frame drawn this iteration. Whether the camera took it alone.
    virtual bool steer(const world_tooling::WindowInput& input, view::ViewSize size) = 0;
    /// Where the session's preview reaches its tooling in this process
    /// (`ToolingLink::direct`): its endpoint while it runs, none
    /// otherwise. It outlives every game opened.
    [[nodiscard]] virtual world_tooling::DirectTooling& direct() noexcept = 0;
};

inline constexpr composition::Capability<EditedGame> kEditedGame{"rawframe.studio.edited_game"};

/// Contributes `rawframe.studio.edited_game`, which provides `kEditedGame`
/// and runs the open game's composition in every Host phase.
void registerEditedGame(composition::ParticipantRegistrar& registrar) noexcept;

} // namespace rawframe::studio
