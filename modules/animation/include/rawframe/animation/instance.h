#pragma once

// Playing a graph: a graph compiled
// against one skeleton and its clips, shared by every entity that plays
// it, and each entity's own instance of it, advanced then posed.
//
// `advance` is the parameter and state phase: it moves every clip node's
// playhead, weighs each node by how much it reaches the output, and
// reports the events crossed by nodes weighed past the threshold, in the
// graph's own order. `evaluatePose` is the pose phase: it reads the
// instance and writes the pose, so instances pose in parallel. Both are
// deterministic: the same graph, parameters, and deltas give the same
// events and the same pose bits.
//
// Root motion: when the skeleton declares a source, each
// advance also says how its clips moved the character, blended as their
// poses are, and `removeRootMotion` takes that motion out of the pose, so
// the World moves the entity by the one and draws the other where it is.

#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/sample.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/springs.h"
#include "rawframe/base/bits128.h"
#include "rawframe/base/sha256.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace rawframe::animation {

/// A parameter's place in its compiled graph.
struct ParameterIndex {
    std::uint32_t value = 0;

    friend constexpr auto operator<=>(const ParameterIndex&, const ParameterIndex&) noexcept = default;
};

/// A clip a graph may play, by its resource identity.
struct NamedClip {
    base::Bits128 id;
    std::shared_ptr<const Clip> clip;
    /// The clip by its other loop, as `otherLoop` makes it, where it is shared
    /// among graphs; one a graph needs and is not given it makes for itself.
    std::shared_ptr<const Clip> other;
    /// The samples of a cooked clip, and those of it by its other loop, none where it
    /// cannot have that.
    std::shared_ptr<const ClipSamples> samples;
    std::shared_ptr<const ClipSamples> otherSamples;
    /// Where it was read from, for a refusal to say; empty where nobody knows.
    std::string path;
};

/// `clip` by its other loop. Refuses (`BindingInvalid`) one that could not have
/// had it: something of it is at its duration, or drifts.
[[nodiscard]] result::Result<std::shared_ptr<const Clip>> otherLoop(const Clip& clip);

/// A mask a graph may use, by its resource identity.
struct NamedMask {
    base::Bits128 id;
    std::shared_ptr<const Mask> mask;
};

/// Springs a graph may hang on its pose, by their resource identity.
struct NamedSprings {
    base::Bits128 id;
    std::shared_ptr<const Springs> springs;
};

/// The named limit points for evaluation.
struct EvaluationLimits {
    /// An event fires only from a node weighed past this.
    double eventWeightThreshold = 1e-5;
    /// Events reported by one advance, across the graph.
    std::size_t maximumEvents = 256;
    /// Transitions one state machine takes in one advance, instant ones
    /// chaining into the next.
    std::size_t maximumHops = 4;
    /// Transition requests one instance holds until its next advance.
    std::size_t maximumRequests = 8;
};

/// Clips bound to a skeleton, by its identity: each worked out once for all the
/// graphs that play it. It keeps the clips it holds.
using BoundClips = std::map<std::pair<base::Bits128, const Clip*>, BoundClip>;

class CompiledGraph {
public:
    /// Refuses (`GraphInvalid`) a graph that does not validate or holds a
    /// quarantined node, and (`BindingInvalid`) a clip node whose clip is
    /// not among `clips` or does not bind to the skeleton, a mask node
    /// whose mask is not among `masks` or is of another skeleton, or a
    /// stage naming a bone the skeleton lacks, or a two-bone tip without a
    /// parent and a grandparent, or springs not among `springs` or that do not
    /// fit the skeleton; and (`GraphInvalid`) a field its clips
    /// animate as both `float` and `discrete`. Given `bound`, takes the clips
    /// it holds from there, and leaves there those it binds.
    [[nodiscard]] static result::Result<std::shared_ptr<const CompiledGraph>>
    compile(const Graph& graph,
            const Skeleton& skeleton,
            base::Bits128 skeletonId,
            std::span<const NamedClip> clips,
            std::span<const NamedMask> masks = {},
            const EvaluationLimits& limits = {},
            BoundClips* bound = nullptr,
            std::span<const NamedSprings> springs = {});

