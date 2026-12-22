#pragma once

// The bytes one frame may upload, shared by everything that draws in it:
// the views' scenes, the canvas, the UI. A device takes only so many a
// frame, and refuses the write past them, which ends the frame. So what can
// wait, a mesh or a texture, takes from one budget, counted as the device
// counts it, and what finds no room goes in a later frame. What a frame
// writes anew each time, placements and particles, comes before it.

#include <cstdint>
#include <limits>
#include <map>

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
    /// placements, and the particles that fit. Known before the shares are
    /// asked for, so they are less.
    void needs(std::uint64_t bytes) noexcept;
    /// How many more bytes a frame should write anew of what can be left
    /// out, such as particles: up to a quarter of it with all it needs so
    /// far, and no more than the shares taken leave of it. They never stop,
    /// so without an end nothing that waits would ever come.
    [[nodiscard]] std::uint64_t needsLeft() const noexcept;
    /// The frame was submitted and uploaded `written` bytes in all. What was
    /// not taken by a share is what the next will need, as far as is known.
    void submitted(std::uint64_t written) noexcept;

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
    /// What the frame before wrote besides what its shares took.
    std::uint64_t neededBefore_ = 0;
    std::map<const void*, Drawer> drawers_;
};

} // namespace rawframe::render
