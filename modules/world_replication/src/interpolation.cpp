#include "interpolation.h"

#include "rawframe/world/jumps.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace rawframe::world_replication {

namespace {

/// How much later than the rest a state may come, in ticks, before the server is
/// taken to have paused.
constexpr double kLatest = 6;

double perNanosecond(std::uint64_t ticks, std::uint64_t seconds) noexcept {
    return seconds == 0 ? 0 : static_cast<double>(ticks) / (static_cast<double>(seconds) * 1e9);
}

std::optional<std::vector<std::byte>> kept(std::optional<std::span<const std::byte>> value) {
    return value.has_value() ? std::optional{std::vector<std::byte>{value->begin(), value->end()}} : std::nullopt;
}

std::optional<std::span<const std::byte>> viewed(const std::optional<std::vector<std::byte>>& value) {
    return value.has_value() ? std::optional{std::span<const std::byte>{*value}} : std::nullopt;
}

/// Where the count of jumps is in the table, if it is among those `shown`.
std::optional<std::size_t> jumpsIn(std::span<const ComponentCodec> table, const std::vector<bool>& shown) {
    const auto kFound = std::ranges::find(table, world::Jumps::kComponentTypeId, &ComponentCodec::component);
    const auto kAt = static_cast<std::size_t>(kFound - table.begin());
    return kFound != table.end() && shown[kAt] ? std::optional{kAt} : std::nullopt;
}

/// Takes all of one entity's components out of a map by ID and table index.
/// Not up to the next ID: a server may name the last there is.
template <typename Values> void eraseEntity(Values& values, std::uint32_t net) {
    values.erase(values.lower_bound({net, 0}), values.upper_bound({net, std::numeric_limits<std::size_t>::max()}));
}

} // namespace

void blendFields(const ComponentCodec& codec,
                 std::span<const std::byte> earlier,
                 std::span<const std::byte> later,
                 double fraction,
                 std::vector<std::byte>& into) {
    into.assign(earlier.begin(), earlier.end());
    for (const WireField& field : codec.fields) {
        if (field.kind == WireKind::F32) {
            float from = 0;
            float to = 0;
            std::memcpy(&from, earlier.data() + field.offset, sizeof from);
            std::memcpy(&to, later.data() + field.offset, sizeof to);
            const auto kValue = static_cast<float>(from + ((static_cast<double>(to) - from) * fraction));
            std::memcpy(into.data() + field.offset, &kValue, sizeof kValue);
        } else if (field.kind == WireKind::F64) {
            double from = 0;
            double to = 0;
            std::memcpy(&from, earlier.data() + field.offset, sizeof from);
            std::memcpy(&to, later.data() + field.offset, sizeof to);
            const double kValue = from + ((to - from) * fraction);
            std::memcpy(into.data() + field.offset, &kValue, sizeof kValue);
        }
    }
}

void takeOff(world::World& world, world::EntityHandle entity, schema::ComponentRuntimeId component) {
    if (world.hasErased(entity, component)) {
        static_cast<void>(world.removeErased(entity, component));
    }
}

Interpolation::Interpolation(const InterpolationSettings& settings,
                             std::span<const ComponentCodec> table,
                             std::vector<bool> interpolated)
    : settings_(settings), table_(table.begin(), table.end()), interpolated_(std::move(interpolated)),
      jumps_(jumpsIn(table_, interpolated_)) {
}

void Interpolation::admitted(std::uint64_t ticks, std::uint64_t seconds) noexcept {
    clock_.admitted(perNanosecond(ticks, seconds));
}

void Interpolation::heard(std::uint64_t serverTick) {
    clock_.heard(serverTick, settings_.clock->now().nanoseconds, kLatest);
}

