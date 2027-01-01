#pragma once

// Animation graphs (`animation.graph`, on the graph
// document grammar): the one animation authority, a DAG of nodes driven by
// typed parameters, in one canonical form (arrays of numbers shown here on
// one line, where the form has one a line):
//
//   {
//     "formatVersion": 1,
//     "kind": "animation.graph",
//     "interface": {
//       "parameters": {
//         "speed": {
//           "parameter": "5f3a0c2d9e81b746",
//           "type": "float",
//           "default": 0,
//           "minimum": 0,
//           "maximum": 8,
//           "replication": "server_authoritative"
//         }
//       }
//     },
//     "graph": {
//       "1f00000000000001": {
//         "type": "rawframe/clip@1",
//         "params": {
//           "clip": "52771075251e7361deaecf4939c72e56",
//           "speed": {
//             "parameter": "5f3a0c2d9e81b746"
//           }
//         },
//         "inputs": {}
//       },
//       "2f00000000000002": {
//         "type": "rawframe/output@1",
//         "params": {},
//         "inputs": {
//           "pose": {
//             "node": "1f00000000000001",
//             "output": "pose"
//           }
//         }
//       }
//     }
//   }
//
// Parameters are the graph's interface: each by its machine name, with a
// durable identity that replication and saves keep through a rename, a
// type (`bool`, `int`, `float`, or `vec2`), a default, for `int` and
// `float` an optional minimum and maximum, and a replication class
// (`server_authoritative`, `client_predicted`, or `local`). A node is keyed
// by 16 random lowercase hex digits, never renumbered; its inputs connect
// by name to another node's `pose`. Parameters, nodes, inputs, and weights
// are in name order. A number a node takes is a literal or
// `{"parameter": id}` of a `float` parameter; a param at its default is
// left out. The generation-1 node types:
//
//   `rawframe/clip@1`    plays `clip` (a resource identity) at `speed`
//                        (default 1), looping as the clip says or as
//                        `loop` overrides it (`clamp` or `loop`)
//   `rawframe/blend@1`   blends its inputs, each by its entry in
//                        `weights` (default 1), normalized
//   `rawframe/mask@1`    its input `inside` on the bones `mask` (a mask's
//                        resource identity) weighs, blended by that weight
//                        with its input `outside` on every other
//   `rawframe/blend_space_1d@1`
//                        its inputs placed on a line by `points`, a number
//                        each, blended by where `position` (default 0) is
//                        among them: the two either side of it by nearness,
//                        or the end one past the ends
//   `rawframe/blend_space_2d@1`
//                        its inputs placed on a plane by `points`, `[x, y]`
//                        each, and `triangles` over them, three names each;
//                        blended by `position` (a `[x, y]`, or a `vec2`
//                        parameter; default `[0, 0]`) within the first
//                        triangle holding it, or at the nearest point of
//                        the nearest triangle when none does
//                        Either follows its parameter as on a spring without
//                        overshoot: nine tenths of the way to another place
//                        in `ease` seconds (default 0.2, 0 for at once), and
//                        half of them behind one that moves evenly; the first
//                        is where it begins
//   `rawframe/additive@1`
//                        its input `base`, with each other input, a layer
//                        of differences (an additive clip, or nodes of
//                        them), added on in name order by its entry in
//                        `weights` (default 1), not normalized
//   `rawframe/one_shot@1`
//                        its input `base`, over which one of its other inputs,
//                        the shots, plays once each time `trigger` goes up, an
//                        `int` parameter. A shot is a clip node that feeds
//                        nothing else and does not loop
//
// A one-shot node plays the shot whose number `which` is (1; a whole number, or an
// `int` parameter), counted from 1 among its shots in name order, from its start;
// pulled with a `which` that is no shot's, as 0 is, it stops what plays. It shows on the bones that
// `mask` weighs, or on all without one, and fades in over `fadeIn` seconds (0)
// and out over `fadeOut` (0), by `curve` as a transition does, so that it is out
// when its clip ends. Additive clips are added onto the base. A shot pulled while
// one plays fades over from the pose that one stood at. The first value of its
// trigger that an instance sees plays nothing, nor does a lower one. A shot's
// events count as its node does, however far it is faded, and no more once it is
// told to stop. What stands beneath a shot goes on as though there were none: a
// state machine's phases, finishes, and events pass over shots, and it hears its
// own clips, though the game is told no event of a clip that a shot hides whole.
//
// A blend or a blend space may declare `phaseSync`: its inputs that
// are clip nodes play at one phase, a leader's, `weight_leader` taking the
// one weighed most (the first of equals) and `declared_leader` the input
// its `leader` names, which must be a clip node. A follower stands between
// the sync markers that all of them share by the same share of the way as the
// leader does, and where none has markers by the share of its length; it fires
// the events it crosses, and a clip following two nodes follows the first in
// evaluation order. A clip without a marker beside ones that have them, such as
// one that stands, is no gait and plays by itself. Clips that play once are in phase
// too, from their beginning to their end, but not with one that goes round. Under `weight_leader` they go
// round as fast as they would alone, by their weights: the root goes exactly the
// weighed sum of their speeds where each of them goes somewhere, and where one
// does not, by their speeds over their lengths. Under `declared_leader` they go as
// fast as the leader.
//   `rawframe/state_machine@1`
//                        one of its inputs, each a state, at a time,
//                        starting at `entry` and moving by `transitions`
//   `rawframe/output@1`  the graph's pose, from its input `pose`; one
//
// A state machine's transitions are in order of their source, those from
// any state (`from` left out) first, then of priority, highest first, and
// a state's own and those from any state never share a priority, so one
// always wins. Each is `from`, `to` (another state), `priority` (0),
// `duration` in seconds (0), `curve` (`linear`, or `cubic_in_out`),
// `interruption` (`none`, `by_higher_priority`, or `by_any`), `cooldown`
// in seconds (0), `resetPhase` (false), and its `conditions`, all of which
// must hold: `{"parameter": id, "comparison": c, "value": v}` with c one of
// `equal`, `not_equal`, `less`, `less_or_equal`, `greater`, and
// `greater_or_equal`; `{"phase": p}`, the source state's phase reached;
// `{"finished": true}`, its clip played out; or `{"event": id}`, fired in
// it. Members at the defaults in parentheses are left out.
//
// A state machine may name an `int` parameter as its `target`: the state to be
// in, by its number, counted from 1 among the states in name order. While it names
// another state than the machine is in, the machine goes there by the fewest
// transitions, the first in order among equals, for which the target stands in
// place of their parameter and event conditions; phases, finishes, cooldowns, and
// interruption hold as ever. It stays there until the target is another, or names
// no state, as 0 does, when it moves by its conditions, as it does where no way
// leads to the target. An instance starts in the target where a way leads there
// from the entry.
//
// The parameter a `target` or a `which` names may say 0: its minimum, if any, is
// not above it.
//
// A 2D blend space's triangles each name three of its points in name order,
// are in order, and have area; no two overlap, and every point is in one.
//
// A graph may declare `modifiers`: the procedural stages,
// which are not nodes but run in their written order on the pose the graph
// made, each `{"type": t, "params": {...}}`:
//
//   `rawframe/two_bone_ik@1`
//                        turns `tip`'s grandparent and bends its parent so
//                        `tip` reaches `goal`, bending toward `pole` or,
//                        without one, the way the chain already bends
//   `rawframe/look_at@1` turns `bone` so its own `axis` (default
//                        `[0, 0, 1]`) points at `goal`
//
// Bones are targets (32 hex digits). A goal or a pole is three numbers in
// the entity's own frame, each a literal or a `float` parameter, which is
// how World data reaches a stage. Each also takes a `weight` (default 1),
// how much of its turn it makes, and a `relevance` (`presentation`, the
// default, or `simulation`, which a dedicated server runs too). A type
// this engine does not know is refused.
//
// A node of any other type is quarantined: kept byte for byte and written
// back, while a graph holding one cannot be hashed or played. An optional
// `presentation` object holds what editors draw, keyed by node, and never
// means anything.

