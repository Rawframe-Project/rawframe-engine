#pragma once

// The stand importer (`rawframe.stand`): a stand document cooked into a
// resource of its own, its plants packed (rawframe/stand/packed.h), which a
// client reads to draw them. It takes no settings.

#include "rawframe/cook/cook.h"

namespace rawframe::cook {

[[nodiscard]] Importer standImporter() noexcept;

} // namespace rawframe::cook
