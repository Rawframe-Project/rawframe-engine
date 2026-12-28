#include "rawframe/render/uploads.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace rawframe::render {

namespace {

/// Where the device begins each write in a frame's staging, and the pitch
/// it takes a texture's rows at (Maul RHI's `upload.c`).
constexpr std::uint64_t kPlacement = 512;
constexpr std::uint64_t kPitch = 256;

std::uint64_t roundedUp(std::uint64_t bytes, std::uint64_t to) noexcept {
    return (bytes + to - 1) / to * to;
}

} // namespace

std::uint64_t bufferUploadBytes(std::uint64_t bytes) noexcept {
    return roundedUp(bytes, kPlacement);
}

std::uint64_t textureUploadBytes(std::uint64_t rowBytes, std::uint64_t rows) noexcept {
    return roundedUp(roundedUp(rowBytes, kPitch) * rows, kPlacement);
}

std::uint64_t rowsUploadedIn(std::uint64_t bytes, std::uint64_t rowBytes) noexcept {
    return rowBytes == 0 ? 0 : bytes / kPlacement * kPlacement / roundedUp(rowBytes, kPitch);
}

std::uint64_t UploadShare::left() const noexcept {
    return budget_ == nullptr ? own_ : std::min(own_, budget_->open());
}

void UploadShare::take(std::uint64_t bytes) noexcept {
    own_ -= std::min(own_, bytes);
    if (budget_ != nullptr) {
        budget_->taken_ += bytes;
    }
}

void UploadShare::waits() noexcept {
    if (budget_ != nullptr) {
        budget_->drawers_[drawer_].waits = true;
    }
}

void UploadBudget::begin(std::uint64_t total) noexcept {
    total_ = total;
    taken_ = 0;
    needed_ = 0;
    asked_.clear();
    settled_ = false;
    // A drawer that did not draw is forgotten.
    std::erase_if(drawers_, [](const auto& each) {
        return !each.second.asked;
    });
    for (auto& [name, drawer] : drawers_) {
        drawer = Drawer{.waited = drawer.waits};
    }
}

std::uint64_t UploadBudget::open() const noexcept {
    // What the frame writes besides comes first, with an eighth of the frame
    // to spare.
    const std::uint64_t kUsed = taken_ + needed_ + (total_ / 8);
    return total_ - std::min(total_, kUsed);
}

UploadShare UploadBudget::share(const void* drawer, std::uint64_t most) {
    settle();
    Drawer& own = drawers_[drawer];
    own.asked = true;
    const auto kWaiting = static_cast<std::uint64_t>(std::ranges::count_if(drawers_, [](const auto& each) {
        return each.second.waited && !each.second.asked;
    }));
    return UploadShare{*this, drawer, std::min(most, open() / (kWaiting + 1))};
}

void UploadBudget::needs(std::uint64_t bytes) noexcept {
    needed_ += bytes;
}

void UploadBudget::asks(std::uint64_t bytes) {
    asked_.push_back(bytes);
}

std::uint64_t UploadBudget::eachMayWrite() noexcept {
    settle();
    return each_;
}

void UploadBudget::settle() noexcept {
    if (std::exchange(settled_, true)) {
        return;
    }
    each_ = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t room = std::min((total_ / 2) - std::min(total_ / 2, needed_), open());
    // Who asks for the least first: what it leaves of an even part is the
    // others'.
    std::ranges::sort(asked_);
    for (std::size_t at = 0; at < asked_.size(); ++at) {
        const std::uint64_t kLeft = asked_.size() - at;
        if (asked_[at] > room / kLeft) {
            each_ = room / kLeft;
            needed_ += each_ * kLeft;
            return;
        }
        room -= asked_[at];
        needed_ += asked_[at];
    }
}

std::uint64_t UploadBudget::unnamed(std::uint64_t written) const noexcept {
    return written - std::min(written, taken_ + needed_);
}

} // namespace rawframe::render