#include "rawframe/animation/clip.h"
#include "rawframe/base/bits128.h"
#include "rawframe/base/sha256.h"
#include "rawframe/document/json.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace rawframe::animation {

enum class ParameterType : std::uint8_t {
    Bool,
    Int,
    Float,
    Vec2,
};

enum class Replication : std::uint8_t {
    ServerAuthoritative,
    ClientPredicted,
    Local,
};

/// A value of any parameter type: a `vec2` uses both numbers, the others
/// the first (a `bool` as 0 or 1).
using ParameterValue = std::array<double, 2>;

struct Parameter {
    std::string name;
    std::uint64_t id = 0;
    ParameterType type = ParameterType::Float;
    ParameterValue initial{};
    std::optional<double> minimum;
    std::optional<double> maximum;
    Replication replication = Replication::ServerAuthoritative;

    friend bool operator==(const Parameter&, const Parameter&) = default;
};

/// A parameter, by its identity: a `float` one where a node takes a number,
/// a `vec2` one where it takes a point.
struct ParameterRef {
    std::uint64_t parameter = 0;

    friend bool operator==(const ParameterRef&, const ParameterRef&) = default;
};

/// A number a node takes: a literal, or a parameter's value.
using Scalar = std::variant<double, ParameterRef>;

/// A point a node takes: a literal, or a `vec2` parameter's value.
using Point = std::variant<std::array<double, 2>, ParameterRef>;