    /// A parameter by its machine name, as a script names it.
    [[nodiscard]] std::optional<ParameterIndex> parameter(std::string_view name) const noexcept;
    /// A parameter by its identity, as replication and saves name it.
    [[nodiscard]] std::optional<ParameterIndex> parameter(std::uint64_t id) const noexcept;
    [[nodiscard]] const Parameter& declaration(ParameterIndex parameter) const noexcept {
        return parameters_[parameter.value];
    }
    [[nodiscard]] std::size_t parameterCount() const noexcept {
        return parameters_.size();
    }
    /// It stands.
    [[nodiscard]] const Pose& bindPose() const noexcept {
        return bind_;
    }
    /// Each bone's parent, in the skeleton's order; none for the root.
    [[nodiscard]] std::span<const std::optional<BoneIndex>> parents() const noexcept {
        return parents_;
    }
    /// Each bone's target identity, in the skeleton's order: what a skinned
    /// mesh's joints name.
    [[nodiscard]] std::span<const base::Bits128> bones() const noexcept {
        return bones_;
    }
    /// The skeleton's root motion source; none keeps the motion in the pose.
    [[nodiscard]] const std::optional<RootMotionSource>& rootMotion() const noexcept {
        return rootMotion_;
    }
    /// Whether `other` is this graph but for the clips its nodes play.
    [[nodiscard]] bool variesFrom(const CompiledGraph& other) const noexcept {
        return shape_ == other.shape_;
    }

    /// A transition's condition as it plays.
    struct Test {
        Condition condition;
        /// A parameter condition's parameter.
        ParameterIndex parameter;
    };

    /// A transition as it plays, between a machine's states by their place.
    struct Move {
        /// None from any state.
        std::optional<std::size_t> from;
        std::size_t to = 0;
        std::int32_t priority = 0;
        double duration = 0.0;
        BlendCurve curve = BlendCurve::Linear;
        Interruption interruption = Interruption::None;
        double cooldown = 0.0;
        bool resetPhase = false;
        std::vector<Test> tests;
    };

    /// What the steps of a graph share where it is the same for many: a node takes
    /// a few bytes of a document, and a clip's tracks or a skeleton's bones some
    /// thousands of numbers.
    template <typename Each> using Shared = std::shared_ptr<const std::vector<Each>>;

    /// A state machine as it plays: its states are the step's inputs.
    struct Machine {
        std::size_t entry = 0;
        std::vector<Move> moves;
        /// Each state's clip steps, in step order: what its phase, finish,
        /// and events are read from.
        std::vector<Shared<std::size_t>> clips;
        std::optional<ParameterIndex> target;
        /// For each state, by each target: the move that begins the shortest way
        /// there; none where none leads, and all of it only for a machine with one.
        std::vector<std::optional<std::size_t>> ways;
    };

    /// A one-shot node as it plays: the step's inputs are its base, then its
    /// shots.
    struct OneShot {
        ParameterIndex trigger;
        /// The shot's number: `whichParameter`'s value when it names one, else
        /// this literal.
        double which = 0.0;
        std::optional<ParameterIndex> whichParameter;
        double fadeIn = 0.0;
        double fadeOut = 0.0;
        BlendCurve curve = BlendCurve::Linear;
        /// Whether its shots are differences, added onto the base.
        bool added = false;
    };

    /// How a clip that is blended in phase goes round.
    struct Gait {
        /// When it passes each sync marker that its fellows have too, beginning with the
        /// same one; past its end where that one is not its first. Empty where none has
        /// markers: they go by the share of their length.
        std::vector<double> marks;
        /// Whether it plays once, as its fellows do: its beginning and its end are marks of
        /// it too, the first and the last, and no time lies beyond them.
        bool once = false;
        /// How many of its fellows' cycles it holds.
        std::size_t cycles = 1;
        /// How far its root goes in a cycle; nought where it stands.
        double stride = 0.0;
    };

