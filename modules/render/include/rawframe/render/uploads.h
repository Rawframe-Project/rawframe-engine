#pragma once

// The bytes one frame may upload, shared by everything that draws in it:
// the views' scenes, the canvas, the UI. A device takes only so many a
// frame, and refuses the write past them, which ends the frame. So what can
// wait, a mesh or a texture, takes from one budget, counted as the device
// counts it, and what finds no room goes in a later frame. What a frame
// writes anew each time, placements and particles, comes before it.

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace rawframe::render {

/// The bytes of a frame's uploads one write into a buffer takes: the device
/// begins each at a boundary.
[[nodiscard]] std::uint64_t bufferUploadBytes(std::uint64_t bytes) noexcept;
/// Those one write into a texture takes, `rows` rows of `rowBytes`: the
/// device takes each row at a pitch of its own.
[[nodiscard]] std::uint64_t textureUploadBytes(std::uint64_t rowBytes, std::uint64_t rows) noexcept;
/// The most rows of `rowBytes` whose write takes no more than `bytes`.
[[nodiscard]] std::uint64_t rowsUploadedIn(std::uint64_t bytes, std::uint64_t rowBytes) noexcept;

class UploadBudget;

/// What one drawer may upload in the open frame of what can wait. What it
/// takes comes off the frame's budget too.
class UploadShare {
public:
    /// `most` bytes, of no frame's budget.
    explicit UploadShare(std::uint64_t most) noexcept : own_(most) {
    }

    [[nodiscard]] std::uint64_t left() const noexcept;
    /// Takes `bytes`, as the functions above count them; past what is left
    /// only for the few bytes every frame samples.
    void take(std::uint64_t bytes) noexcept;
    /// Something found no room and waits: the next frame keeps an even part
    /// for this drawer, whichever draws first.
    void waits() noexcept;

private:
    friend class UploadBudget;
    UploadShare(UploadBudget& budget, const void* drawer, std::uint64_t most) noexcept
        : budget_(&budget), drawer_(drawer), own_(most) {
    }

    UploadBudget* budget_ = nullptr;
    const void* drawer_ = nullptr;
    std::uint64_t own_ = 0;
};

/// A frame's uploads, kept from one frame to the next by what makes them.
class UploadBudget {
public:
    /// A frame begins, which may upload `total` bytes.
    void begin(std::uint64_t total) noexcept;
    /// `drawer`'s share of what can wait, at most `most`: what is left, less
    /// an even part for each drawer that waits since the frame before and
    /// has not asked yet. A drawer's address is its name.
    [[nodiscard]] UploadShare share(const void* drawer, std::uint64_t most = std::numeric_limits<std::uint64_t>::max());
    /// `bytes` the frame writes whatever room there is, never refused: its
    /// placements, and the particles that fit. All who draw say theirs
    /// before any asks for a share (`FrameRecorder::plan`), so the shares
    /// are of what is truly left.
    void needs(std::uint64_t bytes) noexcept;
    /// How many more bytes a frame should write anew of what can be left
    /// out, such as particles: up to half of it with all it needs so
    /// far, and no more than the shares taken leave of it. They never stop,
    /// so without an end nothing that waits would ever come.
    [[nodiscard]] std::uint64_t needsLeft() const noexcept;
    /// How many of the `written` bytes a frame uploaded in all nobody had
    /// named: neither needed nor taken from a share.
    [[nodiscard]] std::uint64_t unnamed(std::uint64_t written) const noexcept;

private:
    friend class UploadShare;

    /// What is left of the frame for what can wait.
    [[nodiscard]] std::uint64_t open() const noexcept;

    struct Drawer {
        /// Whether it waits since the frame before, and in this one; whether
        /// it has asked in this one.
        bool waited = false;
        bool waits = false;
        bool asked = false;
    };

    std::uint64_t total_ = 0;
    std::uint64_t taken_ = 0;
    std::uint64_t needed_ = 0;
    std::map<const void*, Drawer> drawers_;
};

/// The frames after which what a store let go is free on the device for sure,
/// more than are ever in flight.
inline constexpr std::uint64_t kFramesUntilFree = 5;
/// The frames for which what was drawn is left alone by what is loaded ahead.
inline constexpr std::uint64_t kFramesAtRest = 600;

/// Lets go of what a store holds by identity, the longest not `used` first, of
/// what `may` go, until there is `enough`: `letGo` takes each by its place.
template <typename Held, typename May, typename Enough, typename LetGo>
void letOldestGo(Held& held, May&& may, Enough&& enough, LetGo&& letGo) {
    if (enough()) {
        return;
    }
    std::vector<typename Held::iterator> oldest;
    for (auto each = held.begin(); each != held.end(); ++each) {
        if (may(each->first, each->second)) {
            oldest.push_back(each);
        }
    }
    std::ranges::stable_sort(oldest, {}, [](const auto& each) {
        return each->second.used;
    });
    for (const auto& kEach : oldest) {
        if (enough()) {
            return;
        }
        letGo(kEach);
    }
}

} // namespace rawframe::render
