#include "rawframe/animation/graph.h"

#include "graph_parts.h"
#include "rawframe/animation/errors.h"
#include "rawframe/graph/errors.h"
#include "rawframe/graph/graph.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace rawframe::animation {

using document::Value;

std::unexpected<result::Error> graphInvalid(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::GraphInvalid), why);
}

std::unexpected<result::Error> graphOverLimit(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::OverLimit), why);
}

std::unexpected<result::Error> atNode(result::Error error, std::uint64_t node) {
    return std::unexpected<result::Error>{std::move(error).withContext("node", hexOf(node))};
}

const Parameter* parameterOf(const Graph& graph, std::uint64_t id) {
    const auto kFound = std::ranges::find(graph.parameters, id, &Parameter::id);
    return kFound == graph.parameters.end() ? nullptr : &*kFound;
}

Value hexValue(std::uint64_t id) {
    return Value::string(hexOf(id));
}

Value connectionValue(const Connection& connection) {
    return graph::connectionValue({.node = connection.node, .output = connection.output});
}

std::optional<Connection> connectionOf(const Value& value) {
    std::optional<graph::Connection> found = graph::connectionOf(value);
    if (!found.has_value()) {
        return std::nullopt;
    }
    return Connection{.node = found->node, .output = std::move(found->output)};
}

bool scalarInForm(const Graph& graph, const Scalar& scalar, bool negative) {
    if (const auto* kLiteral = std::get_if<double>(&scalar)) {
        return std::isfinite(*kLiteral) && (negative || *kLiteral >= 0.0);
    }
    const Parameter* kParameter = parameterOf(graph, std::get<ParameterRef>(scalar).parameter);
    return kParameter != nullptr && kParameter->type == ParameterType::Float;
}

Value scalarValue(const Scalar& scalar) {
    if (const auto* kLiteral = std::get_if<double>(&scalar)) {
        return Value::real(*kLiteral);
    }
    Value made = Value::object();
    made.add("parameter", hexValue(std::get<ParameterRef>(scalar).parameter));
    return made;
}

std::optional<Scalar> scalarOf(const Value& value) {
    if (value.kind() == Value::Kind::Number) {
        const std::optional<double> kNumber = numberOf(&value);
        return kNumber.has_value() ? std::optional<Scalar>{*kNumber} : std::nullopt;
    }
    const std::optional<std::uint64_t> kId =
        hasMembers(value, {"parameter"}) ? bits64Of(value.find("parameter")) : std::nullopt;
    return kId.has_value() ? std::optional<Scalar>{ParameterRef{*kId}} : std::nullopt;
}

