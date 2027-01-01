#include "background.h"

#include <algorithm>

namespace rawframe::audio {

namespace {

/// Long enough not to be heard as a cut, short enough to be over as the eye leaves.
constexpr float kFadeSeconds = 0.3F;

} // namespace

BackgroundLevel::BackgroundLevel(const Layout& layout, std::uint32_t rate)
    : parts_(layout.buses.size(), Part::TurnedDown), step_(1.0F / (kFadeSeconds * static_cast<float>(rate))) {
    // Each bus's parent comes before it.
    for (std::size_t bus = 0; bus < parts_.size(); ++bus) {
        const std::size_t kParent = layout.buses[bus].parent;
        if (layout.buses[bus].playsInBackground || (kParent != bus && parts_[kParent] == Part::PlaysOn)) {
            parts_[bus] = Part::PlaysOn;
        }
    }
    for (std::size_t bus = parts_.size(); bus-- > 0;) {
        const std::size_t kParent = layout.buses[bus].parent;
        if (kParent != bus && (parts_[bus] == Part::PlaysOn || parts_[bus] == Part::Holds) &&
            parts_[kParent] != Part::PlaysOn) {
            parts_[kParent] = Part::Holds;
        }
    }
    for (std::size_t bus = 0; bus < parts_.size(); ++bus) {
        const std::size_t kParent = layout.buses[bus].parent;
        if (kParent != bus && parts_[bus] == Part::TurnedDown &&
            (parts_[kParent] == Part::TurnedDown || parts_[kParent] == Part::Under)) {
            parts_[bus] = Part::Under;
        }
    }
}

bool BackgroundLevel::advance(std::size_t frames) noexcept {
    if (!begun_ && told_.load(std::memory_order_acquire)) {
        begun_ = true;
        current_ = target_.load(std::memory_order_relaxed);
    }
    const float kMost = step_ * static_cast<float>(frames);
    from_ = current_;
    current_ += std::clamp(target_.load(std::memory_order_relaxed) - current_, -kMost, kMost);
    slope_ = (current_ - from_) / static_cast<float>(frames);
    return from_ != 1 || current_ != 1;
}

void BackgroundLevel::turnDown(std::span<float> stereo) const noexcept {
    for (std::size_t at = 0; at < stereo.size(); ++at) {
        stereo[at] *= from_ + (slope_ * static_cast<float>(at / 2));
    }
}

void BackgroundLevel::addInto(std::span<float> target, const float* from, float gain) const noexcept {
    for (std::size_t at = 0; at < target.size(); ++at) {
        target[at] += from[at] * gain * (from_ + (slope_ * static_cast<float>(at / 2)));
    }
}

} // namespace rawframe::audio
