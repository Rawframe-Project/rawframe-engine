#pragma once

// The visual effect importer (`rawframe.vfx`): a `particles.vfx` document
// cooked into a resource of its own, checked and kept as it was written,
// which a client reads to play it. It takes no settings.

#include "rawframe/cook/cook.h"

namespace rawframe::cook {

[[nodiscard]] Importer vfxImporter() noexcept;

} // namespace rawframe::cook