void Interpolation::sample(std::uint32_t net,
                           std::size_t component,
                           std::uint64_t tick,
                           std::optional<std::span<const std::byte>> value,
                           std::uint64_t waited) {
    Ticks& heard = heard_.try_emplace(net, Ticks{.first = tick}).first->second;
    if (tick > heard.later) {
        heard.earlier = std::exchange(heard.later, tick);
    }
    std::deque<State>& states = states_[{net, component}];
    // States arrive in tick order but for loss and reordering; one older
    // than the newest kept was already passed over.
    if (!states.empty() && states.back().tick >= tick) {
        // What the server says takes the place of what was worked out for its
        // tick, or earlier in the same turn.
        if (states.back().tick == tick) {
            states.back().value = kept(value);
            moving_.try_emplace({net, component}, &states);
        }
        return;
    }
    // The component comes with an entity's first jump, unless it had it from
    // its beginning.
    const bool kRose =
        component == jumps_ && value.has_value() &&
        (states.empty() ? tick > heard.first
                        : !states.back().value.has_value() || !std::ranges::equal(*states.back().value, *value));
    std::optional<double> until;
    if (waited > 0 && !states.empty()) {
        // The entity's state before this one, of whichever value.
        const std::uint64_t kAfter = tick == heard.later ? heard.earlier : tick;
        heard.late.tell(tick, waited, kAfter, settings_.delay);
        until = LateStates::setsOut(tick, std::min(waited, tick - kAfter), settings_.delay);
    }
    states.push_back(State{.tick = tick,
                           .before = tick == heard.later ? heard.earlier : 0,
                           .until = until,
                           .rose = kRose,
                           .value = kept(value)});
    while (states.size() > settings_.samples) {
        states.pop_front();
    }
    moving_.try_emplace({net, component}, &states);
}

std::optional<std::span<const std::byte>> Interpolation::newest(std::uint32_t net,
                                                                std::size_t component) const noexcept {
    const auto kStates = states_.find({net, component});
    return kStates == states_.end() || kStates->second.empty() ? std::nullopt : viewed(kStates->second.back().value);
}

void Interpolation::wake(std::uint32_t net, std::size_t component) {
    if (const auto kStates = states_.find({net, component}); kStates != states_.end()) {
        moving_.try_emplace(kStates->first, &kStates->second);
    }
}

void Interpolation::retire(std::uint32_t net) {
    eraseEntity(moving_, net);
    eraseEntity(states_, net);
    heard_.erase(net);
}

void Interpolation::reset() noexcept {
    clock_.reset();
    moving_.clear();
    states_.clear();
    heard_.clear();
}

