#pragma once

// A pen played as what the player's system makes of one: the mouse on a
// desktop and in a page, a finger on a phone or a tablet. So it presses,
// drags and looks around in a game that knows of no pen.

#include "rawframe/window/events.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace rawframe::window_host {

class Pen {
public:
    enum class As : std::uint8_t {
        /// The tip is the left button, the barrel's button the right one, and
        /// the pen near the surface the mouse moved.
        Mouse,
        /// The tip is a finger. Near the surface a finger is nothing, and it has
        /// no other button.
        Finger
    };

    explicit Pen(As as) noexcept : as_(as) {
    }

    /// What a pen's record is to the game, oldest first; none for a record of
    /// another device, which is only looked at for the keys held and for what
    /// the window forgets. `captured` says that the game holds the pointer and
    /// hears how far it went instead of where it is.
    [[nodiscard]] std::vector<window::Event> played(const window::Event& event, bool captured);

private:
    /// What it does in one window. Each tells of its own pen, and forgets alone: one
    /// that loses the focus leaves what the pen holds in another.
    struct Over {
        window::WindowId window;
        /// Where it was last, and when; none before it came.
        std::optional<window::Position> at;
        std::uint64_t seenNs = 0;
        /// The mouse buttons it holds, as `Pointer::buttons` has them.
        std::uint8_t buttons = 0;
        bool touching = false;
    };

    [[nodiscard]] Over& over(window::WindowId window);
    [[nodiscard]] std::vector<window::Event> asMouse(const window::Event& event, bool captured);
    [[nodiscard]] std::vector<window::Event> asFinger(const window::Event& event);

    As as_;
    std::uint16_t modifiers_ = 0;
    std::vector<Over> overs_;
};

} // namespace rawframe::window_host
