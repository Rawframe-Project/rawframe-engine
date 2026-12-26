#pragma once

// What a game shows while it loads, as a document its description names: layers
// over a ground, which move by how far the loading is. It is read before
// anything else of the game, and is drawn without its program, its fonts or its
// World.
//
//     {
//       "kind": "ui.loading",
//       "formatVersion": 1,
//       "ground": "#1b1420ff",
//       "layers": [
//         {"name": "evening", "image": "5f0c6a1b2d3e4f50", "fit": "cover"},
//         {"name": "line", "on": "evening", "color": "#ffc45cff",
//          "y": "73.5%", "width": {"from": "5%", "to": "95%"}, "height": "3"}
//       ]
//     }

#include "rawframe/base/threads.h"
#include "rawframe/composition/participant.h"
#include "rawframe/content/catalog.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

/// A length: a share of what the layer lies on, and pixels of a view 1080 high.
struct LoadingLength {
    float share = 0;
    float pixels = 0;

    friend bool operator==(const LoadingLength&, const LoadingLength&) = default;
};

/// A length for a loading that has begun and one for a loading that is done:
/// between the two it is where the loading's share puts it.
struct LoadingExtent {
    LoadingLength from;
    LoadingLength to;
};

/// How an image fills its layer.
enum class LoadingFit : std::uint8_t {
    /// Drawn out to the layer's sides.
    Fill,
    /// In its own shape, over the whole of the layer: what is past its sides is
    /// cut, the same on both.
    Cover,
    /// In its own shape, whole and in the middle.
    Contain
};

/// An image, or a color where it has none. Later layers lie over earlier ones.
struct LoadingLayer {
    std::string name;
    /// The earlier layer whose shares its lengths are, and which it moves with;
    /// the view where it has none. Of an image that covers a layer it is the
    /// whole image, with what is cut.
    std::optional<std::size_t> on;
    /// A `texture` line's identity, or nought.
    std::uint64_t image = 0;
    /// `0xRRGGBBAA`; what an image is multiplied by.
    std::uint32_t color = 0xFFFFFFFF;
    LoadingFit fit = LoadingFit::Fill;
    LoadingExtent x;
    LoadingExtent y;
    LoadingExtent width{.from = {.share = 1}, .to = {.share = 1}};
    LoadingExtent height{.from = {.share = 1}, .to = {.share = 1}};
    /// How far it goes up and down by itself, and in how many seconds once, so
    /// that something moves while one thing takes long.
    float sway = 0;
    float every = 2;
};

struct LoadingLayers {
    /// `0xRRGGBBAA`, its alpha not read.
    std::uint32_t ground = 0;
    /// The seconds it takes to give way to the game, as one picture; nought for
    /// at once.
    float fade = 0.25F;
    std::vector<LoadingLayer> layers;
};

inline constexpr std::size_t kMaximumLoadingLayers = 16;
/// The most a side of an image has, and all of them together in memory: they
/// are read before the player sees any of it.
inline constexpr std::uint32_t kMaximumLoadingSide = 4096;
inline constexpr std::size_t kMaximumLoadingBytes = std::size_t{96} << 20U;
/// The most an image of these sides takes of them, whatever form it is cooked to:
/// four bytes a pixel, with each smaller level, and what a file says of itself.
[[nodiscard]] constexpr std::size_t loadingImageBytes(std::uint32_t width, std::uint32_t height) noexcept {
    std::size_t bytes = 1024;
    for (;;) {
        bytes += std::size_t{width} * height * 4;
        if (width <= 1 && height <= 1) {
            return bytes;
        }
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
    }
}

/// Reads a `ui.loading` document of format version 1: canonical bytes, the
/// members above alone, and none written at its default.
[[nodiscard]] result::Result<LoadingLayers> readLoading(std::string_view text);

/// The layers with their images, as cooked.
struct LoadingPicture {
    LoadingLayers layers;
    /// By their identity, each once.
    std::vector<std::pair<std::uint64_t, std::string>> images;
};

/// Where whoever reads a game puts its picture for whoever draws the loading,
/// each on a thread of its own. Lent by a program with a window. It keeps the
/// picture until it is taken, and none that nobody waits for.
class LoadingPlace {
public:
    /// The game's picture, none where it has none of its own, or why it cannot be
    /// shown: a game is not refused for its loading.
    using Answer = result::Result<std::shared_ptr<const LoadingPicture>>;

    /// Whoever draws asks for one, saying what an image is to be. It is done
    /// before the game is read, since the drawing starts ahead.
    void ask(const content::AdmittedRepresentation& image) {
        const std::lock_guard kLock{mutex_};
        asked_ = image;
        // A game played before in the same window had its own.
        answer_.reset();
    }
    /// Whoever draws waits no longer.
    void leave() {
        const std::lock_guard kLock{mutex_};
        asked_.reset();
        answer_.reset();
    }
    [[nodiscard]] std::optional<content::AdmittedRepresentation> asked() const {
        const std::lock_guard kLock{mutex_};
        return asked_;
    }
    void answer(Answer answer) {
        const std::lock_guard kLock{mutex_};
        if (asked_.has_value()) {
            answer_.emplace(std::move(answer));
        }
    }
    /// The answer once there is one, and the end of the asking.
    [[nodiscard]] std::optional<Answer> take() {
        const std::lock_guard kLock{mutex_};
        if (answer_.has_value()) {
            asked_.reset();
        }
        return std::exchange(answer_, std::nullopt);
    }

private:
    mutable base::Mutex mutex_;
    std::optional<content::AdmittedRepresentation> asked_;
    std::optional<Answer> answer_;
};

inline constexpr composition::Capability<LoadingPlace> kLoadingPlace{"rawframe.world_kest.loading_place"};

} // namespace rawframe::world_kest