    /// One node as it plays: a clip, a blend of earlier nodes, or a state
    /// machine over them.
    struct Step {
        /// The graph node it plays, by its id.
        std::uint64_t node = 0;
        /// A clip node's clip; none for a blend.
        std::optional<BoundClip> clip;
        Loop loop = Loop::Clamp;
        /// A clip's speed: `speedParameter`'s value when it names one, else
        /// this literal.
        double speed = 1.0;
        std::optional<ParameterIndex> speedParameter;
        /// A blend's inputs: earlier steps, and their weights, each a
        /// parameter's value when it names one.
        std::vector<std::size_t> inputs;
        std::vector<double> weights;
        std::vector<std::optional<ParameterIndex>> weightParameters;
        /// A state machine's own; none for a clip or a blend.
        std::optional<Machine> machine;
        /// A one-shot's own; none for any other step.
        std::optional<OneShot> oneShot;
        /// A shot's clip: the one-shot's step it plays for, and its place among
        /// that one's inputs.
        std::optional<std::pair<std::size_t, std::size_t>> shotOf;
        /// A mask's weight for each bone, its inputs inside then outside, or a
        /// one-shot's, where its shots show, and what is left of one, as the library
        /// has the bones; none for any other step.
        Shared<float> mask;
        Shared<float> unmasked;
        /// A blend space's place for each input (a line's uses the first
        /// number), empty for any other step; a plane's triangles, by
        /// their points' places; and its position, `positionParameter`'s
        /// value when it names one, else this literal.
        std::vector<std::array<double, 2>> points;
        std::vector<std::array<std::size_t, 3>> triangles;
        std::array<double, 2> position{};
        std::optional<ParameterIndex> positionParameter;
        /// Seconds for nine tenths of the way to another position.
        double ease = 0.0;
        /// Whether its pose is a difference (an additive clip, or nodes of
        /// them) rather than a pose; an additive step, whose first input is
        /// its base and the rest its layers.
        bool delta = false;
        bool additive = false;
        /// A blend's or blend space's phase sync, with a declared leader by
        /// its place among the inputs; a weighed one names none.
        bool phaseSync = false;
        std::optional<std::size_t> leader;
        /// A clip following a phase: the step whose sync it follows.
        std::optional<std::size_t> syncedBy;
        Gait gait;
        /// A clip's property tracks: each track's place in the clip, and
        /// its field's among the graph's properties; none for any other step.
        Shared<std::pair<std::size_t, std::size_t>> propertyTracks;
        /// A clip's root translation and rotation tracks, by their place
        /// in it, when the skeleton declares root motion.
        std::optional<std::size_t> rootTranslation;
        std::optional<std::size_t> rootRotation;
    };

    /// A modifier stage as it plays: its bones by their place, and each
    /// number a literal or a parameter's value.
    struct Stage {
        struct Number {
            double literal = 0.0;
            std::optional<ParameterIndex> parameter;
        };
        /// Two-bone IK's tip, parent, and grandparent, or the one bone a
        /// look-at turns.
        std::array<BoneIndex, 3> bones{};
        bool lookAt = false;
        std::array<Number, 3> goal{};
        std::optional<std::array<Number, 3>> pole;
        std::array<double, 3> axis{};
        Number weight;
        Relevance relevance = Relevance::Presentation;
    };

    [[nodiscard]] std::span<const Stage> stages() const noexcept {
        return stages_;
    }

    /// What its springs stage hangs on the pose, for who draws it: `modify` leaves it out.
    struct Hung {
        std::shared_ptr<const Springs> springs;
        Stage::Number weight;
    };

    /// None for a graph without the stage.
    [[nodiscard]] const std::optional<Hung>& hung() const noexcept {
        return hung_;
    }

    /// A field the graph's clips animate, and how.
    struct Property {
        PropertyBinding binding;
        Channel channel = Channel::Float;
    };

    /// Every field the graph's clips animate, in binding order, each once.
    [[nodiscard]] std::span<const Property> properties() const noexcept {
        return properties_;
    }

    /// The step playing the node of id `node`; none for a node the output
    /// does not reach, or no node.
    [[nodiscard]] std::optional<std::size_t> step(std::uint64_t node) const noexcept;