namespace {

constexpr std::string_view kClipType = "rawframe/clip@1";
constexpr std::string_view kBlendType = "rawframe/blend@1";
constexpr std::string_view kStateMachineType = "rawframe/state_machine@1";
constexpr std::string_view kOutputType = "rawframe/output@1";
constexpr std::string_view kMaskType = "rawframe/mask@1";
constexpr std::string_view kLineSpaceType = "rawframe/blend_space_1d@1";
constexpr std::string_view kPlaneSpaceType = "rawframe/blend_space_2d@1";
constexpr std::string_view kAdditiveType = "rawframe/additive@1";
constexpr std::string_view kOneShotType = "rawframe/one_shot@1";

/// Every type this engine knows; a node of any other is quarantined.
constexpr std::array<std::string_view, 9> kKnownTypes{kClipType,
                                                      kBlendType,
                                                      kStateMachineType,
                                                      kOutputType,
                                                      kMaskType,
                                                      kLineSpaceType,
                                                      kPlaneSpaceType,
                                                      kAdditiveType,
                                                      kOneShotType};

constexpr std::array<std::string_view, 4> kTypes{"bool", "int", "float", "vec2"};
constexpr std::array<std::string_view, 3> kReplications{"server_authoritative", "client_predicted", "local"};
constexpr std::array<std::string_view, 2> kLoops{"clamp", "loop"};

using graph::typeIdInForm;

const GraphNode* nodeOf(const Graph& graph, std::uint64_t id) {
    const auto kFound = std::ranges::lower_bound(graph.nodes, id, {}, &GraphNode::id);
    return kFound == graph.nodes.end() || kFound->id != id ? nullptr : &*kFound;
}

/// To a node there, by an output it has.
bool connectionInForm(const Graph& graph, const Connection& connection) {
    const GraphNode* kNode = nodeOf(graph, connection.node);
    if (kNode == nullptr) {
        return false;
    }
    // A quarantined node's outputs are unknown until its type is.
    return std::holds_alternative<QuarantinedNode>(kNode->node) ? machineName(connection.output)
                                                                : connection.output == "pose";
}

std::vector<const Connection*> connectionsOf(const GraphNode& node) {
    std::vector<const Connection*> made;
    if (const auto* kBlend = std::get_if<BlendNode>(&node.node)) {
        for (const BlendInput& input : kBlend->inputs) {
            made.push_back(&input.from);
        }
    } else if (const auto* kMachine = std::get_if<StateMachineNode>(&node.node)) {
        for (const State& state : kMachine->states) {
            made.push_back(&state.from);
        }
    } else if (const auto* kOutput = std::get_if<OutputNode>(&node.node)) {
        made.push_back(&kOutput->pose);
    } else if (const auto* kMask = std::get_if<MaskNode>(&node.node)) {
        made.push_back(&kMask->inside);
        made.push_back(&kMask->outside);
    } else if (const auto* kAdditive = std::get_if<AdditiveNode>(&node.node)) {
        made.push_back(&kAdditive->base);
        for (const BlendInput& layer : kAdditive->layers) {
            made.push_back(&layer.from);
        }
    } else if (const auto* kOneShot = std::get_if<OneShotNode>(&node.node)) {
        made.push_back(&kOneShot->base);
        for (const State& shot : kOneShot->shots) {
            made.push_back(&shot.from);
        }
    } else if (const auto* kLine = std::get_if<BlendSpace1DNode>(&node.node)) {
        for (const BlendSpacePoint& point : kLine->points) {
            made.push_back(&point.from);
        }
    } else if (const auto* kPlane = std::get_if<BlendSpace2DNode>(&node.node)) {
        for (const BlendSpacePoint& point : kPlane->points) {
            made.push_back(&point.from);
        }
    }
    return made;
}

result::Status parametersInForm(const Graph& graph) {
    std::vector<std::uint64_t> ids;
    for (std::size_t at = 0; at < graph.parameters.size(); ++at) {
        const Parameter& parameter = graph.parameters[at];
        if (!machineName(parameter.name) || (at > 0 && !(graph.parameters[at - 1].name < parameter.name)) ||
            parameter.id == 0) {
            return graphInvalid("a graph's parameters have an identity and a machine name, once each, in name order");
        }
        ids.push_back(parameter.id);
        const double kInitial = parameter.initial[0];
        const bool kRanged = parameter.type == ParameterType::Int || parameter.type == ParameterType::Float;
        bool inForm = finite(parameter.initial) && (kRanged || (!parameter.minimum && !parameter.maximum));
        switch (parameter.type) {
        case ParameterType::Bool:
            inForm = inForm && (kInitial == 0.0 || kInitial == 1.0) && parameter.initial[1] == 0.0;
            break;
        case ParameterType::Int:
            for (const std::optional<double>& bound : {std::optional{kInitial}, parameter.minimum, parameter.maximum}) {
                inForm = inForm && (!bound || (*bound == std::trunc(*bound) && std::abs(*bound) < kIntLimit));
            }
            [[fallthrough]];
        case ParameterType::Float:
            inForm = inForm && parameter.initial[1] == 0.0 &&
                     (!parameter.minimum || (std::isfinite(*parameter.minimum) && *parameter.minimum <= kInitial)) &&
                     (!parameter.maximum || (std::isfinite(*parameter.maximum) && kInitial <= *parameter.maximum));
            break;
        case ParameterType::Vec2:
            break;
        }
        if (!inForm) {
            return graphInvalid("a parameter's default is of its type, within its minimum and maximum, which only int "
                                "and float parameters have");
        }
    }
    std::ranges::sort(ids);
    if (std::ranges::adjacent_find(ids) != ids.end()) {
        return graphInvalid("a graph has each parameter identity once");
    }
    return {};
}

Value parameterValue(const Parameter& parameter) {
    Value made = Value::object();
    made.add("parameter", hexValue(parameter.id));
    made.add("type", Value::string(std::string{kTypes[static_cast<std::size_t>(parameter.type)]}));
    switch (parameter.type) {
    case ParameterType::Bool:
        made.add("default", Value::boolean(parameter.initial[0] != 0.0));
        break;
    case ParameterType::Int:
        made.add("default", Value::integer(static_cast<std::int64_t>(parameter.initial[0])));
        break;
    case ParameterType::Float:
        made.add("default", Value::real(parameter.initial[0]));
        break;
    case ParameterType::Vec2:
        made.add("default", arrayOf({parameter.initial[0], parameter.initial[1], 0.0, 0.0}, 2));
        break;
    }
    const auto kBound = [&parameter](double bound) {
        return parameter.type == ParameterType::Int ? Value::integer(static_cast<std::int64_t>(bound))
                                                    : Value::real(bound);
    };
    if (parameter.minimum.has_value()) {
        made.add("minimum", kBound(*parameter.minimum));
    }
    if (parameter.maximum.has_value()) {
        made.add("maximum", kBound(*parameter.maximum));
    }
    made.add("replication", Value::string(std::string{kReplications[static_cast<std::size_t>(parameter.replication)]}));
    return made;
}

result::Result<Parameter> parameterOf(const std::string& name, const Value& value) {
    const std::optional<std::size_t> kType = placeOf(kTypes, value.find("type"));
    const std::optional<std::size_t> kReplication = placeOf(kReplications, value.find("replication"));
    const std::optional<std::uint64_t> kId = bits64Of(value.find("parameter"));
    const Value* initial = value.find("default");
    const Value* minimum = value.find("minimum");
    const Value* maximum = value.find("maximum");
    const std::size_t kMembers = 4 + (minimum != nullptr ? 1 : 0) + (maximum != nullptr ? 1 : 0);
    if (value.kind() != Value::Kind::Object || value.names().size() != kMembers || !kType.has_value() ||
        !kReplication.has_value() || !kId.has_value() || initial == nullptr) {
        return graphInvalid("a parameter is its identity, a type, a default, an optional minimum and maximum, and a "
                            "replication class");
    }
    Parameter made{.name = name,
                   .id = *kId,
                   .type = static_cast<ParameterType>(*kType),
                   .replication = static_cast<Replication>(*kReplication)};
    std::optional<ParameterValue> kInitial;
    if (made.type == ParameterType::Bool && initial->truth().has_value()) {
        kInitial = ParameterValue{*initial->truth() ? 1.0 : 0.0, 0.0};
    } else if (made.type == ParameterType::Vec2) {
        const auto kNumbers = numbersOf(initial, 2);
        if (kNumbers.has_value()) {
            kInitial = ParameterValue{(*kNumbers)[0], (*kNumbers)[1]};
        }
    } else if (made.type != ParameterType::Bool && numberOf(initial).has_value()) {
        kInitial = ParameterValue{*numberOf(initial), 0.0};
    }
    if (!kInitial.has_value() || (minimum != nullptr && !numberOf(minimum).has_value()) ||
        (maximum != nullptr && !numberOf(maximum).has_value())) {
        return graphInvalid("a parameter's default is of its type, and its bounds numbers");
    }
    made.initial = *kInitial;
    if (minimum != nullptr) {
        made.minimum = numberOf(minimum);
    }
    if (maximum != nullptr) {
        made.maximum = numberOf(maximum);
    }
    return made;
}

/// A known node's record: type, params, inputs.
Value nodeValue(const Graph& graph, const GraphNode& node) {
    Value params = Value::object();
    Value inputs = Value::object();
    std::string_view type;
    if (const auto* kClip = std::get_if<ClipNode>(&node.node)) {
        type = kClipType;
        params.add("clip", Value::string(hexOf(kClip->clip)));
        if (kClip->loop.has_value()) {
            params.add("loop", Value::string(std::string{kLoops[static_cast<std::size_t>(*kClip->loop)]}));
        }
        if (kClip->speed != Scalar{1.0}) {
            params.add("speed", scalarValue(kClip->speed));
        }
    } else if (const auto* kBlend = std::get_if<BlendNode>(&node.node)) {
        type = kBlendType;
        addPhaseSync(kBlend->phaseSync, params);
        Value weights = Value::object();
        for (const BlendInput& input : kBlend->inputs) {
            inputs.add(input.name, connectionValue(input.from));
            if (input.weight != Scalar{1.0}) {
                weights.add(input.name, scalarValue(input.weight));
            }
        }
        if (!weights.items().empty()) {
            params.add("weights", std::move(weights));
        }
    } else if (const auto* kMachine = std::get_if<StateMachineNode>(&node.node)) {
        type = kStateMachineType;
        params = stateMachineParams(graph, *kMachine);
        inputs = stateMachineInputs(*kMachine);
    } else if (const auto* kMask = std::get_if<MaskNode>(&node.node)) {
        type = kMaskType;
        params.add("mask", Value::string(hexOf(kMask->mask)));
        inputs.add("inside", connectionValue(kMask->inside));
        inputs.add("outside", connectionValue(kMask->outside));
    } else if (const auto* kAdditive = std::get_if<AdditiveNode>(&node.node)) {
        type = kAdditiveType;
        // The base among the layers, all in name order.
        Value weights = Value::object();
        bool based = false;
        for (const BlendInput& layer : kAdditive->layers) {
            if (!based && std::string_view{"base"} < layer.name) {
                inputs.add("base", connectionValue(kAdditive->base));
                based = true;
            }
            inputs.add(layer.name, connectionValue(layer.from));
            if (layer.weight != Scalar{1.0}) {
                weights.add(layer.name, scalarValue(layer.weight));
            }
        }
        if (!based) {
            inputs.add("base", connectionValue(kAdditive->base));
        }
        if (!weights.items().empty()) {
            params.add("weights", std::move(weights));
        }
    } else if (const auto* kOneShot = std::get_if<OneShotNode>(&node.node)) {
        type = kOneShotType;
        params = oneShotParams(*kOneShot);
        inputs = oneShotInputs(*kOneShot);
    } else if (const auto* kLine = std::get_if<BlendSpace1DNode>(&node.node)) {
        type = kLineSpaceType;
        params = blendSpaceParams(*kLine);
        inputs = blendSpaceInputs(kLine->points);
    } else if (const auto* kPlane = std::get_if<BlendSpace2DNode>(&node.node)) {
        type = kPlaneSpaceType;
        params = blendSpaceParams(*kPlane);
        inputs = blendSpaceInputs(kPlane->points);
    } else {
        type = kOutputType;
        inputs.add("pose", connectionValue(std::get<OutputNode>(node.node).pose));
    }
    Value made = Value::object();
    made.add("type", Value::string(std::string{type}));
    made.add("params", std::move(params));
    made.add("inputs", std::move(inputs));
    return made;
}

/// A clip node's params: its clip, and optionally its loop and speed.
result::Result<ClipNode> clipNodeOf(const Value& params, const Value& inputs) {
    const Value* loop = params.find("loop");
    const Value* speed = params.find("speed");
    const std::size_t kMembers = 1 + (loop != nullptr ? 1 : 0) + (speed != nullptr ? 1 : 0);
    const std::optional<base::Bits128> kClip = bits128Of(params.find("clip"));
    const std::optional<std::size_t> kLoop = loop != nullptr ? placeOf(kLoops, loop) : std::nullopt;
    const std::optional<Scalar> kSpeed = speed != nullptr ? scalarOf(*speed) : std::nullopt;
    if (params.names().size() != kMembers || !inputs.items().empty() || !kClip.has_value() ||
        (loop != nullptr && !kLoop.has_value()) || (speed != nullptr && !kSpeed.has_value())) {
        return graphInvalid("a clip node's params are its clip, and optionally a loop and a speed; it has no inputs");
    }
    ClipNode made{.clip = *kClip, .speed = kSpeed.value_or(Scalar{1.0}), .loop = std::nullopt};
    if (kLoop.has_value()) {
        made.loop = static_cast<Loop>(*kLoop);
    }
    return made;
}

result::Result<BlendNode> blendNodeOf(const Value& params, const Value& inputs) {
    const Value* weights = params.find("weights");
    RAWFRAME_TRY_ASSIGN(const auto kSync, phaseSyncOf(params));
    if (params.names().size() != (weights != nullptr ? 1U : 0U) + kSync.second ||
        (weights != nullptr && weights->kind() != Value::Kind::Object)) {
        return graphInvalid("a blend node's params are its weights and its phase sync");
    }
    BlendNode made;
    made.phaseSync = kSync.first;
    for (std::size_t at = 0; at < inputs.names().size(); ++at) {
        const std::optional<Connection> kFrom = connectionOf(inputs.items()[at]);
        if (!kFrom.has_value()) {
            return graphInvalid("a blend node's inputs are connections");
        }
        made.inputs.push_back(BlendInput{.name = inputs.names()[at], .from = *kFrom, .weight = 1.0});
    }
    for (std::size_t at = 0; weights != nullptr && at < weights->names().size(); ++at) {
        const auto kInput = std::ranges::find(made.inputs, weights->names()[at], &BlendInput::name);
        const std::optional<Scalar> kWeight = scalarOf(weights->items()[at]);
        if (kInput == made.inputs.end() || !kWeight.has_value()) {
            return graphInvalid("a blend node weighs its own inputs, by number or parameter");
        }
        kInput->weight = *kWeight;
    }
    return made;
}

result::Result<GraphNode> nodeOf(std::uint64_t id, const Value& record) {
    const Value* type = record.find("type");
    if (type == nullptr || type->kind() != Value::Kind::String || !typeIdInForm(*type->text())) {
        return graphInvalid("a node's type is namespace/name@version");
    }
    const std::string_view kType = *type->text();
    if (!std::ranges::contains(kKnownTypes, kType)) {
        // Kept whole and never read further.
        return GraphNode{.id = id,
                         .node = QuarantinedNode{.type = std::string{kType}, .record = document::writeCompact(record)}};
    }
    if (!hasMembers(record, {"type", "params", "inputs"}) || record.find("params")->kind() != Value::Kind::Object ||
        record.find("inputs")->kind() != Value::Kind::Object) {
        return graphInvalid("a node is its type, its params, and its inputs");
    }
    const Value& params = *record.find("params");
    const Value& inputs = *record.find("inputs");
    if (kType == kClipType) {
        RAWFRAME_TRY_ASSIGN(ClipNode made, clipNodeOf(params, inputs));
        return GraphNode{.id = id, .node = made};
    }
    if (kType == kBlendType) {
        RAWFRAME_TRY_ASSIGN(BlendNode made, blendNodeOf(params, inputs));
        return GraphNode{.id = id, .node = std::move(made)};
    }
    if (kType == kStateMachineType) {
        RAWFRAME_TRY_ASSIGN(StateMachineNode made, stateMachineOf(params, inputs));
        return GraphNode{.id = id, .node = std::move(made)};
    }
    if (kType == kAdditiveType) {
        // Read as a blend of every input, then the base taken out.
        RAWFRAME_TRY_ASSIGN(BlendNode read, blendNodeOf(params, inputs));
        const auto kBase = std::ranges::find(read.inputs, "base", &BlendInput::name);
        if (read.phaseSync.has_value() || kBase == read.inputs.end() || kBase->weight != Scalar{1.0}) {
            return graphInvalid("an additive node's inputs are its base and its layers, which alone are weighed");
        }
        AdditiveNode made{.base = kBase->from, .layers = {}};
        read.inputs.erase(kBase);
        made.layers = std::move(read.inputs);
        return GraphNode{.id = id, .node = std::move(made)};
    }
    if (kType == kOneShotType) {
        RAWFRAME_TRY_ASSIGN(OneShotNode made, oneShotOf(params, inputs));
        return GraphNode{.id = id, .node = std::move(made)};
    }
    if (kType == kLineSpaceType) {
        RAWFRAME_TRY_ASSIGN(BlendSpace1DNode made, blendSpace1DOf(params, inputs));
        return GraphNode{.id = id, .node = std::move(made)};
    }
    if (kType == kPlaneSpaceType) {
        RAWFRAME_TRY_ASSIGN(BlendSpace2DNode made, blendSpace2DOf(params, inputs));
        return GraphNode{.id = id, .node = std::move(made)};
    }
    if (kType == kMaskType) {
        const std::optional<base::Bits128> kMask =
            hasMembers(params, {"mask"}) ? bits128Of(params.find("mask")) : std::nullopt;
        const std::optional<Connection> kInside =
            hasMembers(inputs, {"inside", "outside"}) ? connectionOf(*inputs.find("inside")) : std::nullopt;
        const std::optional<Connection> kOutside =
            kInside.has_value() ? connectionOf(*inputs.find("outside")) : std::nullopt;
        if (!kMask.has_value() || !kOutside.has_value()) {
            return graphInvalid("a mask node's one param is its mask, and its inputs are inside and outside");
        }
        return GraphNode{.id = id, .node = MaskNode{.mask = *kMask, .inside = *kInside, .outside = *kOutside}};
    }
    const std::optional<Connection> kPose =
        hasMembers(inputs, {"pose"}) ? connectionOf(*inputs.find("pose")) : std::nullopt;
    if (!params.items().empty() || !kPose.has_value()) {
        return graphInvalid("an output node has no params and one input, its pose");
    }
    return GraphNode{.id = id, .node = OutputNode{.pose = *kPose}};
}

Value interfaceValue(const Graph& graph) {
    Value parameters = Value::object();
    for (const Parameter& parameter : graph.parameters) {
        parameters.add(parameter.name, parameterValue(parameter));
    }
    Value made = Value::object();
    made.add("parameters", std::move(parameters));
    return made;
}

/// A graph error as this module's: the grammar's rules are the graph's.
std::unexpected<result::Error> asAnimation(result::Error error) {
    if (error.domain() != graph::kGraphDomain) {
        return std::unexpected<result::Error>{std::move(error)};
    }
    return error.code() == graph::code(graph::GraphError::OverLimit) ? graphOverLimit(error.description())
                                                                     : graphInvalid(error.description());
}

/// The graph as the grammar holds it: each node's record, a
/// quarantined one as it was read.
result::Result<graph::Document> documentOf(const Graph& animation) {
    graph::Document made{.kind = "animation.graph", .interface = interfaceValue(animation)};
    for (const GraphNode& node : animation.nodes) {
        if (const auto* kQuarantined = std::get_if<QuarantinedNode>(&node.node)) {
            auto record = document::parse(kQuarantined->record);
            if (!record.has_value()) {
                return graphInvalid("a quarantined node's record is JSON");
            }
            made.nodes.push_back({.id = node.id, .record = std::move(*record)});
        } else {
            made.nodes.push_back({.id = node.id, .record = nodeValue(animation, node)});
        }
    }
    if (!animation.modifiers.empty()) {
        made.sections.emplace_back("modifiers", modifiersValue(animation.modifiers));
    }
    for (const auto& [kNode, kDrawing] : animation.presentation) {
        auto drawing = document::parse(kDrawing);
        if (!drawing.has_value()) {
            return graphInvalid("a graph's presentation draws its nodes as JSON");
        }
        made.presentation.emplace_back(kNode, std::move(*drawing));
    }
    return made;
}

graph::Limits limitsOf(const GraphLimits& limits) {
    return {.maximumNodes = limits.maximumNodes};
}

} // namespace

