#pragma once

// A pass of a frame timed on the GPU: the one way a recorder,
// the scene's or the canvas's, names a pass it adds to the frame's
// timestamps.

#include "rawframe/render/frame.h"

#include <cstdint>
#include <cstdlib>
#include <source_location>
#include <string_view>

// Maul RHI's own; only the rendering cluster includes its headers and so
// can use one.
struct mrhiPassDef;

namespace rawframe::render {

/// `def`'s pass, of the graphics class, timed in `frame` as `pass`: its
/// start and end written to the frame's timestamps where the frame times
/// its passes; nothing where it does not, or has timed its most.
void timePass(Frame& frame, mrhiPassDef& def, std::string_view pass);

/// TRIAL: a copy's class, or the graphics one where RF_ONE_QUEUE says `all` or names its file.
inline std::int32_t transferClass(std::source_location where = std::source_location::current()) {
    static const char* const kAsked = std::getenv("RF_ONE_QUEUE");
    if (kAsked == nullptr) {
        return 2;
    }
    const std::string_view kList{kAsked};
    std::string_view file{where.file_name()};
    file.remove_prefix(file.find_last_of("/\\") + 1);
    file = file.substr(0, file.find('.'));
    return kList == "all" || kList.find(file) != std::string_view::npos ? 0 : 2;
}

} // namespace rawframe::render
