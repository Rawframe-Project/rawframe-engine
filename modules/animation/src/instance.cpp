#include "rawframe/animation/instance.h"

#include "blend_space.h"
#include "gaits.h"
#include "graph_parts.h"
#include "rawframe/animation/errors.h"
#include "rawframe/base/assert.h"
#include "root_motion.h"
#include "rotation.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

namespace rawframe::animation {

namespace {

std::unexpected<result::Error> invalid(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::GraphInvalid), why);
}

std::unexpected<result::Error> unbound(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::BindingInvalid), why);
}

const GraphNode& nodeOf(const Graph& graph, std::uint64_t id) {
    return *std::ranges::lower_bound(graph.nodes, id, {}, &GraphNode::id);
}

/// The nodes a node takes, in name order: a blend's inputs, a machine's
/// states.
std::vector<std::uint64_t> inputsOf(const GraphNode& node) {
    std::vector<std::uint64_t> made;
    if (const auto* kBlend = std::get_if<BlendNode>(&node.node)) {
        for (const BlendInput& input : kBlend->inputs) {
            made.push_back(input.from.node);
        }
    } else if (const auto* kMachine = std::get_if<StateMachineNode>(&node.node)) {
        for (const State& state : kMachine->states) {
            made.push_back(state.from.node);
        }
    } else if (const auto* kMask = std::get_if<MaskNode>(&node.node)) {
        made.push_back(kMask->inside.node);
        made.push_back(kMask->outside.node);
    } else if (const auto* kAdditive = std::get_if<AdditiveNode>(&node.node)) {
        made.push_back(kAdditive->base.node);
        for (const BlendInput& layer : kAdditive->layers) {
            made.push_back(layer.from.node);
        }
    } else if (const auto* kOneShot = std::get_if<OneShotNode>(&node.node)) {
        made.push_back(kOneShot->base.node);
        for (const State& shot : kOneShot->shots) {
            made.push_back(shot.from.node);
        }
    } else if (const auto* kLine = std::get_if<BlendSpace1DNode>(&node.node)) {
        for (const BlendSpacePoint& point : kLine->points) {
            made.push_back(point.from.node);
        }
    } else if (const auto* kPlane = std::get_if<BlendSpace2DNode>(&node.node)) {
        for (const BlendSpacePoint& point : kPlane->points) {
            made.push_back(point.from.node);
        }
    }
    return made;
}

/// Graph nodes in evaluation order from the output's input down: each
/// after its inputs, which are taken in name order, each once.
std::vector<const GraphNode*> evaluationOrder(const Graph& graph) {
    const auto kOutput = std::ranges::find_if(graph.nodes, [](const GraphNode& node) {
        return std::holds_alternative<OutputNode>(node.node);
    });
    std::vector<const GraphNode*> order;
    std::vector<std::uint64_t> seen;
    std::vector<std::pair<const GraphNode*, std::size_t>> path{
        {&nodeOf(graph, std::get<OutputNode>(kOutput->node).pose.node), 0}};
    while (!path.empty()) {
        auto& [node, next] = path.back();
        const std::vector<std::uint64_t> kInputs = inputsOf(*node);
        if (next < kInputs.size()) {
            const std::uint64_t kInput = kInputs[next++];
            if (!std::ranges::contains(seen, kInput)) {
                seen.push_back(kInput);
                path.emplace_back(&nodeOf(graph, kInput), 0);
            }
            continue;
        }
        if (!std::ranges::contains(order, node)) {
            order.push_back(node);
        }
        path.pop_back();
    }
    return order;
}

double valueOf(const std::vector<ParameterValue>& values, double literal, std::optional<ParameterIndex> parameter) {
    return parameter.has_value() ? values[parameter->value][0] : literal;
}

/// A blend space's phase sync onto its step, a declared leader by its
/// point's place.
void syncOf(const std::optional<PhaseSync>& sync, std::span<const BlendSpacePoint> points, CompiledGraph::Step& step) {
    if (!sync.has_value()) {
        return;
    }
    step.phaseSync = true;
    if (sync->leader == PhaseLeader::Declared) {
        step.leader =
            static_cast<std::size_t>(std::ranges::find(points, sync->input, &BlendSpacePoint::name) - points.begin());
    }
}

/// A layer of differences added onto `pose` by `weight`, times the bone's in
/// `mask` where it has one: each offset scaled, each turn slerped from none and
/// turned on after the pose's own, each factor eased from one.
void addLayer(const Pose& layer,
              double whole,
              Pose& pose,
              std::span<const std::uint8_t> only,
              const std::vector<double>* mask = nullptr) {
    constexpr std::array<double, 4> kNone{0.0, 0.0, 0.0, 1.0};
    for (std::size_t bone = 0; bone < pose.bones.size(); ++bone) {
        if (!only.empty() && only[bone] == 0) {
            continue;
        }
        const double weight = mask != nullptr ? whole * (*mask)[bone] : whole;
        const Transform& difference = layer.bones[bone];
        Transform& made = pose.bones[bone];
        for (std::size_t each = 0; each < 3; ++each) {
            made.translation[each] += weight * difference.translation[each];
            made.scale[each] *= 1.0 + (weight * (difference.scale[each] - 1.0));
        }
        made.rotation = normalized(multiplied(made.rotation, slerp(kNone, difference.rotation, weight)));
    }
}

/// The clip steps that the step at `from` plays, each once, in step order.
std::vector<std::size_t> clipsReached(std::span<const CompiledGraph::Step> steps, std::size_t from) {
    // A step's inputs are before it.
    std::vector<bool> reached(from + 1, false);
    reached[from] = true;
    std::vector<std::size_t> clips;
    for (std::size_t at = from + 1; at-- > 0;) {
        if (!reached[at]) {
            continue;
        }
        if (steps[at].clip.has_value()) {
            clips.push_back(at);
        }
        if (steps[at].oneShot.has_value()) {
            // A shot is over its state, not of it.
            reached[steps[at].inputs.front()] = true;
            continue;
        }
        for (const std::size_t kInput : steps[at].inputs) {
            reached[kInput] = true;
        }
    }
    std::ranges::reverse(clips);
    return clips;
}

bool compared(Comparison comparison, double value, double with) {
    switch (comparison) {
    case Comparison::Equal:
        return value == with;
    case Comparison::NotEqual:
        return value != with;
    case Comparison::Less:
        return value < with;
    case Comparison::LessOrEqual:
        return value <= with;
    case Comparison::Greater:
        return value > with;
    case Comparison::GreaterOrEqual:
        return value >= with;
    }
    return false;
}

/// Of an event that lasts: in it, and its end is due, since its clip was started
/// again and the end found no room yet.
constexpr std::uint8_t kDue = 2;

/// For each of `states` states, by each target: the move that begins the way there
/// of the fewest moves, the first in order among equals.
std::vector<std::optional<std::size_t>> waysOf(std::span<const CompiledGraph::Move> moves, std::size_t states) {
    std::vector<std::optional<std::size_t>> made(states * states);
    for (std::size_t from = 0; from < states; ++from) {
        const std::span<std::optional<std::size_t>> kWays = std::span{made}.subspan(from * states, states);
        std::vector<std::size_t> reached{from};
        for (std::size_t next = 0; next < reached.size(); ++next) {
            const std::size_t kAt = reached[next];
            for (std::size_t move = 0; move < moves.size(); ++move) {
                const std::size_t kTo = moves[move].to;
                if (moves[move].from.value_or(kAt) == kAt && kTo != from && !kWays[kTo].has_value()) {
                    kWays[kTo] = kAt == from ? move : kWays[kAt];
                    reached.push_back(kTo);
                }
            }
        }
    }
    return made;
}

} // namespace

double eased(BlendCurve curve, double at) noexcept {
    at = std::clamp(at, 0.0, 1.0);
    return curve == BlendCurve::Linear ? at : at * at * (3.0 - (2.0 * at));
}

