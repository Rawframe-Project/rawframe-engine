#include "rawframe/render_scene/still.h"

#include <algorithm>

namespace rawframe::render_scene {

namespace {

/// A temporal resolve's frames: it keeps a tenth of each, so after four of
/// its jitter's sequences (temporalJitter) a thirtieth is left of the first,
/// a single sample a pixel and hard at every edge.
constexpr std::uint64_t kTemporalFrames = 32;
/// An adapting exposure's: three seconds of its adaptation, however many
/// frames a device takes to give them: sixty a second at most a
/// quarter of a second each, as the metering steps.
constexpr double kMeteringSeconds = 3;

} // namespace

bool movesWithTime(const SceneFrame& frame) noexcept {
    // A trail's or a beam's points are the frame's own, compared as the
    // rest is; an emitter's particles move every frame.
    if (!frame.particles.emitters.empty() || !frame.postProcesses.empty()) {
        return true;
    }
    const auto kPrograms = [&frame](std::uint32_t material) {
        return material < frame.programs.size() && frame.programs[material] != nullptr;
    };
    return std::ranges::any_of(frame.draws,
                               [&](const SceneDraw& draw) {
                                   return kPrograms(draw.material);
                               }) ||
           std::ranges::any_of(frame.covers,
                               [&](const SceneCover& cover) {
                                   return std::ranges::any_of(cover.materials, [&](const auto& each) {
                                       return kPrograms(each.second);
                                   });
                               }) ||
           std::ranges::any_of(frame.stands, [&](const SceneStand& stand) {
               return std::ranges::any_of(stand.materials, [&](const auto& each) {
                   return kPrograms(each.second);
               });
           });
}

bool Stillness::still(const SceneFrame& frame, bool whole) {
    // Never still, so no copy is kept to compare the next with: a game's
    // frame is large, and this one is made every time.
    if (!timeHeld_ && movesWithTime(frame)) {
        last_.reset();
        stood_ = 0;
        stoodSeconds_ = 0;
        return false;
    }
    bool same = false;
    if (last_.has_value()) {
        // What changes with time alone is taken as the frame's, so the rest
        // is what decides.
        last_->time = frame.time;
        // An edited World's wind is its document's, but for how far it has
        // carried its gusts; elsewhere nothing drawn here reads any of it.
        if (timeHeld_) {
            for (std::size_t at = 0; at < frame.wind.size(); ++at) {
                last_->wind.at(at).drift = frame.wind.at(at).drift;
            }
        } else {
            last_->wind = frame.wind;
        }
        last_->temporal.jitter = frame.temporal.jitter;
        last_->temporal.history = frame.temporal.history;
        last_->metering.elapsed = frame.metering.elapsed;
        last_->metering.snap = frame.metering.snap;
        // An edited World's emitters and skinned poses are time's too: they
        // play on the client while the documents stand.
        if (timeHeld_) {
            last_->particles = frame.particles;
            last_->palette = frame.palette;
        }
        same = *last_ == frame;
    }
    if (same && whole) {
        ++stood_;
        stoodSeconds_ += frame.metering.elapsed;
    } else {
        stood_ = 0;
        stoodSeconds_ = 0;
        last_ = frame;
    }
    // An edited World's exposure is time's too, and one that takes no step
    // (a render texture's view) adapts to nothing it waits for.
    if (frame.metering.enabled && !timeHeld_ && frame.metering.elapsed > 0 && stoodSeconds_ < kMeteringSeconds) {
        return false;
    }
    return stood_ >= (frame.temporal.enabled ? kTemporalFrames : 1);
}

} // namespace rawframe::render_scene
