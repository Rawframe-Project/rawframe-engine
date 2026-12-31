// The one-shot node: its document, and how an instance plays it.

#include "graph_parts.h"
#include "rawframe/animation/instance.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace rawframe::animation {

using document::Value;

namespace {

constexpr std::array<std::string_view, 2> kCurves{"linear", "cubic_in_out"};

bool isInt(const Graph& graph, std::uint64_t id) {
    const Parameter* kParameter = parameterOf(graph, id);
    return kParameter != nullptr && kParameter->type == ParameterType::Int;
}

std::optional<std::uint64_t> referenceOf(const Value* value) {
    return value != nullptr && hasMembers(*value, {"parameter"}) ? bits64Of(value->find("parameter")) : std::nullopt;
}

Value referenceValue(std::uint64_t id) {
    Value made = Value::object();
    made.add("parameter", hexValue(id));
    return made;
}

} // namespace

Value oneShotParams(const OneShotNode& node) {
    Value made = Value::object();
    if (node.curve != BlendCurve::Linear) {
        made.add("curve", Value::string(std::string{kCurves[static_cast<std::size_t>(node.curve)]}));
    }
    if (node.fadeIn != 0.0) {
        made.add("fadeIn", Value::real(node.fadeIn));
    }
    if (node.fadeOut != 0.0) {
        made.add("fadeOut", Value::real(node.fadeOut));
    }
    if (node.mask.has_value()) {
        made.add("mask", Value::string(hexOf(*node.mask)));
    }
    made.add("trigger", referenceValue(node.trigger));
    if (const auto* kPlace = std::get_if<std::int64_t>(&node.which)) {
        if (*kPlace != 1) {
            made.add("which", Value::integer(*kPlace));
        }
    } else {
        made.add("which", referenceValue(std::get<ParameterRef>(node.which).parameter));
    }
    return made;
}

Value oneShotInputs(const OneShotNode& node) {
    // The base among the shots, all in name order.
    Value made = Value::object();
    bool based = false;
    for (const State& shot : node.shots) {
        if (!based && std::string_view{"base"} < shot.name) {
            made.add("base", connectionValue(node.base));
            based = true;
        }
        made.add(shot.name, connectionValue(shot.from));
    }
    if (!based) {
        made.add("base", connectionValue(node.base));
    }
    return made;
}

result::Result<OneShotNode> oneShotOf(const Value& params, const Value& inputs) {
    const Value* const kCurve = params.find("curve");
    const Value* const kFadeIn = params.find("fadeIn");
    const Value* const kFadeOut = params.find("fadeOut");
    const Value* const kMask = params.find("mask");
    const Value* const kWhich = params.find("which");
    const std::array<const Value*, 5> kOptional = {kCurve, kFadeIn, kFadeOut, kMask, kWhich};
    const auto kGiven = static_cast<std::size_t>(std::ranges::count_if(kOptional, [](const Value* each) {
        return each != nullptr;
    }));
    const std::optional<std::uint64_t> kTrigger = referenceOf(params.find("trigger"));
    const std::optional<std::size_t> kNamed =
        kCurve != nullptr ? placeOf(kCurves, kCurve) : std::optional<std::size_t>{0};
    const std::optional<double> kIn = kFadeIn != nullptr ? numberOf(kFadeIn) : std::optional{0.0};
    const std::optional<double> kOut = kFadeOut != nullptr ? numberOf(kFadeOut) : std::optional{0.0};
    const std::optional<std::uint64_t> kChosen = referenceOf(kWhich);
    const std::optional<std::int64_t> kPlace = kWhich != nullptr ? kWhich->integer() : std::optional<std::int64_t>{1};
    if (params.names().size() != kGiven + 1 || !kTrigger.has_value() || !kNamed.has_value() || !kIn.has_value() ||
        !kOut.has_value() || (!kChosen.has_value() && !kPlace.has_value())) {
        return graphInvalid("a one-shot node's params are its trigger, a parameter, and optionally which shot, a whole "
                            "number or a parameter, a mask, two fades, and a curve");
    }
    OneShotNode made{.trigger = *kTrigger, .fadeIn = *kIn, .fadeOut = *kOut, .curve = static_cast<BlendCurve>(*kNamed)};
    if (kChosen.has_value()) {
        made.which = ParameterRef{*kChosen};
    } else {
        made.which = *kPlace;
    }
    if (kMask != nullptr) {
        made.mask = bits128Of(kMask);
        if (!made.mask.has_value()) {
            return graphInvalid("a one-shot node's mask is 32 hex digits");
        }
    }
    bool based = false;
    for (std::size_t at = 0; at < inputs.names().size(); ++at) {
        std::optional<Connection> from = connectionOf(inputs.items()[at]);
        if (!from.has_value()) {
            return graphInvalid("a one-shot node's inputs are connections");
        }
        if (inputs.names()[at] == "base") {
            made.base = std::move(*from);
            based = true;
        } else {
            made.shots.push_back(State{.name = inputs.names()[at], .from = std::move(*from)});
        }
    }
    if (!based) {
        return graphInvalid("a one-shot node plays over its base");
    }
    return made;
}

