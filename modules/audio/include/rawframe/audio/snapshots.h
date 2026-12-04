#pragma once

// Mixer snapshots: a layout's named mixes (paused, under water) blended
// over its mixer. Each snapshot has a weight, nought released to one
// active, that moves toward where it was last sent over the seconds it was
// sent over. Every fader and effect value a snapshot names is the
// document's, moved toward each snapshot holding it by that snapshot's
// weight in the order they were activated, so the one activated last wins
// as it comes in; a value between two is taken straight between them,
// decibels as decibels. Faders are snapshots' own; the player's volume for a
// bus's role stays on top of them. On the owner's thread, as the mixer's
// other controls are.

#include "rawframe/audio/layout.h"
#include "rawframe/audio/mixer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::audio {

class Snapshots {
public:
    explicit Snapshots(const Layout& layout);

    /// Brings snapshot `name` in over `seconds`, from its weight now; one
    /// already active comes to the top. False, changing nothing, for a name
    /// no snapshot has or seconds negative or not finite.
    bool activate(std::string_view name, float seconds);
    /// Takes snapshot `name` out over `seconds`, from its weight now. False
    /// as `activate`.
    bool release(std::string_view name, float seconds);

    /// Moves every weight on by `seconds` and writes into `mixer` each fader
    /// and effect value that changed; one the mixer's queue had no room for
    /// is written again at the next update.
    void update(float seconds, Mixer& mixer);

    /// A snapshot's weight, none for a name no snapshot has.
    [[nodiscard]] std::optional<float> weight(std::string_view name) const;
    /// A bus's fader under the snapshots, in decibels.
    [[nodiscard]] float busVolume(std::size_t bus) const;
    /// An effect value under the snapshots; none for one no snapshot moves.
    [[nodiscard]] std::optional<float>
    effectValue(std::size_t bus, std::size_t effect, EffectParameter parameter, std::size_t band = 0) const;

private:
    /// A fader or an effect value some snapshot moves: the document's, what
    /// the snapshots make it, and what the mixer was last given.
    struct Slot {
        bool fader = false;
        SnapshotEffect place;
        float document = 0;
        float now = 0;
        std::optional<float> written;
    };
    struct Held {
        std::string name;
        /// Each slot it moves and the value it moves it to.
        std::vector<std::pair<std::size_t, float>> values;
        float weight = 0;
        float target = 0;
        /// Weight a second toward the target; none to be there at once.
        float rate = 0;
        /// When it was last activated, so later ones win.
        std::uint64_t order = 0;
    };

    [[nodiscard]] Held* find(std::string_view name);
    [[nodiscard]] const Held* find(std::string_view name) const;
    void send(Held& held, float target, float seconds);
    void blend();

    std::vector<Slot> slots_;
    std::vector<Held> held_;
    /// Each bus's fader as its document gives it.
    std::vector<float> faders_;
    std::uint64_t activations_ = 0;
};

} // namespace rawframe::audio