    /// Steps in evaluation order, inputs first; the last is the output's.
    [[nodiscard]] std::span<const Step> steps() const noexcept {
        return steps_;
    }
    [[nodiscard]] const EvaluationLimits& limits() const noexcept {
        return limits_;
    }

private:
    std::vector<Parameter> parameters_;
    std::vector<Step> steps_;
    std::vector<Stage> stages_;
    std::optional<Hung> hung_;
    std::vector<Property> properties_;
    Pose bind_;
    std::vector<std::optional<BoneIndex>> parents_;
    std::vector<base::Bits128> bones_;
    std::optional<RootMotionSource> rootMotion_;
    EvaluationLimits limits_;
    /// What the graph is but for which clips it plays, and its skeleton: the same for
    /// each variant of a graph.
    base::Sha256Digest shape_{};
};

/// What of an event is told: a moment, or one that lasts beginning or ending.
enum class EventEdge : std::uint8_t {
    Moment,
    Begin,
    End,
};

/// An event a node crossed while advancing, and how much the node counted.
///
/// One that lasts is in while its node counts and its playhead is in it. It is told
/// when that changes, by time, a blend, a restart, or a transition, so every begin
/// has its one end; one passed whole within an advance has both.
struct GraphEvent {
    std::uint64_t event = 0;
    EventEdge edge = EventEdge::Moment;
    Relevance relevance = Relevance::Presentation;
    bool reverse = false;
    double weight = 0.0;

    friend bool operator==(const GraphEvent&, const GraphEvent&) = default;
};

/// How a one-shot node stands: whether a shot plays, its place among the shots, how
/// far through its clip it is (0 to 1), and how much it counts where it shows.
struct ShotView {
    bool playing = false;
    /// Its number, from 1; 0 where none plays.
    std::size_t shot = 0;
    double progress = 0.0;
    double weight = 0.0;

    friend bool operator==(const ShotView&, const ShotView&) = default;
};

/// How far a blend is at the share `at` of its way.
[[nodiscard]] double eased(BlendCurve curve, double at) noexcept;

/// One entity's playing of a compiled graph: its parameters, each clip's
/// playhead, and each step's weight.
class GraphInstance {
public:
    explicit GraphInstance(std::shared_ptr<const CompiledGraph> graph);

    [[nodiscard]] const CompiledGraph& graph() const noexcept {
        return *graph_;
    }

    /// Sets a parameter, held within its bounds. Refuses (`GraphInvalid`)
    /// a value not of its type: a `bool` other than 0 or 1, an `int` not
    /// whole, or anything not finite.
    [[nodiscard]] result::Status set(ParameterIndex parameter, ParameterValue value);
    [[nodiscard]] ParameterValue get(ParameterIndex parameter) const noexcept {
        return values_[parameter.value];
    }

    /// Asks the graph's state machines for a transition on `event`:
    /// during the next advance an
    /// event condition on it holds in every state, as one on an event the
    /// state's clips cross does, and the request is gone after it, taken or
    /// not. False when the limit's worth were already held and the oldest
    /// was dropped for it.
    bool request(std::uint64_t event);

    /// Moves every playhead by `delta` seconds of the World's time and
    /// appends the events crossed. False when more were crossed than the
    /// limits report; a begin or an end among those left out is told by the
    /// next advance, if it still holds.
    bool advance(double delta, std::vector<GraphEvent>& events);

    /// Appends the end of each event that lasts and is in, which are in no
    /// longer: for an instance about to be dropped.
    void leave(std::vector<GraphEvent>& events);
    /// How much the node counts that is in the event `event` now, the most of
    /// several; none where none is.
    [[nodiscard]] std::optional<double> during(std::uint64_t event) const noexcept;

    /// A step's playhead and weight, as the last advance left them.
    [[nodiscard]] double playhead(std::size_t step) const noexcept {
        return playheads_[step];
    }
    /// A state machine step's state, and the transition under way into it,
    /// if one is: its place among the machine's moves and seconds elapsed.
    [[nodiscard]] std::size_t state(std::size_t step) const noexcept {
        return machines_[step].current;
    }
    [[nodiscard]] std::optional<std::pair<std::size_t, double>> transition(std::size_t step) const noexcept;
    /// None for a step that is no one-shot's.
    [[nodiscard]] std::optional<ShotView> shot(std::size_t step) const;
    /// Goes on in `graph`, one that is this one but for its clips: every state,
    /// transition, shot, and parameter as it is, and each clip as far through as it
    /// was. Appends the end of what lasted in a clip that is another now. False, and
    /// nothing done, for any other graph.
    [[nodiscard]] bool become(std::shared_ptr<const CompiledGraph> graph, std::vector<GraphEvent>& events);
    [[nodiscard]] double weight(std::size_t step) const noexcept {
        return weights_[step];
    }
    /// The per-tick root delta: how the last advance moved and
    /// turned the character, in its own frame as it was before; the
    /// identity when the skeleton declares no root motion.
    [[nodiscard]] const Transform& rootMotion() const noexcept {
        return rootMotion_;
    }

private:
    friend class PoseEvaluator;

