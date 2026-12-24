#pragma once

#include "rawframe/composition/registrar.h"

namespace rawframe::render_canvas_gpu {

/// The participant that shows how far a game's loading is.
void registerLoading(composition::ParticipantRegistrar& registrar) noexcept;

} // namespace rawframe::render_canvas_gpu