result::Status validate(const Graph& graph, const GraphLimits& limits) {
    if (graph.nodes.size() > limits.maximumNodes || graph.parameters.size() > limits.maximumParameters) {
        return graphOverLimit("a graph has more nodes or parameters than its limits");
    }
    RAWFRAME_TRY(parametersInForm(graph));
    std::size_t outputs = 0;
    const auto kInForm = [&](const GraphNode& node) -> result::Status {
        if (const auto* kClip = std::get_if<ClipNode>(&node.node)) {
            if (kClip->clip == base::Bits128{} || !scalarInForm(graph, kClip->speed, true)) {
                return graphInvalid("a clip node names its clip, and its speed is a number or a float parameter");
            }
        } else if (const auto* kBlend = std::get_if<BlendNode>(&node.node)) {
            if (kBlend->inputs.empty() || kBlend->inputs.size() > limits.maximumInputs) {
                return kBlend->inputs.empty() ? graphInvalid("a blend node has an input")
                                              : graphOverLimit("a blend node has more inputs than its limit");
            }
            for (std::size_t input = 0; input < kBlend->inputs.size(); ++input) {
                const BlendInput& each = kBlend->inputs[input];
                if (!machineName(each.name) || (input > 0 && !(kBlend->inputs[input - 1].name < each.name)) ||
                    !scalarInForm(graph, each.weight, false)) {
                    return graphInvalid(
                        "a blend node's inputs are machine names in order, weighed by a number of nought "
                        "or more or by a float parameter");
                }
            }
            std::vector<std::string_view> names;
            for (const BlendInput& input : kBlend->inputs) {
                names.emplace_back(input.name);
            }
            RAWFRAME_TRY(phaseSyncInForm(kBlend->phaseSync, names));
        } else if (const auto* kMachine = std::get_if<StateMachineNode>(&node.node)) {
            RAWFRAME_TRY(stateMachineInForm(graph, *kMachine, limits));
        } else if (const auto* kMask = std::get_if<MaskNode>(&node.node)) {
            if (kMask->mask == base::Bits128{}) {
                return graphInvalid("a mask node names its mask");
            }
        } else if (const auto* kAdditive = std::get_if<AdditiveNode>(&node.node)) {
            if (kAdditive->layers.empty() || kAdditive->layers.size() >= limits.maximumInputs) {
                return kAdditive->layers.empty() ? graphInvalid("an additive node has a layer")
                                                 : graphOverLimit("an additive node has more inputs than its limit");
            }
            for (std::size_t layer = 0; layer < kAdditive->layers.size(); ++layer) {
                const BlendInput& each = kAdditive->layers[layer];
                if (!machineName(each.name) || each.name == "base" ||
                    (layer > 0 && !(kAdditive->layers[layer - 1].name < each.name)) ||
                    !scalarInForm(graph, each.weight, false)) {
                    return graphInvalid("an additive node's layers are machine names other than base, in order, "
                                        "weighed by a number of nought or more or by a float parameter");
                }
            }
        } else if (const auto* kOneShot = std::get_if<OneShotNode>(&node.node)) {
            RAWFRAME_TRY(oneShotInForm(graph, *kOneShot, limits));
        } else if (const auto* kLine = std::get_if<BlendSpace1DNode>(&node.node)) {
            RAWFRAME_TRY(blendSpaceInForm(graph, *kLine, limits));
        } else if (const auto* kPlane = std::get_if<BlendSpace2DNode>(&node.node)) {
            RAWFRAME_TRY(blendSpaceInForm(graph, *kPlane, limits));
        } else if (const auto* kQuarantined = std::get_if<QuarantinedNode>(&node.node)) {
            const auto kRecord = document::parse(kQuarantined->record);
            const Value* type = kRecord.has_value() ? kRecord->find("type") : nullptr;
            if (type == nullptr || type->text() == nullptr || *type->text() != kQuarantined->type ||
                !typeIdInForm(kQuarantined->type) || std::ranges::contains(kKnownTypes, kQuarantined->type)) {
                return graphInvalid("a quarantined node is a record of a type this engine does not know");
            }
        } else {
            ++outputs;
        }
        for (const Connection* kFrom : connectionsOf(node)) {
            if (!connectionInForm(graph, *kFrom)) {
                return graphInvalid("a connection names a node of the graph and an output it has");
            }
        }
        return {};
    };
    for (std::size_t at = 0; at < graph.nodes.size(); ++at) {
        const GraphNode& node = graph.nodes[at];
        if (node.id == 0 || (at > 0 && !(graph.nodes[at - 1].id < node.id))) {
            return atNode(graphInvalid("a graph's nodes have an id each, once, in order").error(), node.id);
        }
        if (auto valid = kInForm(node); !valid.has_value()) {
            return atNode(std::move(valid).error(), node.id);
        }
    }
    if (outputs != 1) {
        return graphInvalid("a graph has one output node");
    }
    // How many inputs each node feeds, asked only where a shot may feed but one.
    std::map<std::uint64_t, std::size_t> fed;
    std::vector<std::uint64_t> shots;
    for (const GraphNode& node : graph.nodes) {
        for (const Connection* kFrom : connectionsOf(node)) {
            ++fed[kFrom->node];
        }
        if (const auto* kOneShot = std::get_if<OneShotNode>(&node.node)) {
            for (const State& shot : kOneShot->shots) {
                shots.push_back(shot.from.node);
            }
        }
    }
    const auto kShared = std::ranges::find_if(shots, [&fed](std::uint64_t shot) {
        return fed[shot] != 1;
    });
    if (kShared != shots.end()) {
        return atNode(graphInvalid("a shot's clip node feeds nothing else").error(), *kShared);
    }
    // Connections to nodes there, no cycle, and drawings of its nodes in
    // order: the grammar's rules.
    RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, documentOf(graph));
    if (auto valid = graph::validate(kDocument, limitsOf(limits)); !valid.has_value()) {
        return asAnimation(std::move(valid).error());
    }
    return modifiersInForm(graph, limits);
}