void Interpolation::show(world::World& world,
                         const std::map<std::uint32_t, world::EntityHandle>& mirrored,
                         std::span<const schema::ComponentRuntimeId> table) {
    const std::optional<double> kShown =
        clock_.advance(settings_.clock->now().nanoseconds, static_cast<double>(settings_.delay), 0);
    if (!kShown.has_value()) {
        return;
    }
    // The walked entity, and its own moment.
    std::optional<std::uint32_t> walked;
    double at = *kShown;
    // The walked entity's count of jumps, and whether it rose after one tick
    // and up to another.
    std::optional<std::uint32_t> counted;
    const std::deque<State>* counts = nullptr;
    const auto kJumped = [&](std::uint32_t net, std::uint64_t after, std::uint64_t upTo) {
        if (jumps_.has_value() && counted != net) {
            counted = net;
            const auto kFound = states_.find({net, *jumps_});
            counts = kFound != states_.end() ? &kFound->second : nullptr;
        }
        return counts != nullptr && std::ranges::any_of(*counts, [&](const State& each) {
                   return each.rose && each.tick > after && each.tick <= upTo;
               });
    };
    std::erase_if(moving_, [&](const auto& moving) {
        const auto& [key, kStates] = moving;
        std::deque<State>& states = *kStates;
        const auto entity = mirrored.find(key.first);
        if (entity == mirrored.end()) {
            return false;
        }
        if (walked != key.first) {
            walked = key.first;
            at = heard_.at(key.first).late.momentOf(*kShown, settings_.delay);
        }
        const schema::ComponentRuntimeId kComponent = table[key.second];
        const ComponentCodec& codec = table_[key.second];
        // Later still than it counts as come: it goes to such a state from where
        // it is now.
        for (State& each : states) {
            if (each.until.has_value() && !std::exchange(each.placed, true)) {
                each.until = std::min(std::max(*each.until, at), static_cast<double>(each.tick) - 1);
            }
        }
        // The newest state at or before the moment, and the one after it.
        std::size_t earlier = 0;
        while (earlier + 1 < states.size() && static_cast<double>(states[earlier + 1].tick) <= at) {
            ++earlier;
        }
        // What is older than that is never shown again.
        states.erase(states.begin(), states.begin() + static_cast<std::ptrdiff_t>(earlier));
        const State& from = states.front();
        // A component that came later than its entity comes at its moment, as
        // every later state of it does: the count of jumps would else tell of
        // the first before the pose is there.
        if (static_cast<double>(from.tick) > at && from.tick > heard_.at(key.first).first &&
            !world.hasErased(entity->second, kComponent)) {
            return false;
        }
        const bool kRests = states.size() == 1 && static_cast<double>(from.tick) <= at;
        if (!from.value.has_value()) {
            // Gone from this state's moment on; one that is given back comes at
            // its own.
            if (static_cast<double>(from.tick) <= at) {
                takeOff(world, entity->second, kComponent);
            }
            return kRests;
        }
        if (states.size() == 1 || static_cast<double>(from.tick) > at || !states[1].value.has_value()) {
            // Past the newest, before the first, or until it is gone: that state
            // as it is.
            shown_ = *from.value;
            ++statistics_.newest;
        } else {
            const State& to = states[1];
            const std::uint64_t kSince = to.until.has_value() ? from.tick : std::max(from.tick, to.before);
            const double kStart =
                to.until.value_or(std::max(static_cast<double>(kSince),
                                           static_cast<double>(to.tick) - static_cast<double>(settings_.maximumSpan)));
            // An entity that jumped is where it was until it is there.
            const double kFraction = at <= kStart || kJumped(key.first, kSince, to.tick)
                                         ? 0
                                         : (at - kStart) / (static_cast<double>(to.tick) - kStart);
            blendFields(codec, *from.value, *to.value, std::clamp(kFraction, 0.0, 1.0), shown_);
            ++statistics_.blended;
            statistics_.late += at < *kShown ? 1 : 0;
        }
        if (void* const kInto = world.writeErased(entity->second, kComponent); kInto != nullptr) {
            std::memcpy(kInto, shown_.data(), codec.size);
            return kRests;
        }
        // One that found no room is tried again.
        return world.insertErased(entity->second, kComponent, shown_.data()).has_value() && kRests;
    });
}

TickBlend::TickBlend(const TickBlendSettings& settings,
                     std::span<const ComponentCodec> table,
                     std::vector<bool> blended)
    : settings_(settings), table_(table.begin(), table.end()), blended_(std::move(blended)),
      jumps_(jumpsIn(table_, blended_)) {
}

void TickBlend::admitted(std::uint64_t ticks, std::uint64_t seconds) noexcept {
    heardOf_.clock.admitted(perNanosecond(ticks, seconds));
    predictedOf_.clock.admitted(perNanosecond(ticks, seconds));
}

void TickBlend::heard(std::uint64_t serverTick) {
    heardOf_.clock.heard(serverTick, settings_.clock->now().nanoseconds, kLatest);
}

void TickBlend::sample(std::uint32_t net,
                       std::size_t component,
                       std::uint64_t tick,
                       std::optional<std::span<const std::byte>> value,
                       Kind kind) {
    if (kind == Kind::Corrected) {
        correct(net, component, tick, value);
        return;
    }
    Side& side = sideOf(kind);
    if (kind == Kind::Predicted && tick > side.newest) {
        // Its input was moved ahead, or it had no player for a while.
        if (side.newest != 0) {
            side.clock.skip(tick - side.newest - 1);
        }
        side.newest = tick;
        side.clock.heard(tick, settings_.clock->now().nanoseconds, kLatest);
    }
    // What an entity came with is shown at once. What it is given later waits
    // like the rest, to be shown with what came beside it.
    const auto kMoments = moments_.find(net);
    const std::optional<Moment>* const kMoment =
        kMoments == moments_.end() ? nullptr
                                   : &(kind == Kind::Heard ? kMoments->second.heard : kMoments->second.predicted);
    if (kMoment != nullptr && kMoment->has_value() && tick > (*kMoment)->firstTick) {
        // It is there a tick after its own at the earliest.
        side.through = std::max(side.through, static_cast<double>(tick + 1));
        side.waiting.push_back(Waiting{.net = net, .component = component, .tick = tick, .value = kept(value)});
        return;
    }
    take(net, component, tick, value, kind, side.clock.shown().value_or(0));
}

