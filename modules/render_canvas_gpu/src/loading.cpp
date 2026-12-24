#include "rawframe/render_canvas_gpu/loading.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace rawframe::render_canvas_gpu {

namespace {

/// Linear, as a list's colors are.
constexpr std::array<float, 3> kGround = {0.006F, 0.007F, 0.009F};

float secondsOf(execution::MonotonicDuration span) noexcept {
    return static_cast<float>(static_cast<double>(span.nanoseconds) / 1e9);
}

/// White, so strong, with premultiplied alpha.
std::array<float, 4> white(float alpha) noexcept {
    return {alpha, alpha, alpha, alpha};
}

} // namespace

void LoadingShare::left(std::uint32_t things) noexcept {
    if (things < left_) {
        share_ += (1 - share_) * (static_cast<float>(left_ - things) / static_cast<float>(left_));
    }
    left_ = things;
    if (things == 0) {
        share_ = 1;
    }
}

const ui::DrawList* LoadingScreen::at(
    execution::MonotonicInstant now, std::uint32_t left, bool over, float width, float height, float scale) {
    if (gone_) {
        return nullptr;
    }
    // Whole before it was ever seen: a flash of its ground would be all.
    if (!began_.has_value() && over) {
        gone_ = true;
        return nullptr;
    }
    began_ = began_.value_or(now);
    const float kPassed = secondsOf(now - last_.value_or(now));
    last_ = now;
    if (!whole_.has_value()) {
        share_.left(left);
        if (over) {
            whole_ = now;
        }
    }
    const float kFading = whole_.has_value() ? secondsOf(now - *whole_) / secondsOf(kLoadingFades) : 0;
    if (kFading >= 1) {
        gone_ = true;
        return nullptr;
    }
    const float kOver = 1 - kFading;
    list_ = {};
    list_.clips.emplace_back();
    list_.gradients.emplace_back();
    list_.scale = scale;
    const auto kAdd = [this](ui::Rect rect, float radius, std::array<float, 4> fill) {
        list_.commands.push_back(
            {.kind = ui::DrawCommand::Kind::Box, .index = static_cast<std::uint32_t>(list_.boxes.size())});
        list_.boxes.push_back({.rect = rect, .radii = {radius, radius, radius, radius}, .fill = fill});
    };
    kAdd({.x = 0, .y = 0, .width = width, .height = height},
         0,
         {kGround[0] * kOver, kGround[1] * kOver, kGround[2] * kOver, kOver});
    const float kTold = secondsOf(now - *began_) - secondsOf(kLoadingUntold);
    // One that ends before its bar would show goes without it.
    if (kTold <= 0 || (whole_.has_value() && *whole_ - *began_ < kLoadingUntold)) {
        return &list_;
    }
    // The bar comes in a fifth of a second, and follows the share rather than
    // jump with it.
    const float kBar = std::min(kTold * 5, 1.0F) * kOver;
    drawn_ += (share_.share() - drawn_) * (1 - std::exp(-kPassed * 8));
    const float kLength = std::min(width * 0.4F, 320.0F);
    constexpr float kThick = 3;
    const float kX = (width - kLength) / 2;
    const float kY = height * 0.86F;
    kAdd({.x = kX, .y = kY, .width = kLength, .height = kThick}, kThick / 2, white(0.10F * kBar));
    kAdd({.x = kX, .y = kY, .width = std::max(kLength * drawn_, kThick), .height = kThick},
         kThick / 2,
         white(0.75F * kBar));
    // A light runs along it, so that it moves while one thing takes long. It is
    // faint at both ends, where it would come and go at once.
    const float kAlong = std::fmod(kTold / 1.6F, 1.0F);
    const float kLight = kLength * 0.12F;
    kAdd({.x = kX + ((kLength - kLight) * kAlong), .y = kY, .width = kLight, .height = kThick},
         kThick / 2,
         white(0.35F * kBar * std::sin(kAlong * 3.14159265F)));
    return &list_;
}

} // namespace rawframe::render_canvas_gpu
