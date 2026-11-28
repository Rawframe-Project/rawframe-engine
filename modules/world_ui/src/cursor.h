#pragma once

// The participant `rawframe.world_ui.cursor`: what the first player's
// present systems ask of the mouse cursor, carried to the window's cursor
// (`rawframe.view.cursor`), an image read from the game's textures. Apart
// from the UI's own participant, which the presentation reads from, so the
// cursor it reads back from the presentation makes no cycle.

#include "rawframe/composition/registrar.h"

namespace rawframe::world_ui {

void registerCursor(composition::ParticipantRegistrar& registrar) noexcept;

} // namespace rawframe::world_ui
