#include "rawframe/render/uploads.h"

#include <algorithm>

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
    // A drawer that did not draw is forgotten.
    std::erase_if(drawers_, [](const auto& each) {
        return !each.second.asked;
    });
    for (auto& [name, drawer] : drawers_) {
        drawer = Drawer{.waited = drawer.waits};
    }
}

std::uint64_t UploadBudget::open() const noexcept {
    // Room for what the frame writes besides: a quarter of it, or a quarter
    // more than the frame before wrote, for a view more or a denser scene.
    const std::uint64_t kKept = std::max({total_ / 4, neededBefore_ + (neededBefore_ / 4), needed_ + (total_ / 8)});
    const std::uint64_t kUsed = taken_ + kKept;
    return total_ - std::min(total_, kUsed);
}

UploadShare UploadBudget::share(const void* drawer, std::uint64_t most) {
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

std::uint64_t UploadBudget::needsLeft() const noexcept {
    // Within the frame too, beside what its shares took, with room for what
    // nobody names: materials, a view's block.
    const std::uint64_t kUsed = taken_ + needed_ + (total_ / 8);
    return std::min((total_ / 4) - std::min(total_ / 4, needed_), total_ - std::min(total_, kUsed));
}

void UploadBudget::submitted(std::uint64_t written) noexcept {
    neededBefore_ = written - std::min(written, taken_);
}

} // namespace rawframe::render
