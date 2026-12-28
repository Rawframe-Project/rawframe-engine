#pragma once

// The importer of what sound is heard through on headphones
// (`rawframe.hrtf`): a `.maudhrtf` file, which must read as an HRTF set,
// kept as it is.

#include "rawframe/cook/cook.h"

namespace rawframe::cook {

[[nodiscard]] Importer hrtfImporter() noexcept;

} // namespace rawframe::cook
