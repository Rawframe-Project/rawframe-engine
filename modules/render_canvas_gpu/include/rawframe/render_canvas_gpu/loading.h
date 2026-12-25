#pragma once

// What a player sees until a game's first whole picture: a plain ground, and
// a thin bar with how far the loading is. Boxes of the UI alone, so it needs no
// pipeline but the UI's own.

#include "rawframe/execution/time.h"
#include "rawframe/ui/tree.h"

#include <array>
#include <cstdint>
#include <optional>

namespace rawframe::render_canvas_gpu {

/// How far a loading is, from nought to one, told only how many things are
/// left. More are found while it goes on, so what is left of the way is divided
/// anew each time: the share goes slower then, and never back.
class LoadingShare {
public:
    void left(std::uint32_t things) noexcept;
    [[nodiscard]] float share() const noexcept {
        return share_;
    }

private:
    std::uint32_t left_ = 0;
    float share_ = 0;
};

/// The screen itself. One loading: once the picture is whole it fades, and is
/// gone for good.
class LoadingScreen {
public:
    /// What lies over all else at `now` on a view `width` by `height` logical
    /// pixels, each `scale` device pixels, while so many things are `left` and
    /// until the loading is `over`; none once it is gone. A loading that ends
    /// within `kLoadingUntold` never shows its bar, and one that is over with
    /// something left never fills it.
    [[nodiscard]] const ui::DrawList*
    at(execution::MonotonicInstant now, std::uint32_t left, bool over, float width, float height, float scale);
    [[nodiscard]] float share() const noexcept {
        return share_.share();
    }
    [[nodiscard]] bool gone() const noexcept {
        return gone_;
    }

private:
    LoadingShare share_;
    ui::DrawList list_;
    std::optional<execution::MonotonicInstant> began_;
    std::optional<execution::MonotonicInstant> last_;
    std::optional<execution::MonotonicInstant> whole_;
    float drawn_ = 0; // the bar's share, which follows the true one
    bool gone_ = false;
};

/// The screen's ground, in linear light.
inline constexpr std::array<float, 3> kLoadingGround = {0.006F, 0.007F, 0.009F};
/// How long a loading goes on before it shows how far it is.
inline constexpr execution::MonotonicDuration kLoadingUntold = execution::MonotonicDuration::fromMilliseconds(500);
/// How long the screen takes to give way to the picture.
inline constexpr execution::MonotonicDuration kLoadingFades = execution::MonotonicDuration::fromMilliseconds(250);

} // namespace rawframe::render_canvas_gpu
