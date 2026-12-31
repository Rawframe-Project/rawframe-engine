#pragma once

// A graph with other clips (`animation.variant`), so that every weapon a figure
// holds shares one graph:
//
//   {
//     "formatVersion": 1,
//     "kind": "animation.variant",
//     "graph": "walker.rfanim",
//     "clips": {
//       "1f00000000000001": "52771075251e7361deaecf4939c72e56"
//     }
//   }
//
// `graph` is the path of the graph it varies, from its own directory. `clips`
// names, by the clip node, the clip that node plays instead; every other node
// plays its own. It is a source alone: what is cooked from it, and played, is the
// graph it makes.

#include "rawframe/animation/graph.h"
#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::animation {

struct GraphVariant {
    std::string graph;
    /// In the order of the nodes, each once.
    std::vector<std::pair<std::uint64_t, base::Bits128>> clips;

    friend bool operator==(const GraphVariant&, const GraphVariant&) = default;
};

/// Refuses (`GraphInvalid`, `OverLimit`) a variant out of its rules.
[[nodiscard]] result::Result<std::string> writeVariant(const GraphVariant& variant, const GraphLimits& limits = {});

/// Reads a variant in its one form, refused as `writeVariant` refuses, or with the
/// document's own errors.
[[nodiscard]] result::Result<GraphVariant> readVariant(std::string_view text, const GraphLimits& limits = {});

/// The graph with the variant's clips. Refuses (`GraphInvalid`) one that names a
/// node the graph has no clip at.
[[nodiscard]] result::Result<Graph> varied(Graph graph, const GraphVariant& variant);

} // namespace rawframe::animation
