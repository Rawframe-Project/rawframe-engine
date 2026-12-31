#pragma once

// What the graph document's node types share: its errors, parameters by
// identity, and connections as the document holds them.

#include "rawframe/animation/graph.h"
#include "rawframe/document/json.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::animation {

/// An int parameter's range: whole numbers a double holds exactly and
/// Kest's int reaches.
inline constexpr double kIntLimit = 2147483648.0;

[[nodiscard]] std::unexpected<result::Error> graphInvalid(std::string_view why);
[[nodiscard]] std::unexpected<result::Error> graphOverLimit(std::string_view why);

/// Whether `id` is an `int` parameter that may name one of several from 1 on, or
/// none by a 0.
[[nodiscard]] bool namesOneOrNone(const Graph& graph, std::uint64_t id);

/// The graph's parameter of that identity, if it has one.
[[nodiscard]] const Parameter* parameterOf(const Graph& graph, std::uint64_t id);

/// 16 lowercase hex digits.
[[nodiscard]] document::Value hexValue(std::uint64_t id);

/// A number a node takes, in form: finite, and not below nought unless
/// `negative`, or a `float` parameter of the graph.
[[nodiscard]] bool scalarInForm(const Graph& graph, const Scalar& scalar, bool negative);
[[nodiscard]] document::Value scalarValue(const Scalar& scalar);
[[nodiscard]] std::optional<Scalar> scalarOf(const document::Value& value);

[[nodiscard]] document::Value connectionValue(const Connection& connection);
[[nodiscard]] std::optional<Connection> connectionOf(const document::Value& value);

/// A state machine node's params, and its inputs: one a state.
[[nodiscard]] document::Value stateMachineParams(const Graph& graph, const StateMachineNode& node);
[[nodiscard]] document::Value stateMachineInputs(const StateMachineNode& node);
[[nodiscard]] result::Result<StateMachineNode> stateMachineOf(const document::Value& params,
                                                              const document::Value& inputs);

/// Refuses (`GraphInvalid`, `OverLimit`) a state machine out of its rules.
[[nodiscard]] result::Status
stateMachineInForm(const Graph& graph, const StateMachineNode& node, const GraphLimits& limits);

/// A refusal of one node of a graph, told which.
[[nodiscard]] std::unexpected<result::Error> atNode(result::Error error, std::uint64_t node);

/// A node's phase sync as its params hold it: `phaseSync`, and `leader`
/// for a declared one; nothing for none.
void addPhaseSync(const std::optional<PhaseSync>& sync, document::Value& params);
/// The phase sync `params` declare, and how many params that took;
/// refuses (`GraphInvalid`) one out of its form.
[[nodiscard]] result::Result<std::pair<std::optional<PhaseSync>, std::size_t>>
phaseSyncOf(const document::Value& params);
/// Refuses (`GraphInvalid`) a declared leader that is none of `inputs`.
[[nodiscard]] result::Status phaseSyncInForm(const std::optional<PhaseSync>& sync,
                                             std::span<const std::string_view> inputs);

/// A graph's modifier stages as its document holds them, and read back;
/// refuses (`GraphInvalid`) a stage out of its form or of a type this
/// engine does not know.
[[nodiscard]] document::Value modifiersValue(std::span<const Modifier> modifiers);
[[nodiscard]] result::Result<std::vector<Modifier>> modifiersOf(const document::Value& value);
/// Refuses (`GraphInvalid`, `OverLimit`) stages out of their rules.
[[nodiscard]] result::Status modifiersInForm(const Graph& graph, const GraphLimits& limits);

/// A one-shot node's params, and its inputs: its base and its shots.
[[nodiscard]] document::Value oneShotParams(const OneShotNode& node);
[[nodiscard]] document::Value oneShotInputs(const OneShotNode& node);
[[nodiscard]] result::Result<OneShotNode> oneShotOf(const document::Value& params, const document::Value& inputs);
/// Refuses (`GraphInvalid`, `OverLimit`) a one-shot node out of its rules.
[[nodiscard]] result::Status oneShotInForm(const Graph& graph, const OneShotNode& node, const GraphLimits& limits);

/// A blend space node's params, and its inputs: one a point.
[[nodiscard]] document::Value blendSpaceParams(const BlendSpace1DNode& node);
[[nodiscard]] document::Value blendSpaceParams(const BlendSpace2DNode& node);
[[nodiscard]] document::Value blendSpaceInputs(std::span<const BlendSpacePoint> points);
[[nodiscard]] result::Result<BlendSpace1DNode> blendSpace1DOf(const document::Value& params,
                                                              const document::Value& inputs);
[[nodiscard]] result::Result<BlendSpace2DNode> blendSpace2DOf(const document::Value& params,
                                                              const document::Value& inputs);

/// Refuses (`GraphInvalid`, `OverLimit`) a blend space out of its rules.
[[nodiscard]] result::Status
blendSpaceInForm(const Graph& graph, const BlendSpace1DNode& node, const GraphLimits& limits);
[[nodiscard]] result::Status
blendSpaceInForm(const Graph& graph, const BlendSpace2DNode& node, const GraphLimits& limits);

} // namespace rawframe::animation