result::Result<std::string> writeGraph(const Graph& graph, const GraphLimits& limits) {
    RAWFRAME_TRY(validate(graph, limits));
    RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, documentOf(graph));
    auto written = graph::writeDocument(kDocument, limitsOf(limits));
    if (!written.has_value()) {
        return asAnimation(std::move(written).error());
    }
    return std::move(*written);
}

result::Result<Graph> readGraph(std::string_view text, const GraphLimits& limits) {
    constexpr std::array<std::string_view, 1> kSections = {"modifiers"};
    auto read = graph::readDocument(text, "animation.graph", kSections, limitsOf(limits));
    if (!read.has_value()) {
        return asAnimation(std::move(read).error());
    }
    const graph::Document& kDocument = *read;
    if (!hasMembers(kDocument.interface, {"parameters"}) ||
        kDocument.interface.find("parameters")->kind() != Value::Kind::Object) {
        return graphInvalid("an animation graph's interface is its parameters");
    }
    const Value& parameters = *kDocument.interface.find("parameters");
    if (parameters.names().size() > limits.maximumParameters) {
        return graphOverLimit("a graph has more nodes or parameters than its limits");
    }
    Graph graph;
    for (std::size_t at = 0; at < parameters.names().size(); ++at) {
        RAWFRAME_TRY_ASSIGN(Parameter made, parameterOf(parameters.names()[at], parameters.items()[at]));
        graph.parameters.push_back(std::move(made));
    }
    for (const graph::Node& node : kDocument.nodes) {
        auto made = nodeOf(node.id, node.record);
        if (!made.has_value()) {
            return atNode(std::move(made).error(), node.id);
        }
        graph.nodes.push_back(std::move(*made));
    }
    for (const auto& [kName, kSection] : kDocument.sections) {
        RAWFRAME_TRY_ASSIGN(graph.modifiers, modifiersOf(kSection));
    }
    for (const auto& [kNode, kDrawing] : kDocument.presentation) {
        graph.presentation.emplace_back(kNode, document::writeCompact(kDrawing));
    }
    // What the writer makes of it is the text, byte for byte, or the text
    // was not in the one form.
    RAWFRAME_TRY_ASSIGN(const std::string kWritten, writeGraph(graph, limits));
    if (kWritten != text) {
        return graphInvalid("a graph is not in its canonical form");
    }
    return graph;
}