struct Connection {
    std::uint64_t node = 0;
    std::string output = "pose";

    friend bool operator==(const Connection&, const Connection&) = default;
};

struct ClipNode {
    base::Bits128 clip;
    Scalar speed = 1.0;
    std::optional<Loop> loop;

    friend bool operator==(const ClipNode&, const ClipNode&) = default;
};

enum class PhaseLeader : std::uint8_t {
    Weight,
    Declared,
};

/// The declared phase synchronization.
struct PhaseSync {
    PhaseLeader leader = PhaseLeader::Weight;
    /// A declared leader's input, by name; empty for a weighed one.
    std::string input;

    friend bool operator==(const PhaseSync&, const PhaseSync&) = default;
};

struct BlendInput {
    std::string name;
    Connection from;
    Scalar weight = 1.0;

    friend bool operator==(const BlendInput&, const BlendInput&) = default;
};

struct BlendNode {
    std::vector<BlendInput> inputs;
    std::optional<PhaseSync> phaseSync;

    friend bool operator==(const BlendNode&, const BlendNode&) = default;
};

/// The mask node: `inside` where the mask weighs a bone, `outside`
/// elsewhere, blended by the bone's weight.
struct MaskNode {
    base::Bits128 mask;
    Connection inside;
    Connection outside;

    friend bool operator==(const MaskNode&, const MaskNode&) = default;
};

/// The `additive`: layers of differences added onto a base pose.
struct AdditiveNode {
    Connection base;
    /// In name order, none named `base`; each weighed as a blend's input is.
    std::vector<BlendInput> layers;

    friend bool operator==(const AdditiveNode&, const AdditiveNode&) = default;
};

/// A blend space's input, placed at `at` (a line's uses the first number).
struct BlendSpacePoint {
    std::string name;
    Connection from;
    std::array<double, 2> at{};

    friend bool operator==(const BlendSpacePoint&, const BlendSpacePoint&) = default;
};

/// How long a blend space takes for nine tenths of the way to another position unless
/// it says, in seconds: a game that sets its pace at once has a figure that does not jump.
inline constexpr double kEase = 0.2;

/// The `blend_space_1d`: inputs on a line, weighed by `position`.
struct BlendSpace1DNode {
    Scalar position = 0.0;
    double ease = kEase;
    /// In name order.
    std::vector<BlendSpacePoint> points;
    std::optional<PhaseSync> phaseSync;

    friend bool operator==(const BlendSpace1DNode&, const BlendSpace1DNode&) = default;
};

/// The `blend_space_2d`: inputs on a plane with a declared
/// triangulation, weighed by `position`.
struct BlendSpace2DNode {
    Point position = std::array<double, 2>{};
    double ease = kEase;
    /// In name order.
    std::vector<BlendSpacePoint> points;
    /// Each three points by name, in name order; the triangles in order.
    std::vector<std::array<std::string, 3>> triangles;
    std::optional<PhaseSync> phaseSync;

    friend bool operator==(const BlendSpace2DNode&, const BlendSpace2DNode&) = default;
};

struct OutputNode {
    Connection pose;

    friend bool operator==(const OutputNode&, const OutputNode&) = default;
};

enum class Comparison : std::uint8_t {
    Equal,
    NotEqual,
    Less,
    LessOrEqual,
    Greater,
    GreaterOrEqual,
};

/// A parameter compared with a value of its type; a `vec2` compares with
/// nothing, a `bool` only equal or not.
struct ParameterCondition {
    std::uint64_t parameter = 0;
    Comparison comparison = Comparison::Equal;
    double value = 0.0;

