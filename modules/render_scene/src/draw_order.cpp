#include "draw_order.h"

#include <algorithm>
#include <numeric>
#include <span>

namespace rawframe::render_scene {

void DrawOrder::rank(const SceneFrame& frame, const std::vector<bool>& translucent) {
    // A program is its material's alone, so it is known by the material's place; the
    // engine's own program, nought, first.
    const auto kProgramOf = [&frame](std::uint32_t material) {
        return frame.programs[material] != nullptr ? material : 0U;
    };
    std::vector<std::uint32_t> materials(frame.textures.size());
    std::iota(materials.begin(), materials.end(), 0U);
    const auto kBefore = [&](std::uint32_t left, std::uint32_t right) {
        const std::uint32_t kLeft = kProgramOf(left);
        const std::uint32_t kRight = kProgramOf(right);
        return kLeft != kRight ? kLeft < kRight : frame.textures[left] < frame.textures[right];
    };
    std::ranges::sort(materials, kBefore);
    ranks_.assign(materials.size(), 0);
    last_ = 0;
    for (std::size_t at = 0; at < materials.size(); ++at) {
        last_ += at > 0 && kBefore(materials[at - 1], materials[at]) ? 1 : 0;
        ranks_[materials[at]] = last_;
    }
    ++last_;
    for (std::size_t at = 0; at < ranks_.size(); ++at) {
        ranks_[at] = translucent[at] ? last_ : ranks_[at];
    }
}

void DrawOrder::rankAs(const DrawOrder& other) {
    ranks_ = other.ranks_;
    last_ = other.last_;
}

std::size_t DrawOrder::sort(std::vector<SceneDraw>& draws) {
    const auto kRankOf = [this](const SceneDraw& draw) {
        return ranks_[draw.material < ranks_.size() ? draw.material : 0];
    };
    places_.assign(static_cast<std::size_t>(last_) + 2, 0);
    for (const SceneDraw& draw : draws) {
        ++places_[kRankOf(draw) + 1];
    }
    std::partial_sum(places_.begin(), places_.end(), places_.begin());
    const std::size_t kOpaque = places_[last_];
    sorted_.resize(draws.size());
    for (const SceneDraw& draw : draws) {
        sorted_[places_[kRankOf(draw)]++] = draw;
    }
    draws.swap(sorted_);
    const std::span<SceneDraw> kTranslucent = std::span{draws}.subspan(kOpaque);
    const auto kAway = [](const SceneDraw& draw) {
        return (draw.model[12] * draw.model[12]) + (draw.model[13] * draw.model[13]) +
               (draw.model[14] * draw.model[14]);
    };
    std::ranges::stable_sort(kTranslucent, [&kAway](const SceneDraw& left, const SceneDraw& right) {
        return kAway(left) > kAway(right);
    });
    return kTranslucent.size();
}

} // namespace rawframe::render_scene