std::vector<base::Bits128> clipsOf(const Graph& graph) {
    std::vector<base::Bits128> clips;
    for (const GraphNode& node : graph.nodes) {
        if (const auto* kClip = std::get_if<ClipNode>(&node.node)) {
            clips.push_back(kClip->clip);
        }
    }
    std::ranges::sort(clips);
    const auto kRepeated = std::ranges::unique(clips);
    clips.erase(kRepeated.begin(), kRepeated.end());
    return clips;
}

std::vector<base::Bits128> masksOf(const Graph& graph) {
    std::vector<base::Bits128> masks;
    for (const GraphNode& node : graph.nodes) {
        if (const auto* kMask = std::get_if<MaskNode>(&node.node)) {
            masks.push_back(kMask->mask);
        } else if (const auto* kOneShot = std::get_if<OneShotNode>(&node.node);
                   kOneShot != nullptr && kOneShot->mask.has_value()) {
            masks.push_back(*kOneShot->mask);
        }
    }
    std::ranges::sort(masks);
    const auto kRepeated = std::ranges::unique(masks);
    masks.erase(kRepeated.begin(), kRepeated.end());
    return masks;
}

std::optional<base::Bits128> springsOf(const Graph& graph) {
    const auto* kStage = graph.modifiers.empty() ? nullptr : std::get_if<SpringStage>(&graph.modifiers.back().stage);
    return kStage != nullptr ? std::optional{kStage->springs} : std::nullopt;
}

