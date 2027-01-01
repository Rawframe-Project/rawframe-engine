#include "rawframe/window_host/pen.h"

#include <algorithm>
#include <utility>

namespace rawframe::window_host {

namespace {

/// No system says that a pen went out of reach. One that is silent for so long and
/// is then elsewhere was lifted and set down, which is no movement.
constexpr std::uint64_t kAwayNs = 100'000'000;
/// Apart from every finger's: the systems count those up from nought or one.
constexpr std::uint64_t kPenTouch = ~std::uint64_t{0};

constexpr std::uint8_t bitOf(window::MouseButton button) noexcept {
    return static_cast<std::uint8_t>(1U << (static_cast<unsigned>(button) - 1));
}

} // namespace

std::vector<window::Event> Pen::played(const window::Event& event, bool captured) {
    switch (event.kind) {
    case window::EventKind::KeyDown:
    case window::EventKind::KeyUp:
        modifiers_ = event.key.modifiers;
        return {};
    case window::EventKind::InputStateReset:
        // A gamepad's own says nothing of the pen.
        if (event.gamepad.valid()) {
            return {};
        }
        [[fallthrough]];
    case window::EventKind::FocusLost:
        modifiers_ = 0;
        [[fallthrough]];
    case window::EventKind::WindowDestroyed:
        std::erase_if(overs_, [&event](const Over& each) {
            return each.window == event.window;
        });
        return {};
    case window::EventKind::PenMoved:
    case window::EventKind::PenDown:
    case window::EventKind::PenUp:
    case window::EventKind::PenButtonDown:
    case window::EventKind::PenButtonUp:
        return as_ == As::Mouse ? asMouse(event, captured) : asFinger(event);
    default:
        return {};
    }
}

Pen::Over& Pen::over(window::WindowId window) {
    const auto kFound = std::ranges::find(overs_, window, &Over::window);
    return kFound != overs_.end() ? *kFound : overs_.emplace_back(Over{.window = window});
}

std::vector<window::Event> Pen::asMouse(const window::Event& event, bool captured) {
    Over& over = this->over(event.window);
    std::vector<window::Event> made;
    const window::Position kAt = event.pen.position;
    const auto kSay = [&](window::EventKind kind, window::MouseButton button = window::MouseButton::None) {
        window::Event said{.kind = kind, .window = event.window, .timeNs = event.timeNs, .samples = event.samples};
        said.pointer = {.position = kAt,
                        .modifiers = modifiers_,
                        .buttons = over.buttons,
                        .button = button,
                        .clicks = static_cast<std::uint8_t>(kind == window::EventKind::ButtonDown ? 1 : 0)};
        made.push_back(std::move(said));
    };
    const bool kAway = !over.at.has_value() || (over.buttons == 0 && event.timeNs - over.seenNs > kAwayNs);
    if (kAway) {
        kSay(window::EventKind::CursorEntered);
    }
    if (kAway || kAt.x != over.at->x || kAt.y != over.at->y) {
        if (!captured) {
            kSay(window::EventKind::CursorMoved);
        } else if (!kAway) {
            kSay(window::EventKind::RawPointerDelta);
            made.back().motion = {.x = kAt.x - over.at->x, .y = kAt.y - over.at->y};
        }
    }
    over.at = kAt;
    over.seenNs = event.timeNs;
    const auto kPress = [&](window::MouseButton button, bool down) {
        const auto kHeld = static_cast<std::uint8_t>(down ? over.buttons | bitOf(button)
                                                          : over.buttons & static_cast<unsigned>(~bitOf(button)));
        if (kHeld != over.buttons) {
            over.buttons = kHeld;
            kSay(down ? window::EventKind::ButtonDown : window::EventKind::ButtonUp, button);
        }
    };
    if (event.kind == window::EventKind::PenDown || event.kind == window::EventKind::PenUp) {
        kPress(window::MouseButton::Left, event.kind == window::EventKind::PenDown);
    } else if (event.kind != window::EventKind::PenMoved) {
        kPress(window::MouseButton::Right, event.kind == window::EventKind::PenButtonDown);
    }
    return made;
}

std::vector<window::Event> Pen::asFinger(const window::Event& event) {
    Over& over = this->over(event.window);
    window::Event said{.window = event.window, .timeNs = event.timeNs, .samples = event.samples};
    said.touch = {.id = kPenTouch, .position = event.pen.position, .pressure = event.pen.pressure};
    if (event.kind == window::EventKind::PenDown && !over.touching) {
        said.kind = window::EventKind::TouchDown;
    } else if (event.kind == window::EventKind::PenUp && over.touching) {
        said.kind = window::EventKind::TouchUp;
    } else if (event.kind == window::EventKind::PenMoved && over.touching) {
        said.kind = window::EventKind::TouchMoved;
    } else {
        return {};
    }
    over.touching = said.kind != window::EventKind::TouchUp;
    return {std::move(said)};
}

} // namespace rawframe::window_host