    /// A state machine's state, the typed runtime state.
    struct MachineState {
        std::size_t current = 0;
        std::optional<std::size_t> move;
        /// What a transition under way leaves: each state's share as it began, more than
        /// one of them where it broke off another.
        std::vector<double> leaving;
        double elapsed = 0.0;
        /// Seconds since each state was last left.
        std::vector<double> sinceLeft;
        /// What was seen of each state as its clips began anew, and its part of
        /// `leaving`: none for one whose did not.
        struct Held {
            std::shared_ptr<const Pose> pose;
            double share = 0.0;
        };
        std::vector<Held> held;
        /// How much of what the transition leaves is still seen.
        double left = 0.0;
    };

    /// Keeps the poses of the states that are left and play a clip of `state` as they
    /// are seen, for the transition into it to fade from as its clips begin anew.
    void hold(std::size_t step, std::size_t state);

    /// Puts a clip step's playhead at `time`, to play from there: the one way a
    /// playhead is moved that is neither an advance nor its leader's.
    void restart(std::size_t clip, double time);
    /// A one-shot node's typed runtime state.
    struct ShotState {
        /// The trigger's last value; none before the first advance.
        std::optional<double> pulled;
        /// The shot that plays, by its place among the step's inputs, for how many
        /// seconds, and how many since it was told to stop.
        std::optional<std::size_t> playing;
        double elapsed = 0.0;
        std::optional<double> stopping;
        /// The clip step and the time in it that the shot fades over from, held
        /// still, and how much that counted.
        std::optional<std::pair<std::size_t, double>> over;
        double overWeight = 0.0;
    };

    /// How much a one-shot's shot counts over its base, and the pose it fades over
    /// from.
    struct Overlay {
        double shot = 0.0;
        double over = 0.0;
    };

    [[nodiscard]] Overlay overlayOf(std::size_t step) const;

    /// Where a blend space is, and how fast it goes.
    struct Place {
        std::array<double, 2> at{};
        std::array<double, 2> speed{};
    };

    /// Moves every blend space on toward the position the game says; `begins` puts
    /// it there.
    void ease(double seconds, bool begins);
    /// How many seconds the clip step `clip` has yet to play.
    [[nodiscard]] double shotLeft(std::size_t clip) const;
    void runShot(std::size_t step, double delta);

    /// How much a clip step counts for its events: a shot's as much as its node does,
    /// however far it is faded in, until it is told to stop.
    [[nodiscard]] double countOf(std::size_t clip) const noexcept;
    /// Says the events that step `at` crossed, and its lasting ones that it is in now
    /// or no longer, if it `counts`: once to the game, and once to the machines, each
    /// with what it was told last in `within`. `say` is false where it has no room.
    /// The step moved from `from`; one started again first ends what it was in.
    template <typename Say>
    void tell(std::size_t at,
              bool counts,
              double from,
              std::span<const EventCrossing> crossed,
              std::vector<std::uint8_t>& within,
              const Say& say);
    void weigh();
    /// Each synced step's leader, from the shares the advance began with.
    void lead();
    /// How fast the leader of the synced step at `group` plays, as fast as all it leads
    /// go by their weights.
    [[nodiscard]] double paceOf(std::size_t group) const noexcept;
    /// Each blend's and machine's root motion from its inputs', as the
    /// last weigh shares them.
    void blendRootMotion();
    void runMachine(std::size_t step, double delta, std::span<const std::pair<std::size_t, std::uint64_t>> heard);
    /// Makes room for the events of the clip step `at`, none of them told.
    void takeEvents(std::size_t at);
    /// Appends the end of each event that lasts and is in at the step `at`.
    void leave(std::size_t at, std::vector<GraphEvent>& events);
    /// The state the machine's target names, if any.
    [[nodiscard]] std::optional<std::size_t> targetOf(const CompiledGraph::Machine& machine) const;
    [[nodiscard]] bool holds(const CompiledGraph::Test& test,
                             const CompiledGraph::Machine& machine,
                             std::size_t state,
                             std::span<const std::pair<std::size_t, std::uint64_t>> heard) const;
    /// Whether `event` is heard in `state`: crossed by one of its clips, or
    /// requested.
    [[nodiscard]] bool heardIn(std::uint64_t event,
                               const CompiledGraph::Machine& machine,
                               std::size_t state,
                               std::span<const std::pair<std::size_t, std::uint64_t>> heard) const;
    [[nodiscard]] std::size_t leader(const CompiledGraph::Machine& machine, std::size_t state) const;