result::Result<std::shared_ptr<const Clip>> otherLoop(const Clip& clip) {
    auto made = std::make_shared<Clip>(clip);
    made->loop = clip.loop == Loop::Loop ? Loop::Clamp : Loop::Loop;
    if (!animation::validate(*made).has_value()) {
        return unbound("a clip looped by its node has nothing at its duration");
    }
    return made;
}

result::Result<std::shared_ptr<const CompiledGraph>> CompiledGraph::compile(const Graph& graph,
                                                                            const Skeleton& skeleton,
                                                                            base::Bits128 skeletonId,
                                                                            std::span<const NamedClip> clips,
                                                                            std::span<const NamedMask> masks,
                                                                            const EvaluationLimits& limits,
                                                                            BoundClips* bound,
                                                                            std::span<const NamedSprings> springs) {
    RAWFRAME_TRY(validate(graph));
    const auto kQuarantined = std::ranges::find_if(graph.nodes, [](const GraphNode& node) {
        return std::holds_alternative<QuarantinedNode>(node.node);
    });
    if (kQuarantined != graph.nodes.end()) {
        return atNode(invalid("a graph with a quarantined node cannot be played").error(), kQuarantined->id);
    }
    auto made = std::make_shared<CompiledGraph>();
    made->parameters_ = graph.parameters;
    made->bind_ = animation::bindPose(skeleton);
    made->unchanged_.bones.assign(skeleton.bones.size(), Transform{});
    for (const Bone& bone : skeleton.bones) {
        made->parents_.push_back(bone.parent);
        made->bones_.push_back(bone.target);
    }
    made->rootMotion_ = skeleton.rootMotion;
    made->limits_ = limits;
    Graph shape = graph;
    for (GraphNode& node : shape.nodes) {
        if (auto* const clip = std::get_if<ClipNode>(&node.node)) {
            clip->clip = skeletonId == base::Bits128{} ? base::Bits128{0, 1} : skeletonId;
        }
    }
    shape.presentation = {};
    // Of the whole text: what the output does not reach has its steps too.
    RAWFRAME_TRY_ASSIGN(const std::string kShape, writeGraph(shape));
    made->shape_ = base::sha256(std::as_bytes(std::span{kShape}));
    const auto kParameter = [&graph](const Scalar& scalar) -> std::optional<ParameterIndex> {
        const auto* kRef = std::get_if<ParameterRef>(&scalar);
        if (kRef == nullptr) {
            return std::nullopt;
        }
        const auto kFound = std::ranges::find(graph.parameters, kRef->parameter, &Parameter::id);
        return ParameterIndex{static_cast<std::uint32_t>(kFound - graph.parameters.begin())};
    };
    const auto kLiteral = [](const Scalar& scalar) {
        const auto* kNumber = std::get_if<double>(&scalar);
        return kNumber != nullptr ? *kNumber : 0.0;
    };
    const std::vector<const GraphNode*> kOrder = evaluationOrder(graph);
    std::map<std::uint64_t, std::size_t> steps;
    // The clips that play by a loop not their own, each made once however many
    // nodes play it so: a file may name a large clip in every node.
    std::map<base::Bits128, std::shared_ptr<const Clip>> otherwise;
    // And what nodes share: each clip bound to the skeleton, each mask's weights,
    // and the clips each input of a machine reaches.
    BoundClips own;
    BoundClips& binds = bound != nullptr ? *bound : own;
    std::map<base::Bits128, Shared<double>> weights;
    std::map<std::size_t, Shared<std::size_t>> reaches;
    const auto kMaskOf = [&](base::Bits128 id) -> result::Result<Shared<double>> {
        const auto kNamed = std::ranges::find(masks, id, &NamedMask::id);
        if (kNamed == masks.end() || kNamed->mask == nullptr) {
            return unbound("a node's mask is among those the graph is compiled with");
        }
        Shared<double>& mask = weights[id];
        if (mask == nullptr) {
            RAWFRAME_TRY_ASSIGN(std::vector<double> each, boneWeights(*kNamed->mask, skeleton, skeletonId));
            mask = std::make_shared<const std::vector<double>>(std::move(each));
        }
        return mask;
    };
    const auto kCompiled = [&](const GraphNode* node) -> result::Status {
        Step step;
        if (const auto* kClip = std::get_if<ClipNode>(&node->node)) {
            const auto kNamed = std::ranges::find(clips, kClip->clip, &NamedClip::id);
            if (kNamed == clips.end() || kNamed->clip == nullptr) {
                return unbound("a graph plays only clips it is given");
            }
            std::shared_ptr<const Clip> clip = kNamed->clip;
            if (kClip->loop.has_value() && *kClip->loop != clip->loop) {
                // A node's loop is the clip's as it plays there, and must be
                // one the clip could have had.
                std::shared_ptr<const Clip>& other = otherwise[kClip->clip];
                if (other == nullptr) {
                    other = kNamed->other;
                }
                if (other == nullptr) {
                    RAWFRAME_TRY_ASSIGN(other, otherLoop(*clip));
                }
                clip = other;
            }
            const std::pair<base::Bits128, const Clip*> kBind{skeletonId, clip.get()};
            auto known = binds.find(kBind);
            if (known == binds.end()) {
                RAWFRAME_TRY_ASSIGN(BoundClip fresh, BoundClip::bind(clip, skeleton, skeletonId));
                known = binds.emplace(kBind, std::move(fresh)).first;
            }
            const BoundClip& played = known->second;
            for (std::size_t track = 0; track < clip->tracks.size() && skeleton.rootMotion.has_value(); ++track) {
                if (played.bone(track).value != 0) {
                    continue;
                }
                if (clip->tracks[track].channel == Channel::Translation) {
                    step.rootTranslation = track;
                } else if (clip->tracks[track].channel == Channel::Rotation) {
                    step.rootRotation = track;
                }
            }
            step.clip = played;
            step.loop = clip->loop;
            step.delta = clip->additive.has_value();
            step.speed = kLiteral(kClip->speed);
            step.speedParameter = kParameter(kClip->speed);
        } else if (const auto* kBlend = std::get_if<BlendNode>(&node->node)) {
            for (const BlendInput& input : kBlend->inputs) {
                step.inputs.push_back(steps.at(input.from.node));
                step.weights.push_back(kLiteral(input.weight));
                step.weightParameters.push_back(kParameter(input.weight));
            }
            if (kBlend->phaseSync.has_value()) {
                step.phaseSync = true;
                if (kBlend->phaseSync->leader == PhaseLeader::Declared) {
                    step.leader = static_cast<std::size_t>(
                        std::ranges::find(kBlend->inputs, kBlend->phaseSync->input, &BlendInput::name) -
                        kBlend->inputs.begin());
                }
            }
        } else if (const auto* kAdditive = std::get_if<AdditiveNode>(&node->node)) {
            step.additive = true;
            step.inputs.push_back(steps.at(kAdditive->base.node));
            step.weights.push_back(1.0);
            step.weightParameters.emplace_back();
            for (const BlendInput& layer : kAdditive->layers) {
                step.inputs.push_back(steps.at(layer.from.node));
                step.weights.push_back(kLiteral(layer.weight));
                step.weightParameters.push_back(kParameter(layer.weight));
            }
        } else if (const auto* kLine = std::get_if<BlendSpace1DNode>(&node->node)) {
            for (const BlendSpacePoint& point : kLine->points) {
                step.inputs.push_back(steps.at(point.from.node));
                step.points.push_back(point.at);
            }
            step.position = {kLiteral(kLine->position), 0.0};
            step.positionParameter = kParameter(kLine->position);
            step.ease = kLine->ease;
            syncOf(kLine->phaseSync, kLine->points, step);
        } else if (const auto* kPlane = std::get_if<BlendSpace2DNode>(&node->node)) {
            for (const BlendSpacePoint& point : kPlane->points) {
                step.inputs.push_back(steps.at(point.from.node));
                step.points.push_back(point.at);
            }
            for (const std::array<std::string, 3>& triangle : kPlane->triangles) {
                std::array<std::size_t, 3> places{};
                for (std::size_t corner = 0; corner < 3; ++corner) {
                    places[corner] = static_cast<std::size_t>(
                        std::ranges::find(kPlane->points, triangle[corner], &BlendSpacePoint::name) -
                        kPlane->points.begin());
                }
                step.triangles.push_back(places);
            }
            if (const auto* kAt = std::get_if<std::array<double, 2>>(&kPlane->position)) {
                step.position = *kAt;
            } else {
                step.positionParameter = kParameter(std::get<ParameterRef>(kPlane->position));
                step.ease = kPlane->ease;
            }
            syncOf(kPlane->phaseSync, kPlane->points, step);
        } else if (const auto* kMask = std::get_if<MaskNode>(&node->node)) {
            RAWFRAME_TRY_ASSIGN(step.mask, kMaskOf(kMask->mask));
            step.inputs.push_back(steps.at(kMask->inside.node));
            step.inputs.push_back(steps.at(kMask->outside.node));
        } else if (const auto* kOneShot = std::get_if<OneShotNode>(&node->node)) {
            OneShot shot{.trigger = *kParameter(ParameterRef{kOneShot->trigger}),
                         .fadeIn = kOneShot->fadeIn,
                         .fadeOut = kOneShot->fadeOut,
                         .curve = kOneShot->curve};
            if (const auto* kPlace = std::get_if<std::int64_t>(&kOneShot->which)) {
                shot.which = static_cast<double>(*kPlace);
            } else {
                shot.whichParameter = kParameter(std::get<ParameterRef>(kOneShot->which));
            }
            if (kOneShot->mask.has_value()) {
                RAWFRAME_TRY_ASSIGN(step.mask, kMaskOf(*kOneShot->mask));
            }
            step.inputs.push_back(steps.at(kOneShot->base.node));
            for (const State& each : kOneShot->shots) {
                const std::size_t kShot = steps.at(each.from.node);
                if (made->steps_[kShot].loop == Loop::Loop) {
                    return invalid("a shot's clip does not loop");
                }
                made->steps_[kShot].shotOf = std::pair{made->steps_.size(), step.inputs.size()};
                step.inputs.push_back(kShot);
            }
            shot.added = made->steps_[step.inputs[1]].delta;
            step.oneShot = shot;
        } else {
            const auto& machine = std::get<StateMachineNode>(node->node);
            const auto kStateOf = [&machine](std::string_view name) {
                return static_cast<std::size_t>(std::ranges::find(machine.states, name, &State::name) -
                                                machine.states.begin());
            };
            Machine machineStep{.entry = kStateOf(machine.entry), .moves = {}, .clips = {}};
            for (const State& state : machine.states) {
                step.inputs.push_back(steps.at(state.from.node));
                Shared<std::size_t>& reached = reaches[step.inputs.back()];
                if (reached == nullptr) {
                    reached = std::make_shared<const std::vector<std::size_t>>(
                        clipsReached(made->steps_, step.inputs.back()));
                }
                machineStep.clips.push_back(reached);
            }
            for (const Transition& transition : machine.transitions) {
                Move move{.from = std::nullopt,
                          .to = kStateOf(transition.to),
                          .priority = transition.priority,
                          .duration = transition.duration,
                          .curve = transition.curve,
                          .interruption = transition.interruption,
                          .cooldown = transition.cooldown,
                          .resetPhase = transition.resetPhase,
                          .tests = {}};
                if (transition.from.has_value()) {
                    move.from = kStateOf(*transition.from);
                }
                for (const Condition& condition : transition.conditions) {
                    Test test{.condition = condition, .parameter = {}};
                    if (const auto* kCompared = std::get_if<ParameterCondition>(&condition)) {
                        test.parameter = *kParameter(ParameterRef{kCompared->parameter});
                    }
                    move.tests.push_back(test);
                }
                machineStep.moves.push_back(std::move(move));
            }
            if (machine.target.has_value()) {
                machineStep.target = kParameter(ParameterRef{*machine.target});
                machineStep.ways = waysOf(machineStep.moves, machine.states.size());
            }
            step.machine = std::move(machineStep);
        }
        if (step.leader.has_value() && !made->steps_[step.inputs[*step.leader]].clip.has_value()) {
            return invalid("a declared phase leader is a clip node");
        }
        // Poses and differences never mix: an additive node adds
        // differences onto a pose, and every other node takes one kind.
        for (std::size_t input = 0; input < step.inputs.size(); ++input) {
            const bool kDelta = made->steps_[step.inputs[input]].delta;
            const bool kWanted = step.additive              ? input > 0
                                 : step.oneShot.has_value() ? input > 0 && step.oneShot->added
                                                            : made->steps_[step.inputs.front()].delta;
            if (kDelta != kWanted) {
                return invalid(step.additive              ? "an additive node adds differences onto a pose"
                               : step.oneShot.has_value() ? "a one-shot node's base is a pose, and its shots are all "
                                                            "poses or all differences"
                                                          : "a node takes poses or differences, not both");
            }
        }
        if (!step.clip.has_value() && !step.additive) {
            step.delta = made->steps_[step.inputs.front()].delta;
        }
        step.node = node->id;
        steps.emplace(node->id, made->steps_.size());
        made->steps_.push_back(std::move(step));
        return {};
    };
    for (const GraphNode* node : kOrder) {
        auto compiled = kCompiled(node);
        if (compiled.has_value()) {
            continue;
        }
        result::Error refused = std::move(compiled).error();
        if (const auto* kClip = std::get_if<ClipNode>(&node->node)) {
            refused = std::move(refused).withContext("clip", hexOf(kClip->clip));
            const auto kNamed = std::ranges::find(clips, kClip->clip, &NamedClip::id);
            if (kNamed != clips.end() && !kNamed->path.empty()) {
                refused = std::move(refused).withContext("path", kNamed->path);
            }
        }
        return atNode(std::move(refused), node->id);
    }
    if (made->steps_.back().delta) {
        return atNode(invalid("a graph's output is a pose, not differences").error(), made->steps_.back().node);
    }
    // The fields the clips animate, each once, and each clip's tracks of
    // them. A clip is asked once however many nodes play it.
    std::set<const Clip*> asked;
    for (const Step& step : made->steps_) {
        if (!step.clip.has_value() || !asked.insert(&step.clip->clip()).second) {
            continue;
        }
        for (const Track& track : step.clip->clip().tracks) {
            if (track.property.has_value()) {
                made->properties_.push_back(Property{.binding = *track.property, .channel = track.channel});
            }
        }
    }
    std::ranges::sort(made->properties_, {}, [](const Property& property) {
        return std::tie(property.binding, property.channel);
    });
    const auto kRepeated = std::ranges::unique(made->properties_, [](const Property& a, const Property& b) {
        return a.binding == b.binding && a.channel == b.channel;
    });
    made->properties_.erase(kRepeated.begin(), kRepeated.end());
    if (std::ranges::adjacent_find(made->properties_, {}, &Property::binding) != made->properties_.end()) {
        return invalid("a field is animated as float or as discrete, not both");
    }
    std::map<const Clip*, Shared<std::pair<std::size_t, std::size_t>>> fields;
    for (Step& step : made->steps_) {
        if (!step.clip.has_value()) {
            continue;
        }
        const Clip& clip = step.clip->clip();
        Shared<std::pair<std::size_t, std::size_t>>& known = fields[&clip];
        if (known == nullptr) {
            std::vector<std::pair<std::size_t, std::size_t>> tracks;
            for (std::size_t track = 0; track < clip.tracks.size(); ++track) {
                const std::optional<PropertyBinding>& property = clip.tracks[track].property;
                if (property.has_value()) {
                    tracks.emplace_back(
                        track,
                        static_cast<std::size_t>(
                            std::ranges::lower_bound(made->properties_, *property, {}, &Property::binding) -
                            made->properties_.begin()));
                }
            }
            known = std::make_shared<const std::vector<std::pair<std::size_t, std::size_t>>>(std::move(tracks));
        }
        step.propertyTracks = known;
    }
    const auto kNumber = [&kParameter, &kLiteral](const Scalar& scalar) {
        return Stage::Number{.literal = kLiteral(scalar), .parameter = kParameter(scalar)};
    };
    const auto kNumbers = [&kNumber](const Triple& triple) {
        return std::array<Stage::Number, 3>{kNumber(triple[0]), kNumber(triple[1]), kNumber(triple[2])};
    };
    for (const Modifier& modifier : graph.modifiers) {
        if (const auto* kHung = std::get_if<SpringStage>(&modifier.stage)) {
            const auto kNamed = std::ranges::find(springs, kHung->springs, &NamedSprings::id);
            if (kNamed == springs.end() || kNamed->springs == nullptr) {
                return unbound("a graph's springs are among those it is compiled with");
            }
            RAWFRAME_TRY(fits(*kNamed->springs, skeleton, skeletonId));
            made->hung_ = Hung{.springs = kNamed->springs, .weight = kNumber(modifier.weight)};
            continue;
        }
        Stage stage{.weight = kNumber(modifier.weight), .relevance = modifier.relevance};
        if (const auto* kIk = std::get_if<TwoBoneIk>(&modifier.stage)) {
            const std::optional<BoneIndex> kTip = skeleton.find(kIk->tip);
            const std::optional<BoneIndex> kParent =
                kTip.has_value() ? skeleton.bones[kTip->value].parent : std::optional<BoneIndex>{};
            const std::optional<BoneIndex> kGrandparent =
                kParent.has_value() ? skeleton.bones[kParent->value].parent : std::optional<BoneIndex>{};
            if (!kGrandparent.has_value()) {
                return unbound("a two-bone IK tip is a bone of the skeleton with a parent and a grandparent");
            }
            stage.bones = {*kTip, *kParent, *kGrandparent};
            stage.goal = kNumbers(kIk->goal);
            if (kIk->pole.has_value()) {
                stage.pole = kNumbers(*kIk->pole);
            }
        } else {
            const auto& look = std::get<LookAt>(modifier.stage);
            const std::optional<BoneIndex> kBone = skeleton.find(look.bone);
            if (!kBone.has_value()) {
                return unbound("a look-at bone is a bone of the skeleton");
            }
            stage.bones = {*kBone, *kBone, *kBone};
            stage.lookAt = true;
            stage.goal = kNumbers(look.goal);
            stage.axis = look.axis;
        }
        made->stages_.push_back(stage);
    }
    // Each clip follows the first synced node that takes it, in evaluation
    // order.
    for (std::size_t at = 0; at < made->steps_.size(); ++at) {
        if (!made->steps_[at].phaseSync) {
            continue;
        }
        for (const std::size_t kInput : made->steps_[at].inputs) {
            Step& input = made->steps_[kInput];
            if (input.clip.has_value() && !input.syncedBy.has_value()) {
                input.syncedBy = at;
            }
        }
        RAWFRAME_TRY(fallIn(made->steps_, at, made->rootMotion_, made->bind_));
    }
    return std::shared_ptr<const CompiledGraph>{std::move(made)};
}

