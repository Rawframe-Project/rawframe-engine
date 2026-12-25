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
/// Those a resting mirror takes to be told of, if the first of them sees it.
constexpr std::uint64_t kMirrorFrames = 8;

/// Whether `last` is `frame` but for what changes with time alone, which it
/// takes from it; `held`, for what an edited World's time plays too.
bool same(SceneFrame& last, const SceneFrame& frame, bool held) {
    last.time = frame.time;
    // Nothing of it is drawn: a model may move behind the camera.
    last.named = frame.named;
    last.temporal.jitter = frame.temporal.jitter;
    last.temporal.history = frame.temporal.history;
    last.metering.elapsed = frame.metering.elapsed;
    last.metering.snap = frame.metering.snap;
    last.mirrorsSeen = frame.mirrorsSeen;
    // An edited World's wind is its document's, but for how far it has
    // carried its gusts; elsewhere nothing drawn here reads any of it.
    if (held) {
        for (std::size_t at = 0; at < frame.wind.size(); ++at) {
            last.wind.at(at).drift = frame.wind.at(at).drift;
        }
    } else {
        last.wind = frame.wind;
        last.moved = frame.moved;
    }
    // An edited World's emitters and skinned poses are time's too: they
    // play on the client while the documents stand.
    if (held) {
        last.clouds.place = frame.clouds.place;
        last.particles = frame.particles;
        last.palette = frame.palette;
    }
    return last == frame;
}

} // namespace

bool movesWithTime(const SceneFrame& frame) noexcept {
    // What only a mirror shows moves the picture as well.
    if (frame.mirror.has_value() && movesWithTime(*frame.mirror->frame)) {
        return true;
    }
    // A trail's or a beam's points are the frame's own, compared as the
    // rest is; an emitter's particles move every frame.
    if (!frame.particles.emitters.empty() || !frame.postProcesses.empty()) {
        return true;
    }
    // Stars that flicker; clouds that drift are elsewhere in the next frame.
    if (frame.stars.luminance > 0 && frame.stars.twinkle > 0) {
        return true;
    }
    const auto kPrograms = [&frame](std::uint32_t material) {
        return material < frame.programs.size() && frame.programs[material] != nullptr;
    };
    // A shadow moves with time where the program moves its caster's vertices, or
    // cuts holes into it, in view or not. What it works out of a color is not
    // in the shadow.
    const auto kCasts = [&](const std::vector<SceneDraw>& casters) {
        return std::ranges::any_of(casters, [&](const SceneDraw& caster) {
            return kPrograms(caster.material) && (frame.programs[caster.material]->moves ||
                                                  frame.programs[caster.material]->blend != material::Blend::Opaque);
        });
    };
    return std::ranges::any_of(frame.draws,
                               [&](const SceneDraw& draw) {
                                   return kPrograms(draw.material);
                               }) ||
           kCasts(frame.shadows.casters) || kCasts(frame.lightShadows.casters) ||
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
        shown_.reset();
        stood_ = 0;
        stoodSeconds_ = 0;
        return false;
    }
    // The mirror's frame is the scene's own and queued over, so it is kept
    // and compared beside the view's.
    const bool kStands =
        last_.has_value() && same(*last_, frame, timeHeld_) &&
        (!frame.mirror.has_value() || (shown_.has_value() && same(*shown_, *frame.mirror->frame, timeHeld_)));
    if (kStands && whole) {
        ++stood_;
        stoodSeconds_ += frame.metering.elapsed;
    } else {
        stood_ = 0;
        stoodSeconds_ = 0;
        last_ = frame;
        shown_ = frame.mirror.has_value() ? std::optional{*frame.mirror->frame} : std::nullopt;
    }
    // An edited World's exposure is time's too, and one that takes no step
    // (a render texture's view) adapts to nothing it waits for.
    if (frame.metering.enabled && !timeHeld_ && frame.metering.elapsed > 0 && stoodSeconds_ < kMeteringSeconds) {
        return false;
    }
    if (frame.temporal.enabled) {
        return stood_ >= kTemporalFrames;
    }
    return stood_ >= (std::ranges::any_of(frame.mirrorsAsked, &MirrorAsked::rests) ? kMirrorFrames : 1);
}

} // namespace rawframe::render_scene