std::optional<std::uint64_t> nodeNaming(const Graph& graph, base::Bits128 id) {
    const auto kFound = std::ranges::find_if(graph.nodes, [id](const GraphNode& node) {
        const auto* kClip = std::get_if<ClipNode>(&node.node);
        const auto* kMask = std::get_if<MaskNode>(&node.node);
        const auto* kOneShot = std::get_if<OneShotNode>(&node.node);
        return (kClip != nullptr && kClip->clip == id) || (kMask != nullptr && kMask->mask == id) ||
               (kOneShot != nullptr && kOneShot->mask == id);
    });
    return kFound == graph.nodes.end() ? std::nullopt : std::optional{kFound->id};
}

namespace {

/// The states or shots of `node` that `parameter` names one of; null for a node it
/// sends nothing.
const std::vector<State>* sentBy(const GraphNode& node, std::uint64_t parameter) {
    if (const auto* kMachine = std::get_if<StateMachineNode>(&node.node)) {
        return kMachine->target == parameter ? &kMachine->states : nullptr;
    }
    const auto* kOneShot = std::get_if<OneShotNode>(&node.node);
    const auto* kWhich = kOneShot != nullptr ? std::get_if<ParameterRef>(&kOneShot->which) : nullptr;
    return kWhich != nullptr && kWhich->parameter == parameter ? &kOneShot->shots : nullptr;
}

} // namespace