std::optional<ParameterIndex> CompiledGraph::parameter(std::string_view name) const noexcept {
    const auto kFound = std::ranges::lower_bound(parameters_, name, {}, &Parameter::name);
    if (kFound == parameters_.end() || kFound->name != name) {
        return std::nullopt;
    }
    return ParameterIndex{static_cast<std::uint32_t>(kFound - parameters_.begin())};
}

std::optional<ParameterIndex> CompiledGraph::parameter(std::uint64_t id) const noexcept {
    const auto kFound = std::ranges::find(parameters_, id, &Parameter::id);
    if (kFound == parameters_.end()) {
        return std::nullopt;
    }
    return ParameterIndex{static_cast<std::uint32_t>(kFound - parameters_.begin())};
}

GraphInstance::GraphInstance(std::shared_ptr<const CompiledGraph> graph)
    : graph_{std::move(graph)}, playheads_(graph_->steps().size(), 0.0), weights_(graph_->steps().size(), 0.0),
      beneath_(graph_->steps().size(), 0.0), within_(graph_->steps().size()), fresh_(graph_->steps().size(), 1),
      shares_(graph_->steps().size()), speeds_(graph_->steps().size(), 0.0), machines_(graph_->steps().size()),
      shots_(graph_->steps().size()), places_(graph_->steps().size()), leaders_(graph_->steps().size(), 0),
      paces_(graph_->steps().size(), 0.0), before_(graph_->steps().size(), 0.0),
      motions_(graph_->rootMotion().has_value() ? graph_->steps().size() : 0) {
    for (std::size_t at = 0; at < graph_->parameterCount(); ++at) {
        values_.push_back(graph_->declaration(ParameterIndex{static_cast<std::uint32_t>(at)}).initial);
    }
    if (std::ranges::any_of(graph_->steps(), [](const CompiledGraph::Step& step) {
            return step.machine.has_value();
        })) {
        under_.resize(graph_->steps().size());
    }
    for (std::size_t at = 0; at < graph_->steps().size(); ++at) {
        takeEvents(at);
        const std::optional<CompiledGraph::Machine>& machine = graph_->steps()[at].machine;
        if (machine.has_value()) {
            machines_[at].current = machine->entry;
            machines_[at].leaving.assign(machine->clips.size(), 0.0);
            machines_[at].held.resize(machine->clips.size());
            // Never left: no cooldown holds a state back at the start.
            machines_[at].sinceLeft.assign(machine->clips.size(), std::numeric_limits<double>::infinity());
        }
    }
}

