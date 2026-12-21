#pragma once

// An editor's viewport's input on its preview camera, as the large editors
// steer theirs: a left press picks there and its release lets go there, the
// pointer lights the handle under it, and the view moves. Flown
// (`preview.flight`), the right button turns the view while W, A, S, D, Q
// and E fly it, Shift faster, the middle button pans, Alt and the left
// orbit, and the wheel moves along the view or, with the right button
// held, sets the speed; that input is the camera's alone. Not flown, the
// right button orbits and the wheel zooms, both turning about the eye
// with Shift held. A client's window host feeds it its window's events and
// a tool's injected ones; an editor drawing the preview in its own frame
// feeds it what lands on its viewport. Either flies the camera each frame.

#include "rawframe/view/preview.h"
#include "rawframe/view/view.h"
#include "rawframe/world_tooling/window_input.h"

#include <array>
#include <cstdint>
#include <optional>

namespace rawframe::view {

class PreviewControl {
public:
    explicit PreviewControl(bool flying = false) noexcept : flying_(flying) {
    }

    /// Whether the view is flown as an editor's viewport camera is.
    void fly(bool flying) noexcept {
        flying_ = flying;
    }
    [[nodiscard]] bool flying() const noexcept {
        return flying_;
    }

    /// `input` on `camera`, whose view is `size` logical pixels, the
    /// input's points from its top left: whether the camera took it alone
    /// (a flight), so nothing else hears it. Nothing while the camera does
    /// not look.
    bool take(PreviewCamera& camera, const world_tooling::WindowInput& input, ViewSize size);

private:
    /// A flight's part of `input`; whether it was the camera's alone.
    bool flight(PreviewCamera& camera, const world_tooling::WindowInput& input);
    /// Ends what every button and key held, as when the pointer is gone
    /// from the view and their release may never be told.
    void letGo(PreviewCamera& camera) noexcept;
    /// The orbit and the zoom of a view not flown.
    void move(PreviewCamera& camera, const world_tooling::WindowInput& input);

    bool flying_ = false;
    /// Where the pointer was while the right button turns, the middle pans,
    /// or Alt and the left orbit a flown view, or the right orbits one not
    /// flown; none while not.
    std::optional<std::array<float, 2>> turning_;
    std::optional<std::array<float, 2>> panning_;
    std::optional<std::array<float, 2>> altOrbiting_;
    std::optional<std::array<float, 2>> orbiting_;
    /// The modifiers last told, for the wheel's input, which names none.
    std::uint16_t modifiers_ = 0;
};

/// The ray through point `x`, `y` of a preview's own look, in a view `size`
/// logical pixels split as the preview is (`previewRegion`); none outside
/// its look or where the view cannot make one.
[[nodiscard]] std::optional<Ray> previewRayAt(const PreviewCamera& camera, ViewSize size, float x, float y) noexcept;

} // namespace rawframe::view
