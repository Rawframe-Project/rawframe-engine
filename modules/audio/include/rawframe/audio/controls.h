#pragma once

// Mixer controls: a layout's named numbers (tension, a train's speed), each driving
// the level, pitch and effect values of buses together by its curves. One that is
// set glides there over its document's glide. Every control driving a bus's volume
// adds its decibels on top of the fader the snapshots give it, and every one driving
// its pitch takes it by its ratio, so two controls on one bus combine; an effect's
// value is one control's alone. On the owner's thread, as the mixer's other controls
// are.

#include "rawframe/audio/layout.h"
#include "rawframe/audio/mixer.h"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace rawframe::audio {

class Controls {
public:
    explicit Controls(const Layout& layout);

    /// Sends the control called `name`, one without a source, toward `value` over its
    /// glide. False, changing nothing, for a name no such control has or a value that
    /// is not finite.
    bool set(std::string_view name, float value);
    /// Sends control `index` toward what its source gives; toward its own value for
    /// none, or for a number that is not finite.
    void follow(std::size_t index, std::optional<float> value);

    /// Moves every control on by `seconds` and writes into `mixer` what each drives
    /// that changed, all of it at the first update; a write the mixer's queue had no
    /// room for goes again at the next update.
    void update(float seconds, Mixer& mixer);

    /// Where control `name` is now, gliding or not; none for a name no
    /// control has.
    [[nodiscard]] std::optional<float> value(std::string_view name) const;

private:
    struct Held {
        Control control;
        float now = 0;
        float target = 0;
        /// Value a second toward the target.
        float rate = 0;
    };
    /// What the controls drive on one bus, and what of it the mixer has.
    struct BusDrive {
        std::size_t bus = 0;
        float decibels = 0;
        float pitch = 1;
        std::optional<std::pair<float, float>> written;
    };
    /// An effect value a control drives, by which of its drives, and what of it the
    /// mixer has.
    struct EffectDrive {
        std::size_t control = 0;
        std::size_t drive = 0;
        std::optional<float> written;
    };

    static void send(Held& held, float value) noexcept;

    std::vector<Held> held_;
    /// The buses a control drives alone, and those alone.
    std::vector<BusDrive> buses_;
    std::vector<EffectDrive> effects_;
};

} // namespace rawframe::audio
