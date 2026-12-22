#pragma once

// The cover importer (`rawframe.cover`): a cover document cooked into a
// resource of its own, its text checked and kept as it was written, which a
// client reads to draw it. It takes no settings.

#include "rawframe/cook/cook.h"

namespace rawframe::cook {

[[nodiscard]] Importer coverImporter() noexcept;

} // namespace rawframe::cook