result::Status oneShotInForm(const Graph& graph, const OneShotNode& node, const GraphLimits& limits) {
    if (node.shots.empty()) {
        return graphInvalid("a one-shot node has a shot");
    }
    if (node.shots.size() >= limits.maximumInputs) {
        return graphOverLimit("a one-shot node has more inputs than its limit");
    }
    for (std::size_t at = 0; at < node.shots.size(); ++at) {
        const std::string& name = node.shots[at].name;
        if (!machineName(name) || name == "base" || (at > 0 && !(node.shots[at - 1].name < name))) {
            return graphInvalid("a one-shot node's shots are machine names other than base, in order");
        }
        // Its playhead is the node's to start and to hold.
        const std::uint64_t kNode = node.shots[at].from.node;
        const auto kFound = std::ranges::find(graph.nodes, kNode, &GraphNode::id);
        if (kFound != graph.nodes.end() && !std::holds_alternative<ClipNode>(kFound->node) &&
            !std::holds_alternative<QuarantinedNode>(kFound->node)) {
            return graphInvalid("a shot is a clip node");
        }
    }
    const auto* const kPlace = std::get_if<std::int64_t>(&node.which);
    const auto* const kChosen = std::get_if<ParameterRef>(&node.which);
    if (!isInt(graph, node.trigger) || (kChosen != nullptr && !namesOneOrNone(graph, kChosen->parameter)) ||
        (kPlace != nullptr && (*kPlace < 1 || static_cast<std::size_t>(*kPlace) > node.shots.size()))) {
        return graphInvalid("a one-shot node's trigger is an int parameter, and which shot is another that may be 0, "
                            "for none, or the number of one of them from 1");
    }
    if (node.mask == base::Bits128{} || !std::isfinite(node.fadeIn) || node.fadeIn < 0.0 ||
        !std::isfinite(node.fadeOut) || node.fadeOut < 0.0) {
        return graphInvalid("a one-shot node's mask is a mask's, and its fades are seconds of nought or more");
    }
    return {};
}

double GraphInstance::shotLeft(std::size_t clip) const {
    const CompiledGraph::Step& step = graph_->steps()[clip];
    const double kSpeed = step.speedParameter.has_value() ? values_[step.speedParameter->value][0] : step.speed;
    const double kWay = kSpeed < 0.0 ? playheads_[clip] : step.clip->clip().duration - playheads_[clip];
    return kSpeed == 0.0 ? std::numeric_limits<double>::infinity() : kWay / std::abs(kSpeed);
}

GraphInstance::Overlay GraphInstance::overlayOf(std::size_t step) const {
    const CompiledGraph::Step& node = graph_->steps()[step];
    const ShotState& state = shots_[step];
    if (!state.playing.has_value()) {
        return {};
    }
    const CompiledGraph::OneShot& shot = *node.oneShot;
    const double kIn = shot.fadeIn > 0.0 ? eased(shot.curve, state.elapsed / shot.fadeIn) : 1.0;
    double out = shot.fadeOut > 0.0 ? eased(shot.curve, shotLeft(node.inputs[*state.playing]) / shot.fadeOut) : 1.0;
    if (state.stopping.has_value()) {
        out = std::min(out, shot.fadeOut > 0.0 ? eased(shot.curve, 1.0 - (*state.stopping / shot.fadeOut)) : 0.0);
    }
    return {.shot = kIn * out, .over = (1.0 - kIn) * out * state.overWeight};
}

void GraphInstance::runShot(std::size_t step, double delta) {
    const CompiledGraph::Step& node = graph_->steps()[step];
    const CompiledGraph::OneShot& shot = *node.oneShot;
    ShotState& state = shots_[step];
    if (state.playing.has_value()) {
        state.elapsed += std::abs(delta);
        if (state.stopping.has_value()) {
            *state.stopping += std::abs(delta);
        }
    }
    const double kPulled = values_[shot.trigger.value][0];
    const bool kFired = state.pulled.has_value() && kPulled > *state.pulled;
    state.pulled = kPulled;
    const double kWhich = shot.whichParameter.has_value() ? values_[shot.whichParameter->value][0] : shot.which;
    // Its number is its place among the inputs, whose first is the base.
    if (kFired && kWhich >= 1.0 && kWhich < static_cast<double>(node.inputs.size())) {
        const Overlay kWas = overlayOf(step);
        state.over.reset();
        if (state.playing.has_value() && shot.fadeIn > 0.0) {
            const std::size_t kClip = node.inputs[*state.playing];
            state.over = std::pair{kClip, playheads_[kClip]};
        }
        state.overWeight = state.over.has_value() ? kWas.shot + kWas.over : 0.0;
        state.playing = static_cast<std::size_t>(kWhich);
        state.elapsed = 0.0;
        state.stopping.reset();
        const std::size_t kClip = node.inputs[*state.playing];
        const CompiledGraph::Step& clip = graph_->steps()[kClip];
        const double kSpeed = clip.speedParameter.has_value() ? values_[clip.speedParameter->value][0] : clip.speed;
        restart(kClip, kSpeed < 0.0 ? clip.clip->clip().duration : 0.0);
        return;
    }
    if (!state.playing.has_value()) {
        return;
    }
    if (kFired && !state.stopping.has_value()) {
        state.stopping = 0.0;
    }
    const std::size_t kClip = node.inputs[*state.playing];
    if (shotLeft(kClip) <= 0.0 || (state.stopping.has_value() && *state.stopping >= shot.fadeOut)) {
        restart(kClip, 0.0);
        state.playing.reset();
        state.over.reset();
        state.stopping.reset();
    } else if (state.elapsed >= shot.fadeIn) {
        state.over.reset();
    }
}

std::optional<ShotView> GraphInstance::shot(std::size_t step) const {
    if (!graph_->steps()[step].oneShot.has_value()) {
        return std::nullopt;
    }
    const ShotState& state = shots_[step];
    if (!state.playing.has_value()) {
        return ShotView{};
    }
    const std::size_t kClip = graph_->steps()[step].inputs[*state.playing];
    return ShotView{.playing = true,
                    .shot = *state.playing,
                    .progress = playheads_[kClip] / graph_->steps()[kClip].clip->clip().duration,
                    .weight = overlayOf(step).shot};
}

} // namespace rawframe::animation
