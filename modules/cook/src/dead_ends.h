#pragma once

// What a cook tells of a graph whose machine a program sends to its states, and
// that has one it cannot be sent out of or the program's enum has no case for.

#include "rawframe/animation/graph.h"
#include "rawframe/cook/cook.h"
#include "rawframe/graph/graph.h"

#include <string>
#include <string_view>

namespace rawframe::cook {

/// The count it is reported by, the machine's node and the state behind it.
inline constexpr std::string_view kDeadEnd = "deadEnd ";

/// The count a state or a shot without a case is reported by: its graph, its node and it.
inline constexpr std::string_view kUnsaidState = "unsaidState ";

inline void tellDeadEnds(const animation::Graph& graph, Artifact& made) {
    for (const auto& [kNode, kState] : animation::deadEndsOf(graph)) {
        made.report.emplace_back(std::string{kDeadEnd} + graph::nodeIdText(kNode) + " " + kState, 1);
    }
}

} // namespace rawframe::cook
