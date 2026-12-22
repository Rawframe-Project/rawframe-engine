#pragma once

// What makes a level one a stand can have, for both who read stands: the
// document's reader and the cooked form's. In floats, as a device has them,
// so that what the first takes the second does too.

#include "rawframe/stand/stand.h"

#include <cstddef>
#include <optional>
#include <string>

namespace rawframe::stand {

/// Why a level that ends at `to` and changes over `margin` cannot come after
/// `before`, where the one before it ends, as the kind's `inKind`th and the
/// stand's `inAll`th, both from 1; none if it can.
[[nodiscard]] std::optional<std::string> refusedLevel(float to,
                                                      float margin,
                                                      std::optional<float> before,
                                                      std::size_t inKind,
                                                      std::size_t inAll,
                                                      const StandLimits& limits);

} // namespace rawframe::stand