std::optional<std::pair<std::size_t, double>> GraphInstance::transition(std::size_t step) const noexcept {
    const MachineState& machine = machines_[step];
    if (!machine.move.has_value()) {
        return std::nullopt;
    }
    return std::pair{*machine.move, machine.elapsed};
}

result::Status GraphInstance::set(ParameterIndex parameter, ParameterValue value) {
    if (parameter.value >= values_.size()) {
        return invalid("a parameter of the graph");
    }
    const Parameter& declared = graph_->declaration(parameter);
    const bool kFinite = std::isfinite(value[0]) && std::isfinite(value[1]);
    bool ofType = kFinite;
    switch (declared.type) {
    case ParameterType::Bool:
        ofType = ofType && (value[0] == 0.0 || value[0] == 1.0) && value[1] == 0.0;
        break;
    case ParameterType::Int:
        ofType = ofType && value[0] == std::trunc(value[0]) && value[1] == 0.0;
        break;
    case ParameterType::Float:
        ofType = ofType && value[1] == 0.0;
        break;
    case ParameterType::Vec2:
        break;
    }
    if (!ofType) {
        return invalid("a parameter is set to a value of its type");
    }
    if (declared.minimum.has_value()) {
        value[0] = std::max(value[0], *declared.minimum);
    }
    if (declared.maximum.has_value()) {
        value[0] = std::min(value[0], *declared.maximum);
    }
    values_[parameter.value] = value;
    return {};
}

