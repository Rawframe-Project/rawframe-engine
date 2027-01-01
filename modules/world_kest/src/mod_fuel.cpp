#include "rawframe/world_kest/mod_fuel.h"

#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <limits>
#include <span>
#include <string>
#include <utility>

namespace rawframe::world_kest {

namespace {

constexpr std::uint32_t kVersion = 1;
/// What a mod's flags say.
constexpr std::uint8_t kAsked = 1;
constexpr std::uint8_t kSpent = 2;
constexpr std::uint8_t kAside = 4;

std::unexpected<result::Error> malformed(std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::DataLoss, kWorldKestDomain, code(WorldKestError::ModFuelMalformed), why)
            .error()};
}

} // namespace

std::uint64_t SharedFuel::left(std::uint64_t tick) noexcept {
    // For good, with the row that did it.
    if (state_.aside) {
        return 0;
    }
    if (state_.tick != tick) {
        const bool kInARow = state_.tick.has_value() && left_ == 0 && *state_.tick + 1 == tick;
        const std::uint32_t kMost = std::numeric_limits<std::uint32_t>::max();
        state_.row = !kInARow ? 0 : state_.row == kMost ? kMost : state_.row + 1;
        state_.aside = mostSpent_ != 0 && state_.row >= mostSpent_;
        state_.tick = tick;
        left_ = perTick_;
    }
    return state_.aside ? 0 : left_;
}

void SharedFuel::take(std::uint64_t steps) noexcept {
    left_ -= std::min(left_, steps);
}

result::Error SharedFuel::told(result::Error error) const {
    return left_ != 0 ? std::move(error) : std::move(error).withContext("mod_steps_a_tick", std::to_string(perTick_));
}

SharedFuel::State SharedFuel::state() const noexcept {
    State made = state_;
    made.spent = made.tick.has_value() && left_ == 0;
    return made;
}

void SharedFuel::restore(const State& state) noexcept {
    state_ = state;
    left_ = state.spent ? 0 : perTick_;
}

void ModFuelPart::add(std::string mod, std::shared_ptr<SharedFuel> fuel) {
    mods_.push_back({.name = std::move(mod), .fuel = std::move(fuel)});
}

std::uint64_t ModFuelPart::perTick() const noexcept {
    std::uint64_t most = 0;
    for (const Mod& mod : mods_) {
        most = std::max(most, mod.fuel->perTick());
    }
    return most;
}

void ModFuelPart::tellAside(const std::function<void(std::string_view mod, std::uint32_t ticks)>& tell) {
    for (Mod& mod : mods_) {
        if (mod.fuel->aside() && !mod.told) {
            tell(mod.name, mod.fuel->state().row);
        }
        mod.told = mod.fuel->aside();
    }
}

base::Bits128 ModFuelPart::partIdentity() const noexcept {
    return base::parseBits128Hex("225cf05db48feee8c613d20735b7c4cc").value;
}

std::string_view ModFuelPart::partName() const noexcept {
    return "rawframe.world_kest.mod_fuel";
}

result::Status ModFuelPart::capturePart(const world::World&, world_snapshot::PartWriter& into) const {
    into.u32(kVersion);
    into.u32(static_cast<std::uint32_t>(mods_.size()));
    for (const Mod& mod : mods_) {
        const SharedFuel::State kState = mod.fuel->state();
        into.u32(static_cast<std::uint32_t>(mod.name.size()));
        into.bytes(std::as_bytes(std::span{mod.name}));
        into.u8(static_cast<std::uint8_t>((kState.tick.has_value() ? kAsked : 0) | (kState.spent ? kSpent : 0) |
                                          (kState.aside ? kAside : 0)));
        into.u32(kState.row);
        into.u64(kState.tick.value_or(0));
    }
    return {};
}

result::Result<bool> ModFuelPart::restorePart(const world::World&, world_snapshot::PartReader& from) {
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    if (!from.u32(version)) {
        return malformed("the state of the mods' fuel ends early");
    }
    if (version != kVersion) {
        return false;
    }
    if (!from.u32(count)) {
        return malformed("the state of the mods' fuel ends early");
    }
    if (count != mods_.size()) {
        return false;
    }
    std::vector<SharedFuel::State> states;
    states.reserve(mods_.size());
    for (const Mod& mod : mods_) {
        std::uint32_t length = 0;
        std::span<const std::byte> name;
        std::uint8_t flags = 0;
        std::uint64_t tick = 0;
        SharedFuel::State state;
        if (!from.u32(length) || !from.take(length, name) || !from.u8(flags) || !from.u32(state.row) ||
            !from.u64(tick)) {
            return malformed("the state of the mods' fuel ends early");
        }
        if (!std::ranges::equal(name, std::as_bytes(std::span{mod.name}))) {
            return false;
        }
        state.spent = (flags & kSpent) != 0;
        state.aside = (flags & kAside) != 0;
        const bool kWasAsked = (flags & kAsked) != 0;
        if (flags > (kAsked | kSpent | kAside) ||
            (!kWasAsked && (state.spent || state.aside || state.row != 0 || tick != 0))) {
            return malformed("a mod's fuel is in no state it can be in");
        }
        if (kWasAsked) {
            state.tick = tick;
        }
        states.push_back(state);
    }
    if (from.remaining() != 0) {
        return malformed("the state of the mods' fuel goes on past its mods");
    }
    for (std::size_t at = 0; at < mods_.size(); ++at) {
        mods_[at].fuel->restore(states[at]);
    }
    return true;
}

} // namespace rawframe::world_kest