void TickBlend::correct(std::uint32_t net,
                        std::size_t component,
                        std::uint64_t tick,
                        std::optional<std::span<const std::byte>> value) {
    const auto [kAt, kNew] = held_.try_emplace({net, component});
    Held& held = kAt->second;
    // The rest of the entity stays on its way, unless this says it jumped.
    if (component == jumps_ && !kNew && value.has_value() && !std::ranges::equal(held.later, *value)) {
        if (std::optional<Moment>& moment = moments_[net].predicted; moment.has_value()) {
            moment->jumped = true;
        }
    }
    held.blending = false;
    held.predicted = true;
    held.earlier.clear();
    held.take(value);
    held.laterTick = tick;
    moving_.try_emplace({net, component}, &held);
    ++shownAtOnce_;
    // What waits for this tick is what it is now.
    for (Waiting& each : predictedOf_.waiting) {
        if (each.net == net && each.component == component && each.tick == tick) {
            each.value = kept(value);
        }
    }
}

void TickBlend::release(Kind kind, std::int64_t now) {
    // Told to a thousandth of a tick, so one just come is not kept a turn for
    // the last bit of a sum.
    constexpr double kJust = 1e-3;
    Side& side = sideOf(kind);
    const double kAt = side.clock.advance(now, std::min(side.clock.spread(), 1.0), side.through)
                           .value_or(std::numeric_limits<double>::max());
    while (!side.waiting.empty() && static_cast<double>(side.waiting.front().tick) <= kAt + kJust) {
        const Waiting kNext = std::move(side.waiting.front());
        side.waiting.pop_front();
        take(kNext.net, kNext.component, kNext.tick, kNext.value, kind, std::min(static_cast<double>(kNext.tick), kAt));
    }
}

void TickBlend::take(std::uint32_t net,
                     std::size_t component,
                     std::uint64_t tick,
                     std::optional<std::span<const std::byte>> value,
                     Kind kind,
                     double at) {
    const auto [kAt, kNew] = held_.try_emplace({net, component});
    Held& held = kAt->second;
    if (!kNew && tick < held.laterTick) {
        return;
    }
    moving_.try_emplace({net, component}, &held);
    // The entity's moment, which its first component of a new state moves on.
    Moments& moments = moments_[net];
    held.predicted = kind != Kind::Heard;
    std::optional<Moment>& moment = held.predicted ? moments.predicted : moments.heard;
    if (!moment.has_value() || tick > moment->laterTick) {
        // Further apart than the span, after a rest the server sent nothing
        // for or a long silence: over the last tick alone, so what starts
        // moving again is a tick late like the rest, and what jumped far
        // is there a tick on, not slid towards for long.
        const bool kNear = moment.has_value() && tick - moment->laterTick <= settings_.maximumSpan;
        moment = Moment{.firstTick = moment.has_value() ? moment->firstTick : tick,
                        .earlierTick = kNear ? moment->laterTick : tick - std::min<std::uint64_t>(tick, 1),
                        .laterTick = tick,
                        .at = at};
        Side& side = sideOf(kind);
        side.through = std::max(side.through, static_cast<double>(tick + (tick - moment->earlierTick)));
    }
    // What jumped is shown there at once, with all that came in that state.
    if (component == jumps_ && value.has_value() &&
        (kNew ? tick > moment->firstTick : !std::ranges::equal(held.later, *value))) {
        moment->jumped = true;
    }
    if (!kNew && tick == held.laterTick) {
        // The same tick again: what it is now, on the same blend.
        held.take(value);
        return;
    }
    // The first is shown at once, never slid towards: a respawned thing does
    // not glide there. So is one that is given back.
    held.blending = !kNew && !held.gone && sideOf(kind).clock.shown().has_value();
    if (held.blending) {
        held.earlier = std::move(held.later);
    } else {
        ++shownAtOnce_;
    }
    held.take(value);
    held.laterTick = tick;
}

