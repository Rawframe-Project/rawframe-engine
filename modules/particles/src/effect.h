#pragma once

// A visual effect's document made into an effect of Maul VFX.

#include "rawframe/vfx/vfx.h"

#include <maul-vfx/effect.h>

namespace rawframe::particles {

/// `effect` compiled in `context`, its particles in the order a view that
/// looks some way draws them in where `sorted`; what Maul VFX refuses of it,
/// where it refuses.
[[nodiscard]] mvfxResult
createEffect(mvfxContext* context, const vfx::Vfx& effect, bool sorted, mvfxEffectId& made, mvfxEffectRefusal& refusal);

} // namespace rawframe::particles
