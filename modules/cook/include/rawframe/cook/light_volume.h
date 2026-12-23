#pragma once

// The light volume importer (`rawframe.light_volume`): a volume's document and
// the meshes it names (rawframe/light_volume/document.h), cooked into what each
// place of its box sees (rawframe/light_volume/packed.h), which a client lights
// a room by. Each mesh is an input, so a changed wall is seen again. It takes
// no settings.

#include "rawframe/cook/cook.h"

namespace rawframe::cook {

[[nodiscard]] Importer lightVolumeImporter() noexcept;

} // namespace rawframe::cook