result::Result<CaseNumbers>
caseNumbers(const Graph& graph, std::uint64_t parameter, std::span<const std::string> cases) {
    CaseNumbers made;
    bool sends = false;
    for (const GraphNode& node : graph.nodes) {
        const std::vector<State>* const kStates = sentBy(node, parameter);
        if (kStates == nullptr) {
            continue;
        }
        const auto kRefuse = [&](std::string_view why, std::string_view name) {
            return atNode(graphInvalid(why).error().withContext("case", name), node.id);
        };
        std::vector<std::uint32_t> numbers;
        for (const std::string& name : cases) {
            const auto kFound = std::ranges::find(*kStates, name, &State::name);
            const bool kNone = kFound == kStates->end();
            if (kNone && !numbers.empty()) {
                std::string names;
                for (const State& state : *kStates) {
                    names += (names.empty() ? "" : ", ") + state.name;
                }
                return std::unexpected<result::Error>{
                    kRefuse("each case of an enum that sends a node, but the first, is the name of one of its states "
                            "or shots",
                            name)
                        .error()
                        .withContext("names", names)};
            }
            numbers.push_back(kNone ? 0 : static_cast<std::uint32_t>(kFound - kStates->begin()) + 1);
            if (sends && made.numbers[numbers.size() - 1] != numbers.back()) {
                return kRefuse("two nodes sent by one enum number its case differently", name);
            }
        }
        for (const State& state : *kStates) {
            if (!std::ranges::contains(cases, state.name)) {
                made.unsaid.emplace_back(node.id, state.name);
            }
        }
        made.numbers = std::move(numbers);
        sends = true;
    }
    if (!sends) {
        return graphInvalid("an enum says an int that is a machine's target or a one-shot's which");
    }
    return made;
}

result::Result<base::Sha256Digest> semanticHash(const Graph& graph) {
    RAWFRAME_TRY(validate(graph));
    if (std::ranges::any_of(graph.nodes, [](const GraphNode& node) {
            return std::holds_alternative<QuarantinedNode>(node.node);
        })) {
        return graphInvalid("a graph with a quarantined node has no semantic hash");
    }
    RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, documentOf(graph));
    const auto kOutput = std::ranges::find_if(graph.nodes, [](const GraphNode& node) {
        return std::holds_alternative<OutputNode>(node.node);
    });
    auto hashed = graph::semanticHash(kDocument.nodes,
                                      {.kind = kDocument.kind,
                                       .interface = kDocument.interface,
                                       .outputs = {{"pose", kOutput->id}},
                                       .sections = kDocument.sections});
    if (!hashed.has_value()) {
        return asAnimation(std::move(hashed).error());
    }
    return *hashed;
}

} // namespace rawframe::animation
