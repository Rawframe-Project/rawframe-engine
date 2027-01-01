#pragma once

// The steps a mod may take in a tick, with all its handlers and services
// together, and what becomes of one that spends them all tick after tick: it
// is put aside, and runs no more in this World. That changes what the World
// does from then on, so a checkpoint keeps the count.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"
#include "rawframe/world/world.h"
#include "rawframe/world_snapshot/part.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// What a step of a program buys at the most, in instructions of the processor,
/// by Kest's word; and how many of those a slower machine gets through in a
/// millisecond. Together they say how long a budget can last.
inline constexpr std::uint64_t kMostInstructionsAStep = 1300;
inline constexpr std::uint64_t kInstructionsAMillisecond = 5'000'000;

/// The steps all mods of a World may take of a tick together, unless the host is
/// told otherwise: a quarter of one of 60 a second, whatever their programs do.
inline constexpr std::uint64_t kModStepsATick = 16'000;
/// What the engine copies for a mod counts as its steps too, or one that does
/// nothing could still hold a tick up: a step for each call, which is one for
/// each group of entities, one for each column lent to it, and one for so many bytes it may write, which are copied out
/// and back. Chosen so that they take no longer than a step at its dearest: 110 ns where that takes 150, on a fast
/// desktop processor.
inline constexpr std::size_t kCopiedBytesAStep = 2048;

/// The heap of a mod's machine that has `steps` a tick, unless the host is told
/// otherwise. Kest walks a full heap for a step for each 64 bytes of it, so
/// that a walk takes half of them at the most, and no mod loses a tick for
/// what it held. One of more than some sixty mods has fewer steps than that
/// for the least heap, and may lose one.
[[nodiscard]] constexpr std::size_t modHeapBytes(std::uint64_t steps) noexcept {
    constexpr std::uint64_t kLeast = std::uint64_t{8} << 10U;
    constexpr std::uint64_t kMost = std::uint64_t{4} << 20U;
    return static_cast<std::size_t>(steps >= kMost / 32 ? kMost : steps * 32 < kLeast ? kLeast : steps * 32);
}
static_assert(kModStepsATick * kMostInstructionsAStep <= kInstructionsAMillisecond * 1000 / 60 / 4);

/// Counted in steps and ticks and never timed, so the same calls are refused
/// on every machine.
class SharedFuel {
public:
    /// `perTick` steps a tick; put aside after `mostSpent` ticks in a row that
    /// left none of them, or never for nought.
    explicit SharedFuel(std::uint64_t perTick, std::uint32_t mostSpent = 0) noexcept
        : perTick_(perTick), mostSpent_(mostSpent) {
    }

    /// What `tick` has left; one that was not asked about before has it all,
    /// and nothing once put aside.
    [[nodiscard]] std::uint64_t left(std::uint64_t tick) noexcept;
    /// Takes `steps` from the tick asked about last.
    void take(std::uint64_t steps) noexcept;
    [[nodiscard]] bool aside() const noexcept {
        return state_.aside;
    }

    [[nodiscard]] std::uint64_t perTick() const noexcept {
        return perTick_;
    }
    /// `error` with the steps a tick beside it, where none of them is left:
    /// whoever reads it learns what the mod had.
    [[nodiscard]] result::Error told(result::Error error) const;

    /// What decides about the ticks to come, between two of them.
    struct State {
        /// The tick asked about last, if any was.
        std::optional<std::uint64_t> tick;
        /// Whether that one was left none.
        bool spent = false;
        /// The ticks before it, in a row, that were left none.
        std::uint32_t row = 0;
        bool aside = false;

        [[nodiscard]] bool operator==(const State&) const noexcept = default;
    };
    [[nodiscard]] State state() const noexcept;
    void restore(const State& state) noexcept;

private:
    std::uint64_t perTick_ = 0;
    std::uint32_t mostSpent_ = 0;
    std::uint64_t left_ = 0;
    /// `spent` is told by `left_`.
    State state_;
};

/// The state of every mod's fuel in a checkpoint, by the mods' names in their
/// order. One of other mods is left aside, and each mod starts anew.
class ModFuelPart final : public world_snapshot::StatePart {
public:
    /// Before the World starts.
    void add(std::string mod, std::shared_ptr<SharedFuel> fuel);

    /// The most steps one of the mods has a tick, and how many mods there are.
    [[nodiscard]] std::uint64_t perTick() const noexcept;
    [[nodiscard]] std::size_t mods() const noexcept {
        return mods_.size();
    }

    /// Calls `tell` once for each mod that was put aside, with its name and
    /// after how many ticks.
    void tellAside(const std::function<void(std::string_view mod, std::uint32_t ticks)>& tell);

    [[nodiscard]] base::Bits128 partIdentity() const noexcept override;
    [[nodiscard]] std::string_view partName() const noexcept override;
    [[nodiscard]] result::Status capturePart(const world::World& world,
                                             world_snapshot::PartWriter& into) const override;
    [[nodiscard]] result::Result<bool> restorePart(const world::World& world,
                                                   world_snapshot::PartReader& from) override;

private:
    struct Mod {
        std::string name;
        std::shared_ptr<SharedFuel> fuel;
        bool told = false;
    };
    std::vector<Mod> mods_;
};

} // namespace rawframe::world_kest
