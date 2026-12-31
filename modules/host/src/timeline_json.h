#pragma once

// A timeline as text: Chrome's trace format, a JSON array of events, which
// Perfetto and chrome://tracing open and Tracy imports.

#include "rawframe/execution/timeline.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::host {

struct TimelineText {
    std::string json;
    std::size_t spans = 0;
    /// How far back it goes.
    execution::MonotonicDuration reach;
};

/// Most spans in one text, and about the most bytes: of more, the newest are
/// kept.
inline constexpr std::size_t kMostSpansWritten = 262'144;
inline constexpr std::size_t kMostTimelineBytes = std::size_t{64} << 20U;

/// `threads`, read from `timeline`, each named and `process` over them. It holds names of the engine's and the game's
/// parts and times from the first span on, and nothing else of the machine or its user.
[[nodiscard]] TimelineText timelineJson(const execution::Timeline& timeline,
                                        std::vector<execution::Timeline::ThreadSpans> threads,
                                        std::string_view process);

} // namespace rawframe::host