void GraphInstance::weigh() {
    const std::span<const CompiledGraph::Step> kSteps = graph_->steps();
    // From the output down: a blend shares its own weight among its inputs
    // as their weights say, evenly when none weighs anything; a machine
    // gives it to its state, or splits it along a transition under way.
    std::ranges::fill(weights_, 0.0);
    weights_.back() = 1.0;
    std::ranges::fill(beneath_, 0.0);
    beneath_.back() = 1.0;
    for (std::size_t at = kSteps.size(); at-- > 0;) {
        const CompiledGraph::Step& step = kSteps[at];
        if (step.clip.has_value()) {
            continue;
        }
        std::vector<double>& shares = shares_[at];
        shares.assign(step.inputs.size(), 0.0);
        if (step.machine.has_value()) {
            MachineState& machine = machines_[at];
            if (machine.move.has_value()) {
                const CompiledGraph::Move& move = step.machine->moves[*machine.move];
                const double kBlended = eased(move.curve, machine.elapsed / move.duration);
                machine.left = 1.0 - kBlended;
                for (std::size_t each = 0; each < shares.size(); ++each) {
                    shares[each] = machine.leaving[each] * (1.0 - kBlended);
                }
                shares[machine.current] += kBlended;
            } else {
                shares[machine.current] = 1.0;
            }
        } else if (step.oneShot.has_value()) {
            // The base whole where a shot may leave it bones, or adds onto it.
            const Overlay kOverlay = overlayOf(at);
            shares[0] =
                step.mask != nullptr || step.oneShot->added ? 1.0 : std::max(0.0, 1.0 - kOverlay.shot - kOverlay.over);
            if (shots_[at].playing.has_value()) {
                shares[*shots_[at].playing] = kOverlay.shot;
            }
        } else if (step.mask != nullptr) {
            // Both play in full: each owns its bones, and fires its events.
            std::ranges::fill(shares, 1.0);
        } else if (step.additive) {
            // The base whole, and each layer by its weight, not normalized.
            shares[0] = 1.0;
            for (std::size_t input = 1; input < step.inputs.size(); ++input) {
                shares[input] = std::max(0.0, valueOf(values_, step.weights[input], step.weightParameters[input]));
            }
        } else if (!step.points.empty()) {
            const std::array<double, 2>& kPosition = places_[at].at;
            if (step.triangles.empty()) {
                lineShares(step.points, kPosition[0], shares);
            } else {
                planeShares(step.points, step.triangles, kPosition, shares);
            }
        } else {
            double total = 0.0;
            for (std::size_t input = 0; input < step.inputs.size(); ++input) {
                shares[input] = std::max(0.0, valueOf(values_, step.weights[input], step.weightParameters[input]));
                total += shares[input];
            }
            for (double& share : shares) {
                share = total > 0.0 ? share / total : 1.0 / static_cast<double>(step.inputs.size());
            }
        }
        for (std::size_t input = 0; input < step.inputs.size(); ++input) {
            weights_[step.inputs[input]] += weights_[at] * shares[input];
            beneath_[step.inputs[input]] +=
                beneath_[at] * (step.oneShot.has_value() && input == 0 ? 1.0 : shares[input]);
        }
    }
}

std::optional<std::size_t> CompiledGraph::step(std::uint64_t node) const noexcept {
    const auto kFound = std::ranges::find(steps_, node, &Step::node);
    if (kFound == steps_.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(kFound - steps_.begin());
}

bool GraphInstance::request(std::uint64_t event) {
    const std::size_t kLimit = graph_->limits().maximumRequests;
    if (kLimit == 0) {
        return false;
    }
    const bool kKept = requests_.size() < kLimit;
    if (!kKept) {
        requests_.erase(requests_.begin());
    }
    requests_.push_back(event);
    return kKept;
}

template <typename Say>
void GraphInstance::tell(std::size_t at,
                         bool counts,
                         double from,
                         std::span<const EventCrossing> crossed,
                         std::vector<std::uint8_t>& within,
                         const Say& say) {
    const Clip& clip = graph_->steps()[at].clip->clip();
    const auto kSay = [&](std::size_t which, EventEdge edge, bool reverse) {
        if (say(which, edge, reverse) && edge != EventEdge::Moment) {
            within[which] = edge == EventEdge::Begin ? 1 : 0;
        }
    };
    // Started again, it ends what it was in, though it may be in it anew; then it
    // begins what it starts in, though this advance may pass that whole.
    const bool kBack = speeds_[at] < 0.0;
    for (std::size_t which = 0; which < within.size(); ++which) {
        within[which] = fresh_[at] != 0 && within[which] != 0 ? kDue : within[which];
        if (within[which] == kDue) {
            kSay(which, EventEdge::End, kBack);
        }
    }
    for (std::size_t which = 0; which < within.size() && counts && fresh_[at] != 0; ++which) {
        const ClipEvent& event = clip.events[which];
        if (event.until.has_value() && within[which] == 0) {
            const bool kAfter = kBack ? from > event.time : from >= event.time;
            const bool kBefore = kBack ? from <= *event.until : from < *event.until;
            if (*event.until < event.time ? kAfter || kBefore : kAfter && kBefore) {
                kSay(which, EventEdge::Begin, kBack);
            }
        }
    }
    for (const EventCrossing& each : counts ? crossed : std::span<const EventCrossing>{}) {
        if (!clip.events[each.event].until.has_value()) {
            kSay(each.event, EventEdge::Moment, each.reverse);
            continue;
        }
        if (each.reverse && playheads_[at] == clip.events[each.event].time) {
            continue;
        }
        // Its first moment crossed: forwards it is come into, once out of it from
        // the round before, and backwards it is left, but where it stops there.
        if ((within[each.event] != 0) != each.reverse) {
            kSay(each.event, each.reverse ? EventEdge::Begin : EventEdge::End, each.reverse);
        }
        kSay(each.event, each.reverse ? EventEdge::End : EventEdge::Begin, each.reverse);
    }
    const double kNow = playheads_[at];
    for (std::size_t which = 0; which < within.size(); ++which) {
        const ClipEvent& event = clip.events[which];
        if (!event.until.has_value()) {
            continue;
        }
        const bool kOver = *event.until < event.time;
        const bool kIn =
            counts && (kOver ? kNow >= event.time || kNow < *event.until : kNow >= event.time && kNow < *event.until);
        if (kIn != (within[which] != 0)) {
            kSay(which, kIn ? EventEdge::Begin : EventEdge::End, kBack);
        }
    }
}

bool GraphInstance::advance(double delta, std::vector<GraphEvent>& events) {
    const std::span<const CompiledGraph::Step> kSteps = graph_->steps();
    const EvaluationLimits& limits = graph_->limits();
    delta = std::isfinite(delta) ? delta : 0.0;
    for (std::size_t at = 0; at < kSteps.size() && !begun_; ++at) {
        const std::optional<std::size_t> kTarget =
            kSteps[at].machine.has_value() ? targetOf(*kSteps[at].machine) : std::nullopt;
        // Only where those before it could have come to be.
        if (kTarget.has_value() &&
            kSteps[at]
                .machine->ways[(machines_[at].current * kSteps[at].machine->clips.size()) + *kTarget]
                .has_value()) {
            machines_[at].current = *kTarget;
        }
    }
    ease(std::abs(delta), !begun_);
    begun_ = true;
    weigh();
    lead();
    before_ = playheads_;
    // Every playhead moves, weighed or not, so a clip blended back in is
    // where its time says; only weighed ones fire.
    bool whole = true;
    std::vector<EventCrossing> crossed;
    std::vector<std::pair<std::size_t, std::uint64_t>> heard;
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const CompiledGraph::Step& step = kSteps[at];
        if (!step.clip.has_value()) {
            continue;
        }
        const bool kFires = countOf(at) > limits.eventWeightThreshold;
        const bool kHears = !under_.empty() && !step.shotOf.has_value() && beneath_[at] > limits.eventWeightThreshold;
        crossed.clear();
        const Clip& clip = step.clip->clip();
        speeds_[at] = valueOf(values_, step.speed, step.speedParameter);
        std::optional<double> by;
        const std::size_t kLeader = step.syncedBy.has_value() ? leaders_[*step.syncedBy] : at;
        if (kLeader != at) {
            // A follower: at its leader's phase as the advance began (a seek,
            // firing nothing), moving through its clip as far as the leader
            // through its own.
            const CompiledGraph::Step& leading = kSteps[kLeader];
            const double kLength = leading.clip->clip().duration;
            const double kPace = paces_[*step.syncedBy];
            fresh_[at] = fresh_[kLeader];
            speeds_[at] = kPace * clip.duration / kLength;
            if (step.gait.marks.empty()) {
                playheads_[at] = before_[kLeader] / kLength * clip.duration;
            } else {
                // Between the same markers, by the same share: of the clip's own cycles,
                // the one it is in.
                const double kPlace = placeOf(leading.gait, kLength, before_[kLeader]);
                const auto kMarks = static_cast<double>(step.gait.marks.size());
                const double kCycle = kMarks / static_cast<double>(step.gait.cycles);
                const double kShift =
                    step.gait.once
                        ? 0.0
                        : std::round((placeOf(step.gait, clip.duration, playheads_[at]) - kPlace) / kCycle) * kCycle;
                const double kBegan = timeAt(step.gait, clip.duration, kPlace + kShift);
                const double kEnds =
                    timeAt(step.gait,
                           clip.duration,
                           placeOf(leading.gait, kLength, before_[kLeader] + (delta * kPace)) + kShift);
                playheads_[at] = step.gait.once
                                     ? kBegan
                                     : std::max(0.0, kBegan - (std::floor(kBegan / clip.duration) * clip.duration));
                by = kEnds - kBegan;
            }
        } else if (step.syncedBy.has_value()) {
            speeds_[at] = paces_[*step.syncedBy];
        }
        if (step.shotOf.has_value() && shots_[step.shotOf->first].playing != step.shotOf->second) {
            // A shot stands at its start until it is pulled.
            speeds_[at] = 0.0;
        }
        const double kFrom = playheads_[at];
        const double kBy = by.value_or(delta * speeds_[at]);
        const Advance kMoved =
            animation::advance(clip, kFrom, kBy, crossed, kFires || kHears ? limits.maximumEvents : 0);
        if (!motions_.empty() && step.delta) {
            // Differences carry no root motion.
            motions_[at] = {};
        } else if (!motions_.empty()) {
            const RootTracks kTracks{
                .translation = step.rootTranslation.has_value() ? &clip.tracks[*step.rootTranslation] : nullptr,
                .rotation = step.rootRotation.has_value() ? &clip.tracks[*step.rootRotation] : nullptr};
            motions_[at] = motionOver(clip,
                                      kTracks,
                                      *graph_->rootMotion(),
                                      graph_->bindPose().bones.front(),
                                      playheads_[at],
                                      kBy,
                                      kMoved.time);
        }
        playheads_[at] = kMoved.time;
        whole = whole && (!kFires || !kMoved.overflowed);
        const double kCount = countOf(at);
        tell(at, kFires, kFrom, crossed, within_[at], [&](std::size_t which, EventEdge edge, bool reverse) {
            if (events.size() >= limits.maximumEvents) {
                whole = false;
                return false;
            }
            const ClipEvent& event = clip.events[which];
            events.push_back(GraphEvent{.event = event.event,
                                        .edge = edge,
                                        .relevance = event.relevance,
                                        .reverse = reverse,
                                        .weight = kCount});
            return true;
        });
        if (!under_.empty()) {
            tell(at, kHears, kFrom, crossed, under_[at], [&](std::size_t which, EventEdge edge, bool) {
                if (edge != EventEdge::End) {
                    heard.emplace_back(at, clip.events[which].event);
                }
                return true;
            });
        }
    }
    std::ranges::fill(fresh_, 0);
    // Then each machine, inner ones first, moves on what this advance
    // brought: its parameters, phases, finishes, and events.
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        if (kSteps[at].machine.has_value()) {
            runMachine(at, delta, heard);
        } else if (kSteps[at].oneShot.has_value()) {
            runShot(at, delta);
        }
    }
    requests_.clear();
    weigh();
    blendRootMotion();
    return whole;
}