std::optional<std::optional<std::span<const std::byte>>> TickBlend::newest(std::uint32_t net,
                                                                           std::size_t component) const noexcept {
    for (const Side* side : {&predictedOf_, &heardOf_}) {
        const auto kWaits =
            std::ranges::find_if(side->waiting.rbegin(), side->waiting.rend(), [&](const Waiting& each) {
                return each.net == net && each.component == component;
            });
        if (kWaits != side->waiting.rend()) {
            return std::optional<std::optional<std::span<const std::byte>>>{std::in_place, viewed(kWaits->value)};
        }
    }
    const auto kHeld = held_.find({net, component});
    if (kHeld == held_.end()) {
        return std::nullopt;
    }
    return std::optional<std::optional<std::span<const std::byte>>>{
        std::in_place,
        kHeld->second.gone ? std::nullopt : std::optional{std::span<const std::byte>{kHeld->second.later}}};
}

void TickBlend::wake(std::uint32_t net, std::size_t component) {
    if (const auto kHeld = held_.find({net, component}); kHeld != held_.end()) {
        moving_.try_emplace(kHeld->first, &kHeld->second);
    }
}

void TickBlend::retire(std::uint32_t net) {
    for (Side* side : {&heardOf_, &predictedOf_}) {
        std::erase_if(side->waiting, [net](const Waiting& each) {
            return each.net == net;
        });
    }
    eraseEntity(moving_, net);
    eraseEntity(held_, net);
    moments_.erase(net);
}

void TickBlend::reset() noexcept {
    for (Side* side : {&heardOf_, &predictedOf_}) {
        side->clock.reset();
        side->newest = 0;
        side->through = 0;
        side->waiting.clear();
    }
    moving_.clear();
    held_.clear();
    moments_.clear();
}

void TickBlend::show(world::World& world,
                     const std::map<std::uint32_t, world::EntityHandle>& mirrored,
                     std::span<const schema::ComponentRuntimeId> table) {
    const std::int64_t kNow = settings_.clock->now().nanoseconds;
    release(Kind::Heard, kNow);
    release(Kind::Predicted, kNow);
    std::erase_if(moving_, [&](const auto& moving) {
        const auto& [key, kHeld] = moving;
        Held& held = *kHeld;
        const auto entity = mirrored.find(key.first);
        if (entity == mirrored.end()) {
            return false;
        }
        const ComponentCodec& codec = table_[key.second];
        std::span<const std::byte> value = held.later;
        if (held.blending) {
            // A tick late: the earlier at the newest state's moment, that
            // state once the ticks between them have passed again. What did
            // not change in it is already as it was.
            // Each held value's entity has its moments.
            const Moments& kMoments = moments_.at(key.first);
            const Moment& kMoment = held.predicted ? *kMoments.predicted : *kMoments.heard;
            const double kShown = (held.predicted ? predictedOf_ : heardOf_).clock.shown().value_or(0);
            const double kLength = static_cast<double>(kMoment.laterTick - kMoment.earlierTick);
            const double kFraction =
                held.laterTick < kMoment.laterTick || kMoment.jumped ? 1 : (kShown - kMoment.at) / kLength;
            // But for the last bit of a sum.
            if (kFraction >= 1 - 1e-6) {
                held.blending = false;
                held.earlier.clear();
            } else if (held.gone) {
                value = held.earlier;
            } else {
                blendFields(codec, held.earlier, held.later, std::max(kFraction, 0.0), shown_);
                value = shown_;
                ++shownBlended_;
            }
        }
        if (held.gone && !held.blending) {
            takeOff(world, entity->second, table[key.second]);
            return true;
        }
        void* const kInto = world.writeErased(entity->second, table[key.second]);
        if (kInto != nullptr) {
            std::memcpy(kInto, value.data(), codec.size);
            return !held.blending;
        }
        // Not yet on the mirror: inserted from a copy the World may take. One
        // that found no room is tried again.
        if (value.data() != shown_.data()) {
            shown_.assign(value.begin(), value.end());
        }
        return world.insertErased(entity->second, table[key.second], shown_.data()).has_value() && !held.blending;
    });
}

} // namespace rawframe::world_replication
