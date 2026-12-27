#pragma once

// The languages the person who plays prefers, as their system gives them.

#include "rawframe/composition/participant.h"

#include <string>

namespace rawframe::view {

/// Lent by a program with a window, read before its Host is made and not again:
/// tags in the order they are preferred, `,` between them, empty where the
/// system names none. What shows words picks among those it has.
struct PreferredLocales {
    std::string tags;
};

inline constexpr composition::Capability<PreferredLocales> kPreferredLocales{"rawframe.view.preferred_locales"};

} // namespace rawframe::view