void GraphInstance::restart(std::size_t clip, double time) {
    playheads_[clip] = time;
    fresh_[clip] = 1;
}

double GraphInstance::countOf(std::size_t clip) const noexcept {
    const auto& of = graph_->steps()[clip].shotOf;
    if (!of.has_value()) {
        return weights_[clip];
    }
    const ShotState& state = shots_[of->first];
    return state.playing == of->second && !state.stopping.has_value() ? weights_[of->first] : 0.0;
}

void GraphInstance::takeEvents(std::size_t at) {
    const std::optional<BoundClip>& clip = graph_->steps()[at].clip;
    const bool kLasts = clip.has_value() && std::ranges::any_of(clip->clip().events, [](const ClipEvent& event) {
                            return event.until.has_value();
                        });
    within_[at].assign(kLasts ? clip->clip().events.size() : 0, 0);
    if (!under_.empty()) {
        under_[at] = within_[at];
    }
}

void GraphInstance::leave(std::size_t at, std::vector<GraphEvent>& events) {
    for (std::size_t which = 0; which < within_[at].size(); ++which) {
        if (within_[at][which] != 0) {
            const ClipEvent& event = graph_->steps()[at].clip->clip().events[which];
            events.push_back(GraphEvent{.event = event.event,
                                        .edge = EventEdge::End,
                                        .relevance = event.relevance,
                                        .reverse = false,
                                        .weight = countOf(at)});
            within_[at][which] = 0;
        }
    }
}

void GraphInstance::leave(std::vector<GraphEvent>& events) {
    for (std::size_t at = 0; at < within_.size(); ++at) {
        leave(at, events);
    }
}

bool GraphInstance::become(std::shared_ptr<const CompiledGraph> graph, std::vector<GraphEvent>& events) {
    if (!graph->variesFrom(*graph_)) {
        return false;
    }
    // Alike but for their clips, the two have the same steps, parameters, and moves.
    std::vector<std::size_t> others;
    for (std::size_t at = 0; at < graph_->steps().size(); ++at) {
        const std::optional<BoundClip>& kWas = graph_->steps()[at].clip;
        if (!kWas.has_value() || &kWas->clip() == &graph->steps()[at].clip->clip()) {
            continue;
        }
        leave(at, events);
        // Its share first: one at its end is then at the other's end, to the last bit, and
        // what is there is not passed again.
        const auto kAsFar = [from = kWas->clip().duration, to = graph->steps()[at].clip->clip().duration](double time) {
            return time / from * to;
        };
        playheads_[at] = kAsFar(playheads_[at]);
        for (ShotState& shot : shots_) {
            if (shot.over.has_value() && shot.over->first == at) {
                shot.over->second = kAsFar(shot.over->second);
            }
        }
        others.push_back(at);
    }
    graph_ = std::move(graph);
    for (const std::size_t kAt : others) {
        takeEvents(kAt);
    }
    return true;
}

std::optional<double> GraphInstance::during(std::uint64_t event) const noexcept {
    std::optional<double> most;
    for (std::size_t at = 0; at < within_.size(); ++at) {
        for (std::size_t which = 0; which < within_[at].size(); ++which) {
            if (within_[at][which] != 0 && countOf(at) > graph_->limits().eventWeightThreshold &&
                graph_->steps()[at].clip->clip().events[which].event == event) {
                most = std::max(most.value_or(0.0), countOf(at));
            }
        }
    }
    return most;
}

void GraphInstance::lead() {
    // A declared leader leads; otherwise the clip input weighed most, the
    // first of equals.
    const std::span<const CompiledGraph::Step> kSteps = graph_->steps();
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const CompiledGraph::Step& step = kSteps[at];
        if (!step.phaseSync) {
            continue;
        }
        if (step.leader.has_value()) {
            leaders_[at] = step.inputs[*step.leader];
            paces_[at] = paceOf(at);
            continue;
        }
        std::optional<std::size_t> best;
        for (std::size_t input = 0; input < step.inputs.size(); ++input) {
            if (kSteps[step.inputs[input]].syncedBy == at &&
                (!best.has_value() || shares_[at][input] > shares_[at][*best])) {
                best = input;
            }
        }
        leaders_[at] = best.has_value() ? step.inputs[*best] : at;
        paces_[at] = best.has_value() ? paceOf(at) : 0.0;
    }
}

double GraphInstance::paceOf(std::size_t group) const noexcept {
    const std::span<const CompiledGraph::Step> kSteps = graph_->steps();
    const CompiledGraph::Step& step = kSteps[group];
    const CompiledGraph::Step& leader = kSteps[leaders_[group]];
    const double kOwn = valueOf(values_, leader.speed, leader.speedParameter);
    // The cycles a second that each would go alone: weighed by how far each goes in one
    // where all go somewhere, and the blend's root is then exactly as fast as theirs by
    // their weights; else the speeds by weight over the lengths by weight.
    double weighed = 0;
    double alone = 0;
    double cycles = 0;
    double paths = 0;
    double speeds = 0;
    double lengths = 0;
    bool strides = true;
    for (std::size_t input = 0; input < step.inputs.size(); ++input) {
        const CompiledGraph::Step& each = kSteps[step.inputs[input]];
        const double kShare = shares_[group][input];
        if (each.syncedBy != group) {
            continue;
        }
        strides = strides && each.gait.stride > 0.0;
        if (!(kShare > 0.0)) {
            continue;
        }
        const double kLength = each.clip->clip().duration / static_cast<double>(each.gait.cycles);
        const double kSpeed = valueOf(values_, each.speed, each.speedParameter);
        weighed += kShare;
        alone += step.inputs[input] == leaders_[group] ? kShare : 0.0;
        cycles += kShare * each.gait.stride * kSpeed / kLength;
        paths += kShare * each.gait.stride;
        speeds += kShare * kSpeed;
        lengths += kShare * kLength;
    }
    if (step.leader.has_value() || alone == weighed) {
        return kOwn;
    }
    const double kLength = leader.clip->clip().duration / static_cast<double>(leader.gait.cycles);
    return (strides ? cycles / paths : speeds / lengths) * kLength;
}

