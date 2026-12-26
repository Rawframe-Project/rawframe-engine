#pragma once

// What a player sees until a game's first whole picture: the game's own picture
// for it, or a plain ground and a thin bar with how far the loading is. Boxes
// and images of the UI alone, so it needs no pipeline but the UI's own.

#include "rawframe/execution/time.h"
#include "rawframe/ui/tree.h"
#include "rawframe/world_kest/loading_picture.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>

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

/// The screen itself. One loading: once the picture is whole, what tells how far
/// it is goes the rest of its way, then all of it fades and is gone for good.
class LoadingScreen {
public:
    /// What the game shows in place of the bar, from now on; null for nothing
    /// of its own. Until it is known the bar waits, `kLoadingUnknown` at most.
    /// `shapes` has how wide each of its images is for its height.
    void shows(std::shared_ptr<const world_kest::LoadingLayers> picture,
               std::map<std::uint64_t, float> shapes = {}) noexcept {
        picture_ = std::move(picture);
        shapes_ = std::move(shapes);
        known_ = true;
    }
    /// What lies over all else at `now` on a view `width` by `height` logical
    /// pixels, each `scale` device pixels, while so many things are `left` and
    /// until the loading is `over`; none once it is gone. A loading that ends
    /// within `kLoadingUntold` never shows its bar, and one that is over with
    /// something left never fills it.
    [[nodiscard]] const ui::DrawList*
    at(execution::MonotonicInstant now, std::uint32_t left, bool over, float width, float height, float scale);
    /// How strongly all of it lies over the picture, which it gives way to at the
    /// end.
    [[nodiscard]] float strength() const noexcept {
        return strength_;
    }
    [[nodiscard]] float share() const noexcept {
        return share_.share();
    }
    /// Whether it gives way already: the player sees the picture through it.
    [[nodiscard]] bool fades() const noexcept {
        return whole_.has_value();
    }
    [[nodiscard]] bool gone() const noexcept {
        return gone_;
    }

private:
    void add(ui::Rect rect, float radius, const std::array<float, 4>& fill);
    /// The game's layers.
    void layers(float seconds, float width, float height);
    /// The engine's bar.
    void bar(float told, float width, float height);

    LoadingShare share_;
    std::shared_ptr<const world_kest::LoadingLayers> picture_;
    std::map<std::uint64_t, float> shapes_;
    bool known_ = false;
    ui::DrawList list_;
    std::optional<execution::MonotonicInstant> began_;
    std::optional<execution::MonotonicInstant> last_;
    std::optional<execution::MonotonicInstant> over_;  // the loading
    std::optional<execution::MonotonicInstant> whole_; // from when it fades
    float drawn_ = 0;                                  // the bar's share, which follows the true one
    float strength_ = 1;
    bool gone_ = false;
};

/// The screen's ground, in linear light.
inline constexpr std::array<float, 3> kLoadingGround = {0.006F, 0.007F, 0.009F};
/// How long a loading goes on before it shows how far it is.
inline constexpr execution::MonotonicDuration kLoadingUntold = execution::MonotonicDuration::fromMilliseconds(500);
/// How long it waits to hear whether the game has a picture of its own.
inline constexpr execution::MonotonicDuration kLoadingUnknown = execution::MonotonicDuration::fromMilliseconds(2000);
/// How long its bar, or what moves in the game's own picture, takes for the
/// whole of its way once all is there: for what is left of it, that much less.
inline constexpr execution::MonotonicDuration kLoadingFills = execution::MonotonicDuration::fromMilliseconds(400);
/// How long the screen takes to give way to the picture.
inline constexpr execution::MonotonicDuration kLoadingFades = execution::MonotonicDuration::fromMilliseconds(250);

} // namespace rawframe::render_canvas_gpu