    std::shared_ptr<const CompiledGraph> graph_;
    std::vector<ParameterValue> values_;
    std::vector<double> playheads_;
    std::vector<double> weights_;
    /// How much each counts beneath the shots that cover it: what machines go by.
    std::vector<double> beneath_;
    /// Of each clip step with an event that lasts, which of its events it is in, as
    /// the game was told; and as the machines were, for a graph with any.
    std::vector<std::vector<std::uint8_t>> within_;
    std::vector<std::vector<std::uint8_t>> under_;
    /// Whether each clip step was started, or started again, since the last advance.
    std::vector<std::uint8_t> fresh_;
    /// Each blend's and machine's inputs' shares of it, as the last
    /// advance weighed them.
    std::vector<std::vector<double>> shares_;
    /// Each clip step's speed at the last advance.
    std::vector<double> speeds_;
    std::vector<MachineState> machines_;
    /// Whether it has advanced: before, each machine with a target is put in it.
    bool begun_ = false;
    std::vector<ShotState> shots_;
    /// Each blend space's place, by its step.
    std::vector<Place> places_;
    /// Transition requests for the next advance, oldest first.
    std::vector<std::uint64_t> requests_;
    /// Each synced step's leader in the current advance, and every
    /// playhead as the advance began.
    std::vector<std::size_t> leaders_;
    std::vector<double> paces_;
    std::vector<double> before_;
    /// Each step's root motion in the last advance, and the output's.
    std::vector<Transform> motions_;
    Transform rootMotion_;
};

/// The pose phase's working memory, one per thread that poses.
class PoseEvaluator {
public:
    /// Writes the instance's pose: the bind pose where nothing weighs, and
    /// before its first advance. Given `only` (a byte for each bone, as
    /// `boneSubset` makes it), bones whose byte is 0 keep their bind pose
    /// and cost next to nothing. `pose` does not stand after it.
    void evaluate(const GraphInstance& instance, Pose& pose, std::span<const std::uint8_t> only = {});

    /// Each of the graph's properties as the instance plays it, in
    /// `properties()` order: a `float` field weighed among the clips that
    /// animate it by how much each counts, a `discrete` one from the clip
    /// counting most (the first of equals); none where no clip counting
    /// anything animates it.
    void evaluateProperties(const GraphInstance& instance, std::vector<std::optional<double>>& values);

    /// The modifier stages on a local pose the instance evaluated,
    /// in their declared order: all of them, or with `simulationOnly` only
    /// those of `Simulation` relevance. Goals are in the entity's own frame.
    /// Says how many stages turned something. `local` may not stand after it.
    std::size_t modify(const GraphInstance& instance, Pose& local, bool simulationOnly = false);

private:
    friend class GraphInstance;

    /// Each step's pose, and where it is: a step that only hands on another's has no
    /// pose of its own.
    std::vector<Pose> poses_;
    std::vector<const Pose*> seen_;
    /// What a shot fades over from.
    Pose over_;
    /// The bones of a subset, in the library's order.
    std::vector<std::uint32_t> only_;
    std::vector<std::pair<double, double>> sums_;
};

/// Takes the root motion source's channels out of a local pose of the
/// graph's skeleton: its taken translation axes back to the bind's, and its
/// turn about the axis undone. Nothing without a source.
void removeRootMotion(const CompiledGraph& graph, Pose& local);

} // namespace rawframe::animation
