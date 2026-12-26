#include "rawframe/render_canvas_gpu/loading.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace rawframe::render_canvas_gpu {

namespace {

float secondsOf(execution::MonotonicDuration span) noexcept {
    return static_cast<float>(static_cast<double>(span.nanoseconds) / 1e9);
}

/// The color of a `0xRRGGBBAA`, its alpha aside, in linear light times `alpha`.
std::array<float, 3> linearOf(std::uint32_t color, float alpha) noexcept {
    std::array<float, 3> linear{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const float kCoded = static_cast<float>((color >> (24 - (8 * channel))) & 0xFFU) / 255;
        linear.at(channel) =
            alpha * (kCoded <= 0.04045F ? kCoded / 12.92F : std::pow((kCoded + 0.055F) / 1.055F, 2.4F));
    }
    return linear;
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
    if (!over_.has_value()) {
        share_.left(left);
        if (over) {
            over_ = now;
        }
    }
    const execution::MonotonicDuration kFor = now - *began_;
    // One that ends before its bar would show goes without it.
    const bool kBar = kFor > kLoadingUntold && (known_ || kFor > kLoadingUnknown) &&
                      !(over_.has_value() && *over_ - *began_ < kLoadingUntold);
    const bool kFills = over_.has_value() && share_.share() == 1 && (picture_ != nullptr || kBar);
    // What is shown of the share follows the true one rather than jump with it.
    // Once all is there it goes the rest of its way first, and fades after that:
    // a loading does not end with its bar half way.
    drawn_ = kFills ? std::min(drawn_ + (kPassed / secondsOf(kLoadingFills)), 1.0F)
                    : drawn_ + ((share_.share() - drawn_) * (1 - std::exp(-kPassed * 8)));
    if (!whole_.has_value() && over_.has_value() && (!kFills || drawn_ == 1)) {
        whole_ = now;
    }
    const float kFades = picture_ != nullptr ? picture_->fade : secondsOf(kLoadingFades);
    const float kFading = !whole_.has_value() ? 0 : kFades > 0 ? secondsOf(now - *whole_) / kFades : 1;
    if (kFading >= 1) {
        gone_ = true;
        return nullptr;
    }
    strength_ = 1 - kFading;
    list_ = {};
    list_.clips.emplace_back();
    list_.gradients.emplace_back();
    list_.scale = scale;
    const std::array<float, 3> kGround = picture_ != nullptr ? linearOf(picture_->ground, 1) : kLoadingGround;
    add({.x = 0, .y = 0, .width = width, .height = height}, 0, {kGround[0], kGround[1], kGround[2], 1});
    if (picture_ != nullptr) {
        layers(secondsOf(kFor), width, height);
        return &list_;
    }
    if (kBar) {
        bar(secondsOf(kFor) - secondsOf(kLoadingUntold), width, height);
    }
    return &list_;
}

void LoadingScreen::add(ui::Rect rect, float radius, const std::array<float, 4>& fill) {
    list_.commands.push_back(
        {.kind = ui::DrawCommand::Kind::Box, .index = static_cast<std::uint32_t>(list_.boxes.size())});
    list_.boxes.push_back({.rect = rect, .radii = {radius, radius, radius, radius}, .fill = fill});
}

void LoadingScreen::layers(float seconds, float width, float height) {
    // A pixel of a view 1080 high, whatever this one is.
    const float kPixel = height / 1080;
    const auto kAt = [this, kPixel](const world_kest::LoadingExtent& extent, float whole) {
        const float kFrom = (extent.from.share * whole) + (extent.from.pixels * kPixel);
        return kFrom + (((extent.to.share * whole) + (extent.to.pixels * kPixel) - kFrom) * drawn_);
    };
    // What the layers on each have their shares of.
    std::vector<ui::Rect> frames;
    frames.reserve(picture_->layers.size());
    for (const world_kest::LoadingLayer& layer : picture_->layers) {
        const ui::Rect kOn = layer.on.has_value() ? frames[*layer.on] : ui::Rect{0, 0, width, height};
        const float kSway = layer.sway * kPixel * std::sin(seconds / layer.every * 2 * 3.14159265F);
        ui::Rect rect{.x = kOn.x + kAt(layer.x, kOn.width),
                      .y = kOn.y + kAt(layer.y, kOn.height) + kSway,
                      .width = kAt(layer.width, kOn.width),
                      .height = kAt(layer.height, kOn.height)};
        ui::Rect uv{.x = 0, .y = 0, .width = 1, .height = 1};
        const auto kShape = shapes_.find(layer.image);
        const bool kSeen = rect.width > 0 && rect.height > 0;
        if (kSeen && kShape != shapes_.end() && layer.fit != world_kest::LoadingFit::Fill) {
            const bool kCover = layer.fit == world_kest::LoadingFit::Cover;
            // The whole image in its own shape, about the layer's middle.
            const float kOther = rect.height * kShape->second;
            const float kWide = kCover ? std::max(rect.width, kOther) : std::min(rect.width, kOther);
            const float kHigh = kWide / kShape->second;
            const ui::Rect kWhole{.x = rect.x + ((rect.width - kWide) / 2),
                                  .y = rect.y + ((rect.height - kHigh) / 2),
                                  .width = kWide,
                                  .height = kHigh};
            frames.push_back(kWhole);
            if (kCover) {
                uv = {.x = (rect.x - kWhole.x) / kWide,
                      .y = (rect.y - kWhole.y) / kHigh,
                      .width = rect.width / kWide,
                      .height = rect.height / kHigh};
            } else {
                rect = kWhole;
            }
        } else {
            frames.push_back(rect);
        }
        if (!kSeen) {
            continue;
        }
        const float kAlpha = static_cast<float>(layer.color & 0xFFU) / 255;
        const std::array<float, 3> kColor = linearOf(layer.color, kAlpha);
        const std::array<float, 4> kTint = {kColor[0], kColor[1], kColor[2], kAlpha};
        if (layer.image == 0) {
            add(rect, 0, kTint);
            continue;
        }
        list_.commands.push_back(
            {.kind = ui::DrawCommand::Kind::Image, .index = static_cast<std::uint32_t>(list_.images.size())});
        list_.images.push_back({.rect = rect, .image = layer.image, .uv = uv, .tint = kTint});
    }
}

void LoadingScreen::bar(float told, float width, float height) {
    // It comes in a fifth of a second.
    const float kBar = std::min(told * 5, 1.0F);
    const float kLength = std::min(width * 0.4F, 320.0F);
    constexpr float kThick = 3;
    const float kX = (width - kLength) / 2;
    const float kY = height * 0.86F;
    add({.x = kX, .y = kY, .width = kLength, .height = kThick}, kThick / 2, white(0.10F * kBar));
    add({.x = kX, .y = kY, .width = std::max(kLength * drawn_, kThick), .height = kThick},
        kThick / 2,
        white(0.75F * kBar));
    // A light runs along it, so that it moves while one thing takes long. It is
    // faint at both ends, where it would come and go at once.
    const float kAlong = std::fmod(told / 1.6F, 1.0F);
    const float kLight = kLength * 0.12F;
    add({.x = kX + ((kLength - kLight) * kAlong), .y = kY, .width = kLight, .height = kThick},
        kThick / 2,
        white(0.35F * kBar * std::sin(kAlong * 3.14159265F)));
}

} // namespace rawframe::render_canvas_gpu
