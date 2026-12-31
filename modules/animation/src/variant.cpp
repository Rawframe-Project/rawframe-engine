#include "rawframe/animation/variant.h"

#include "graph_parts.h"
#include "rawframe/document/json.h"
#include "text.h"

#include <algorithm>
#include <functional>

namespace rawframe::animation {

namespace {

using document::Value;

/// The longest path a variant names its graph by.
constexpr std::size_t kMaximumPath = 256;

result::Status validate(const GraphVariant& variant, const GraphLimits& limits) {
    if (variant.clips.size() > limits.maximumNodes || variant.graph.size() > kMaximumPath) {
        return graphOverLimit("a variant has more clips, or a longer path, than its limits");
    }
    if (variant.graph.empty() || variant.clips.empty()) {
        return graphInvalid("a variant names a graph, and a clip that changes in it");
    }
    // Either would leave the game's directory on a system that parts names by it.
    if (variant.graph.find_first_of("\\:") != std::string::npos) {
        return graphInvalid("a variant's graph is a path parted by /, without \\ or :");
    }
    if (std::ranges::adjacent_find(variant.clips,
                                   std::ranges::greater_equal{},
                                   [](const auto& each) {
                                       return each.first;
                                   }) != variant.clips.end() ||
        std::ranges::any_of(variant.clips, [](const auto& each) {
            return each.second == base::Bits128{};
        })) {
        return graphInvalid("a variant's clips are each by its node, in order, and each a clip's identity");
    }
    return {};
}

} // namespace

result::Result<std::string> writeVariant(const GraphVariant& variant, const GraphLimits& limits) {
    RAWFRAME_TRY(validate(variant, limits));
    Value clips = Value::object();
    for (const auto& [kNode, kClip] : variant.clips) {
        clips.add(hexOf(kNode), Value::string(hexOf(kClip)));
    }
    Value made = Value::object();
    made.add("formatVersion", Value::integer(1));
    made.add("kind", Value::string("animation.variant"));
    made.add("graph", Value::string(variant.graph));
    made.add("clips", std::move(clips));
    return document::write(made);
}

result::Result<GraphVariant> readVariant(std::string_view text, const GraphLimits& limits) {
    auto parsed = document::parse(text);
    if (!parsed.has_value()) {
        return std::unexpected<result::Error>{std::move(parsed).error()};
    }
    if (!hasMembers(*parsed, {"formatVersion", "kind", "graph", "clips"}) ||
        parsed->find("formatVersion")->integer() != 1 || parsed->find("kind")->text() == nullptr ||
        *parsed->find("kind")->text() != "animation.variant" || parsed->find("graph")->text() == nullptr ||
        parsed->find("clips")->kind() != Value::Kind::Object) {
        return graphInvalid("a variant is format version 1, kind animation.variant, the path of its graph, and clips");
    }
    const Value& clips = *parsed->find("clips");
    if (clips.names().size() > limits.maximumNodes) {
        return graphOverLimit("a variant has more clips than its limit");
    }
    GraphVariant made{.graph = *parsed->find("graph")->text(), .clips = {}};
    for (std::size_t at = 0; at < clips.names().size(); ++at) {
        const Value kName = Value::string(clips.names()[at]);
        const std::optional<std::uint64_t> kNode = bits64Of(&kName);
        const std::optional<base::Bits128> kClip = bits128Of(&clips.items()[at]);
        if (!kNode.has_value() || !kClip.has_value()) {
            return graphInvalid("a variant's clip is a clip's identity, by its node's");
        }
        made.clips.emplace_back(*kNode, *kClip);
    }
    RAWFRAME_TRY_ASSIGN(const std::string kWritten, writeVariant(made, limits));
    if (kWritten != text) {
        return graphInvalid("a variant is not in its canonical form");
    }
    return made;
}

result::Result<Graph> varied(Graph graph, const GraphVariant& variant) {
    for (const auto& [kNode, kClip] : variant.clips) {
        const auto kFound = std::ranges::find(graph.nodes, kNode, &GraphNode::id);
        auto* const node = kFound != graph.nodes.end() ? std::get_if<ClipNode>(&kFound->node) : nullptr;
        if (node == nullptr) {
            return std::unexpected<result::Error>{
                graphInvalid("a variant names a clip node of its graph").error().withContext("node", hexOf(kNode))};
        }
        node->clip = kClip;
    }
    return graph;
}

} // namespace rawframe::animation