void GraphInstance::blendRootMotion() {
    if (motions_.empty()) {
        return;
    }
    // Inputs first, as poses blend: a blend and a machine by their shares,
    // a mask by the root's weight.
    const std::span<const CompiledGraph::Step> kSteps = graph_->steps();
    std::vector<const Transform*> moves;
    std::vector<double> maskShares(2);
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const CompiledGraph::Step& step = kSteps[at];
        if (step.clip.has_value()) {
            continue;
        }
        moves.clear();
        for (const std::size_t kInput : step.inputs) {
            moves.push_back(&motions_[kInput]);
        }
        if (step.additive) {
            // Layers are differences: the base's motion is the node's.
            motions_[at] = motions_[step.inputs.front()];
            continue;
        }
        if (step.oneShot.has_value()) {
            // As the pose does at the root; what a shot fades over from stands still,
            // once it has gone as far as it did in the advance that pulled the other.
            static constexpr Transform kStill{};
            const ShotState& kState = shots_[at];
            moves.push_back(kState.over.has_value() && kState.elapsed == 0.0 ? &motions_[kState.over->first] : &kStill);
            maskShares.assign(moves.size(), 0.0);
            if (const std::optional<std::size_t> kPlaying = shots_[at].playing;
                kPlaying.has_value() && !step.oneShot->added) {
                const double kShown = step.mask != nullptr && !step.mask->empty() ? step.mask->front() : 1.0;
                const Overlay kOverlay = overlayOf(at);
                maskShares[*kPlaying] = kOverlay.shot * kShown;
                maskShares.back() = kOverlay.over * kShown;
            }
            maskShares[0] = 1.0 - std::accumulate(maskShares.begin() + 1, maskShares.end(), 0.0);
            motions_[at] = blendedMotion(moves, maskShares);
            continue;
        }
        const bool kMasked = step.mask != nullptr && !step.mask->empty();
        if (kMasked) {
            maskShares = {step.mask->front(), 1.0 - step.mask->front()};
        }
        motions_[at] = blendedMotion(moves, kMasked ? maskShares : std::span<const double>{shares_[at]});
    }
    rootMotion_ = motions_.back();
}

void GraphInstance::runMachine(std::size_t step,
                               double delta,
                               std::span<const std::pair<std::size_t, std::uint64_t>> heard) {
    const CompiledGraph::Machine& machine = *graph_->steps()[step].machine;
    MachineState& state = machines_[step];
    for (std::size_t each = 0; each < state.sinceLeft.size(); ++each) {
        if (each != state.current) {
            state.sinceLeft[each] += std::abs(delta);
        }
    }
    if (state.move.has_value()) {
        state.elapsed += std::abs(delta);
        if (state.elapsed >= machine.moves[*state.move].duration) {
            state.move.reset();
            std::ranges::fill(state.held, MachineState::Held{});
        }
    }
    for (std::size_t hop = 0; hop < graph_->limits().maximumHops; ++hop) {
        // A transition under way is replaced only as its interruption
        // policy allows.
        const CompiledGraph::Move* under = state.move.has_value() ? &machine.moves[*state.move] : nullptr;
        if (under != nullptr && under->interruption == Interruption::None) {
            return;
        }
        std::optional<std::size_t> taken;
        const auto kFree = [&](const CompiledGraph::Move& move) {
            return state.sinceLeft[move.to] >= move.cooldown &&
                   (under == nullptr || under->interruption == Interruption::ByAny || move.priority > under->priority);
        };
        const std::optional<std::size_t> kTarget = targetOf(machine);
        const std::optional<std::size_t> kWay =
            kTarget.has_value() ? machine.ways[(state.current * machine.clips.size()) + *kTarget] : std::nullopt;
        if (kTarget == state.current) {
            return;
        }
        if (kWay.has_value()) {
            // The target stands for what the game would say; the clip still has its say.
            const CompiledGraph::Move& move = machine.moves[*kWay];
            if (!kFree(move) || !std::ranges::all_of(move.tests, [&](const CompiledGraph::Test& test) {
                    return std::holds_alternative<ParameterCondition>(test.condition) ||
                           std::holds_alternative<EventCondition>(test.condition) ||
                           holds(test, machine, state.current, heard);
                })) {
                return;
            }
            taken = kWay;
        }
        for (std::size_t at = 0; at < machine.moves.size() && !kWay.has_value(); ++at) {
            const CompiledGraph::Move& move = machine.moves[at];
            const bool kCandidate = (!move.from.has_value() || *move.from == state.current) &&
                                    move.to != state.current && kFree(move) &&
                                    (!taken.has_value() || move.priority > machine.moves[*taken].priority);
            if (kCandidate && std::ranges::all_of(move.tests, [&](const CompiledGraph::Test& test) {
                    return holds(test, machine, state.current, heard);
                })) {
                taken = at;
            }
        }
        if (!taken.has_value()) {
            return;
        }
        const CompiledGraph::Move& move = machine.moves[*taken];
        // It leaves what is on the screen: one broken off had not arrived.
        const double kArrived = under != nullptr ? eased(under->curve, state.elapsed / under->duration) : 1.0;
        for (double& share : state.leaving) {
            share *= 1.0 - kArrived;
        }
        for (MachineState::Held& each : state.held) {
            each.share *= 1.0 - kArrived;
        }
        state.leaving[state.current] += kArrived;
        state.sinceLeft[state.current] = 0.0;
        state.current = move.to;
        if (move.resetPhase) {
            hold(step, move.to);
            for (const std::size_t kClip : *machine.clips[move.to]) {
                restart(kClip, 0.0);
            }
        }
        if (move.duration > 0.0) {
            state.move = *taken;
            state.elapsed = 0.0;
            return;
        }
        // Instant: the next may follow from where this one arrived.
        state.move.reset();
    }
}

std::optional<std::size_t> GraphInstance::targetOf(const CompiledGraph::Machine& machine) const {
    if (!machine.target.has_value()) {
        return std::nullopt;
    }
    const double kNamed = values_[machine.target->value][0];
    return kNamed >= 1.0 && kNamed <= static_cast<double>(machine.clips.size())
               ? std::optional{static_cast<std::size_t>(kNamed) - 1}
               : std::nullopt;
}

bool GraphInstance::heardIn(std::uint64_t event,
                            const CompiledGraph::Machine& machine,
                            std::size_t state,
                            std::span<const std::pair<std::size_t, std::uint64_t>> heard) const {
    return std::ranges::contains(requests_, event) ||
           std::ranges::any_of(heard, [&](const std::pair<std::size_t, std::uint64_t>& each) {
               return each.second == event && std::ranges::contains(*machine.clips[state], each.first);
           });
}

std::size_t GraphInstance::leader(const CompiledGraph::Machine& machine, std::size_t state) const {
    // The clip that counts most in the state, the first of equals, whatever stands
    // over it.
    const std::vector<std::size_t>& clips = *machine.clips[state];
    std::size_t made = clips.front();
    for (const std::size_t kClip : clips) {
        if (beneath_[kClip] > beneath_[made]) {
            made = kClip;
        }
    }
    return made;
}