    friend bool operator==(const ParameterCondition&, const ParameterCondition&) = default;
};

/// The source state's phase has reached this, in [0, 1].
struct PhaseCondition {
    double phase = 0.0;

    friend bool operator==(const PhaseCondition&, const PhaseCondition&) = default;
};

/// The source state's clip has played to its end without looping.
struct FinishedCondition {
    friend bool operator==(const FinishedCondition&, const FinishedCondition&) = default;
};

/// An event of this identity fired in the source state this advance.
struct EventCondition {
    std::uint64_t event = 0;

    friend bool operator==(const EventCondition&, const EventCondition&) = default;
};

using Condition = std::variant<ParameterCondition, PhaseCondition, FinishedCondition, EventCondition>;

enum class BlendCurve : std::uint8_t {
    Linear,
    CubicInOut,
};

/// Whether a transition under way may be replaced by another, which goes on from the
/// states it has blended so far, each by its share.
enum class Interruption : std::uint8_t {
    None,
    ByHigherPriority,
    ByAny,
};

struct Transition {
    /// None for a transition from any state.
    std::optional<std::string> from;
    std::string to;
    std::int32_t priority = 0;
    double duration = 0.0;
    BlendCurve curve = BlendCurve::Linear;
    Interruption interruption = Interruption::None;
    /// Seconds `to` must have been left before it is entered again.
    double cooldown = 0.0;
    /// Entering `to` starts its clips from their beginning.
    bool resetPhase = false;
    /// All of them, or none for always.
    std::vector<Condition> conditions;

    friend bool operator==(const Transition&, const Transition&) = default;
};

struct State {
    std::string name;
    Connection from;

    friend bool operator==(const State&, const State&) = default;
};

struct StateMachineNode {
    std::vector<State> states;
    std::string entry;
    /// The `int` parameter that names the state to be in, by its number from 1; none
    /// for a machine that moves by its conditions alone.
    std::optional<std::uint64_t> target;
    std::vector<Transition> transitions;

    friend bool operator==(const StateMachineNode&, const StateMachineNode&) = default;
};

/// The `one_shot`: a clip played once over its base each time its trigger goes
/// up.
struct OneShotNode {
    Connection base;
    /// In name order, none named `base`; each a clip node of its own.
    std::vector<State> shots;
    /// An `int` parameter.
    std::uint64_t trigger = 0;
    /// A shot's number from 1, or an `int` parameter that names it.
    std::variant<std::int64_t, ParameterRef> which = std::int64_t{1};
    /// Where a shot shows; none for everywhere.
    std::optional<base::Bits128> mask;
    double fadeIn = 0.0;
    double fadeOut = 0.0;
    BlendCurve curve = BlendCurve::Linear;

    friend bool operator==(const OneShotNode&, const OneShotNode&) = default;
};

/// A node of a type this engine does not know, as it was read.
struct QuarantinedNode {
    std::string type;
    std::string record;

    friend bool operator==(const QuarantinedNode&, const QuarantinedNode&) = default;
};

struct GraphNode {
    std::uint64_t id = 0;
    std::variant<ClipNode,
                 BlendNode,
                 StateMachineNode,
                 OutputNode,
                 MaskNode,
                 BlendSpace1DNode,
                 BlendSpace2DNode,
                 AdditiveNode,
                 OneShotNode,
                 QuarantinedNode>
        node;

    friend bool operator==(const GraphNode&, const GraphNode&) = default;
};

/// Three numbers a stage takes: a place in the entity's own frame.
using Triple = std::array<Scalar, 3>;

/// Two-bone IK: `tip`'s grandparent turned and its parent bent so `tip`
/// reaches `goal`, or as near as the chain's length allows.
struct TwoBoneIk {
    base::Bits128 tip;
    Triple goal{0.0, 0.0, 0.0};
    /// Where the chain bends toward; none keeps the plane it bends in.
    std::optional<Triple> pole;

    friend bool operator==(const TwoBoneIk&, const TwoBoneIk&) = default;
};

/// Look-at: `bone` turned so its own `axis` points at `goal`.
struct LookAt {
    base::Bits128 bone;
    Triple goal{0.0, 0.0, 0.0};
    std::array<double, 3> axis{0.0, 0.0, 1.0};

    friend bool operator==(const LookAt&, const LookAt&) = default;
};