bool GraphInstance::holds(const CompiledGraph::Test& test,
                          const CompiledGraph::Machine& machine,
                          std::size_t state,
                          std::span<const std::pair<std::size_t, std::uint64_t>> heard) const {
    if (const auto* kCompared = std::get_if<ParameterCondition>(&test.condition)) {
        return compared(kCompared->comparison, values_[test.parameter.value][0], kCompared->value);
    }
    if (const auto* kEvent = std::get_if<EventCondition>(&test.condition)) {
        return heardIn(kEvent->event, machine, state, heard);
    }
    if (machine.clips[state]->empty()) {
        // A state with no clip has no phase to reach and nothing to finish.
        return false;
    }
    const std::size_t kLeader = leader(machine, state);
    const Clip& clip = graph_->steps()[kLeader].clip->clip();
    if (const auto* kPhase = std::get_if<PhaseCondition>(&test.condition)) {
        return playheads_[kLeader] / clip.duration >= kPhase->phase;
    }
    // Finished: a clip that does not loop, at the end it plays towards.
    return graph_->steps()[kLeader].loop == Loop::Clamp &&
           (speeds_[kLeader] >= 0.0 ? playheads_[kLeader] >= clip.duration : playheads_[kLeader] <= 0.0);
}

void PoseEvaluator::evaluate(const GraphInstance& instance, Pose& pose, std::span<const std::uint8_t> only) {
    const CompiledGraph& graph = instance.graph();
    RAWFRAME_CHECK(only.empty() || only.size() == graph.bindPose().bones.size(), "a subset of the graph's skeleton");
    const std::span<const CompiledGraph::Step> kSteps = graph.steps();
    poses_.resize(kSteps.size());
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const CompiledGraph::Step& step = kSteps[at];
        Pose& made = poses_[at];
        made = step.delta ? graph.unchangedPose() : graph.bindPose();
        if (instance.weights_[at] == 0.0) {
            continue;
        }
        if (step.clip.has_value()) {
            step.clip->sample(instance.playheads_[at], made, only);
            continue;
        }
        if (step.additive) {
            made = poses_[step.inputs.front()];
            for (std::size_t input = 1; input < step.inputs.size(); ++input) {
                const double kWeight = instance.shares_[at][input];
                if (kWeight > 0.0) {
                    addLayer(poses_[step.inputs[input]], kWeight, made, only);
                }
            }
            continue;
        }
        taken_.clear();
        for (const std::size_t kInput : step.inputs) {
            taken_.push_back(&poses_[kInput]);
        }
        GraphInstance::Overlay overlay;
        if (step.oneShot.has_value()) {
            overlay = instance.overlayOf(at);
            const GraphInstance::ShotState& state = instance.shots_[at];
            if (!state.playing.has_value()) {
                made = *taken_.front();
                continue;
            }
            const bool kAdded = step.oneShot->added;
            taken_ = {taken_.front(), taken_[*state.playing]};
            if (state.over.has_value()) {
                over_ = kAdded ? graph.unchangedPose() : graph.bindPose();
                kSteps[state.over->first].clip->sample(state.over->second, over_, only);
                taken_.push_back(&over_);
            } else {
                overlay.over = 0.0;
            }
            if (kAdded) {
                made = *taken_.front();
                for (std::size_t each = 1; each < taken_.size(); ++each) {
                    addLayer(*taken_[each], each == 1 ? overlay.shot : overlay.over, made, only, step.mask.get());
                }
                continue;
            }
        }
        // Weighted sums; each rotation first turned into the hemisphere of
        // the first, as q and -q are one rotation, then made unit. A mask
        // shares each bone by its weight instead.
        std::vector<double> shares = instance.shares_[at];
        for (std::size_t each = 0; step.machine.has_value() && each < step.inputs.size(); ++each) {
            const GraphInstance::MachineState& state = instance.machines_[at];
            if (state.move.has_value() && state.held[each].share > 0.0) {
                // Of what it was before it began anew, what was seen then.
                taken_.push_back(state.held[each].pose.get());
                shares.push_back(state.held[each].share * state.left);
                shares[each] = std::max(0.0, shares[each] - shares.back());
            }
        }
        for (std::size_t bone = 0; bone < made.bones.size(); ++bone) {
            if (!only.empty() && only[bone] == 0) {
                continue;
            }
            if (step.oneShot.has_value()) {
                const double kShown = step.mask != nullptr ? (*step.mask)[bone] : 1.0;
                shares = {1.0 - ((overlay.shot + overlay.over) * kShown), overlay.shot * kShown, overlay.over * kShown};
            } else if (step.mask != nullptr) {
                shares = {(*step.mask)[bone], 1.0 - (*step.mask)[bone]};
            }
            Transform sum{.translation = {}, .rotation = {0.0, 0.0, 0.0, 0.0}, .scale = {0.0, 0.0, 0.0}};
            const std::array<double, 4>* first = nullptr;
            for (std::size_t input = 0; input < taken_.size(); ++input) {
                const double kShare = shares[input];
                if (kShare == 0.0) {
                    continue;
                }
                const Transform& from = taken_[input]->bones[bone];
                if (first == nullptr) {
                    first = &from.rotation;
                }
                const double kDot = (from.rotation[0] * (*first)[0]) + (from.rotation[1] * (*first)[1]) +
                                    (from.rotation[2] * (*first)[2]) + (from.rotation[3] * (*first)[3]);
                const double kSign = kDot < 0.0 ? -kShare : kShare;
                for (std::size_t each = 0; each < 3; ++each) {
                    sum.translation[each] += kShare * from.translation[each];
                    sum.scale[each] += kShare * from.scale[each];
                }
                for (std::size_t each = 0; each < 4; ++each) {
                    sum.rotation[each] += kSign * from.rotation[each];
                }
            }
            sum.rotation = normalized(sum.rotation);
            made.bones[bone] = sum;
        }
    }
    pose = poses_.back();
}

void removeRootMotion(const CompiledGraph& graph, Pose& local) {
    const std::optional<RootMotionSource>& source = graph.rootMotion();
    if (!source.has_value()) {
        return;
    }
    RAWFRAME_CHECK(local.bones.size() == graph.bindPose().bones.size(), "a pose of the graph's skeleton");
    const Transform& bind = graph.bindPose().bones.front();
    Transform& root = local.bones.front();
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (source->translation[axis]) {
            root.translation[axis] = bind.translation[axis];
        }
    }
    root.rotation = normalized(multiplied(inverted(twistOf(*source, root.rotation, bind.rotation)), root.rotation));
}

void PoseEvaluator::evaluateProperties(const GraphInstance& instance, std::vector<std::optional<double>>& values) {
    const CompiledGraph& graph = instance.graph();
    const std::span<const CompiledGraph::Property> kProperties = graph.properties();
    values.assign(kProperties.size(), std::nullopt);
    // Each float field's weighed sum and total weight; each discrete one's
    // value and the weight it came with.
    std::vector<std::pair<double, double>>& sums = sums_;
    sums.assign(kProperties.size(), {0.0, 0.0});
    const std::span<const CompiledGraph::Step> kSteps = graph.steps();
    for (std::size_t at = 0; at < kSteps.size(); ++at) {
        const double kWeight = instance.weights_[at];
        if (!(kWeight > 0.0)) {
            continue;
        }
        if (kSteps[at].propertyTracks == nullptr) {
            continue;
        }
        for (const auto& [kTrack, kProperty] : *kSteps[at].propertyTracks) {
            const Clip& clip = kSteps[at].clip->clip();
            const double kValue = sampleTrack(clip, clip.tracks[kTrack], instance.playheads_[at])[0];
            auto& [sum, total] = sums[kProperty];
            if (kProperties[kProperty].channel == Channel::Discrete) {
                if (kWeight > total) {
                    sum = kValue;
                    total = kWeight;
                }
                continue;
            }
            sum += kWeight * kValue;
            total += kWeight;
        }
    }
    for (std::size_t at = 0; at < kProperties.size(); ++at) {
        const auto [kSum, kTotal] = sums[at];
        if (kTotal > 0.0) {
            values[at] = kProperties[at].channel == Channel::Discrete ? kSum : kSum / kTotal;
        }
    }
}

} // namespace rawframe::animation