/// Springs: the chains of a springs document (`springs.h`) hung on the pose, by its
/// resource identity. A graph has one at most, after every other stage, and it is of
/// `Presentation`: it lags behind what was drawn before, which no World knows.
struct SpringStage {
    base::Bits128 springs;

    friend bool operator==(const SpringStage&, const SpringStage&) = default;
};

/// The modifier stage: run on the graph's pose, by its weight
/// (from nought, none of its turn, to one, all of it), where its relevance
/// says.
struct Modifier {
    std::variant<TwoBoneIk, LookAt, SpringStage> stage;
    Scalar weight = 1.0;
    Relevance relevance = Relevance::Presentation;

    friend bool operator==(const Modifier&, const Modifier&) = default;
};

struct Graph {
    std::vector<Parameter> parameters;
    std::vector<GraphNode> nodes;
    /// In the order they run.
    std::vector<Modifier> modifiers;
    /// Each node's drawing, as its compact text; never meaning.
    std::vector<std::pair<std::uint64_t, std::string>> presentation;

    friend bool operator==(const Graph&, const Graph&) = default;
};

/// The and the named limit points for graphs; past one is
/// `OverLimit`.
struct GraphLimits {
    std::size_t maximumNodes = 1024;
    /// A blend's inputs, a blend space's points, and a state machine's
    /// states.
    std::size_t maximumInputs = 64;
    /// A 2D blend space's triangles.
    std::size_t maximumTriangles = 128;
    std::size_t maximumParameters = 256;
    std::size_t maximumTransitions = 256;
    std::size_t maximumConditions = 16;
    std::size_t maximumModifiers = 16;
};

/// Refuses (`GraphInvalid`) a graph out of its rules: an id twice, a
/// connection to no node or into a cycle, a reference to no `float`
/// parameter, other than one output.
[[nodiscard]] result::Status validate(const Graph& graph, const GraphLimits& limits = {});

[[nodiscard]] result::Result<std::string> writeGraph(const Graph& graph, const GraphLimits& limits = {});

/// Reads the canonical form only, as hostile input.
[[nodiscard]] result::Result<Graph> readGraph(std::string_view text, const GraphLimits& limits = {});

/// Every clip the graph's clip nodes name, each once, in identity order:
/// the clips it must be compiled with.
[[nodiscard]] std::vector<base::Bits128> clipsOf(const Graph& graph);

/// Every mask the graph's mask and one-shot nodes name, each once, in identity order.
[[nodiscard]] std::vector<base::Bits128> masksOf(const Graph& graph);

/// The springs the graph's last stage hangs on it; none without that stage.
[[nodiscard]] std::optional<base::Bits128> springsOf(const Graph& graph);

/// The first node that names the clip or the mask `id`; none where no node does.
[[nodiscard]] std::optional<std::uint64_t> nodeNaming(const Graph& graph, base::Bits128 id);

/// What an enum's cases say where its field sends a graph.
struct CaseNumbers {
    /// The number each case stands for: its state's or its shot's, or 0 for none.
    std::vector<std::uint32_t> numbers;
    /// The states and shots no case names, each by its node and its name.
    std::vector<std::pair<std::uint64_t, std::string>> unsaid;
};

/// What an enum of `cases` says to the `int` `parameter`, which names a machine's state
/// (`target`) or a one-shot's shot (`which`): that of the case's name. The first case may
/// name none, and is 0. Refused: another case that names none, told of the `case`, the
/// `node` and the `names` it has; a case that two nodes number differently; and a
/// parameter that names neither a state nor a shot.
[[nodiscard]] result::Result<CaseNumbers>
caseNumbers(const Graph& graph, std::uint64_t parameter, std::span<const std::string> cases);

/// The states that a machine with a target can come to and never leave, each by
/// its machine's node and its name, in order: a figure in one goes to no target.
/// Right for one that is taken away there, as the dead are, and else a mistake.
[[nodiscard]] std::vector<std::pair<std::uint64_t, std::string>> deadEndsOf(const Graph& graph);

/// The semantic hash: a Merkle digest from the output down, blind
/// to node ids, node order, nodes the output does not reach, and
/// presentation. Refuses (`GraphInvalid`) a graph with a quarantined node.
[[nodiscard]] result::Result<base::Sha256Digest> semanticHash(const Graph& graph);

} // namespace rawframe::animation
