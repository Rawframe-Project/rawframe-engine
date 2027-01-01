// The mixer against the validation list: levels, pans, and faders as
// declared, faders and stops that never step, sends before and after the
// fader, a filter and a delay doing what they say, finite voices, plays and
// stops on the frame asked, and a mix thread rendering while the owner plays
// and stops (ThreadSanitizer runs this in the full check).

#include "rawframe/audio/errors.h"
#include "rawframe/audio/hrtf.h"
#include "rawframe/audio/mixer.h"
#include "rawframe/test/files.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

#if RAWFRAME_THREADS
#include <thread>
#endif

using namespace rawframe;
using namespace rawframe::audio;

namespace {

constexpr std::size_t kMaster = 0;
constexpr std::size_t kMusic = 1;
constexpr std::size_t kEffects = 2;
constexpr std::size_t kEchoes = 3;

/// master <- music, effects (sending to echoes before its fader), echoes.
Layout layout(std::vector<Effect> musicEffects = {}, std::vector<Effect> echoEffects = {}) {
    Layout made;
    made.buses.push_back(Bus{.id = 1, .name = "master", .role = Role::Master, .parent = 0});
    made.buses.push_back(
        Bus{.id = 2, .name = "music", .role = Role::Music, .effects = std::move(musicEffects), .parent = 0});
    made.buses.push_back(Bus{.id = 3,
                             .name = "effects",
                             .role = Role::Sfx,
                             .sends = {Send{.target = kEchoes, .level = 0, .position = SendPosition::PreFader}},
                             .parent = 0});
    made.buses.push_back(Bus{.id = 4, .name = "echoes", .effects = std::move(echoEffects), .parent = 0});
    return made;
}

std::shared_ptr<const Clip> constant(float value, std::size_t frames, std::uint32_t channels = 1) {
    auto clip = std::make_shared<Clip>();
    clip->channels = channels;
    clip->samples.assign(frames * channels, value);
    return clip;
}

std::shared_ptr<const Clip> sine(float hertz, std::size_t frames) {
    auto clip = std::make_shared<Clip>();
    for (std::size_t frame = 0; frame < frames; ++frame) {
        clip->samples.push_back(
            std::sin(2.0F * std::numbers::pi_v<float> * hertz * static_cast<float>(frame) / 48'000.0F));
    }
    return clip;
}

std::vector<float> render(Mixer& mixer, std::size_t frames) {
    std::vector<float> out(frames * 2);
    mixer.render(out);
    return out;
}

bool near(float value, float expected, float tolerance = 1e-4F) {
    return std::abs(value - expected) <= tolerance;
}

float rmsLeft(const std::vector<float>& out, std::size_t from) {
    float power = 0;
    std::size_t count = 0;
    for (std::size_t index = from * 2; index < out.size(); index += 2) {
        power += out[index] * out[index];
        ++count;
    }
    return std::sqrt(power / static_cast<float>(count));
}

} // namespace

RAWFRAME_TEST(LevelsPansAndFadersAreAsDeclared) {
    auto mixer = *Mixer::create(layout(), {});
    // One channel at the centre: constant power, each side 1/sqrt(2).
    const auto kPlay = mixer->play(constant(0.5F, 48'000), {.bus = kMusic});
    RAWFRAME_EXPECT(kPlay.has_value());
    auto out = render(*mixer, 512);
    RAWFRAME_EXPECT(near(out[0], 0.5F / std::numbers::sqrt2_v<float>) && near(out[1], out[0]));
    // Hard right: nothing on the left.
    RAWFRAME_EXPECT(mixer->play(constant(0.25F, 48'000), {.bus = kMusic, .pan = 1}).has_value());
    out = render(*mixer, 256);
    RAWFRAME_EXPECT(near(out[0], 0.5F / std::numbers::sqrt2_v<float>) &&
                    near(out[1], (0.5F / std::numbers::sqrt2_v<float>)+0.25F));
    // What is no number changes nothing.
    mixer->setVolume(*kPlay, std::numeric_limits<float>::quiet_NaN());
    mixer->setBusVolume(kMusic, std::numeric_limits<float>::quiet_NaN());
    RAWFRAME_EXPECT(!mixer->play(constant(0.5F, 480), {.volume = std::numeric_limits<float>::quiet_NaN()}).has_value());
    static_cast<void>(render(*mixer, 256));
    // The music fader down 6 dB: ramped across one block, then held.
    mixer->setBusVolume(kMusic, -6);
    out = render(*mixer, 256);
    RAWFRAME_EXPECT(near(out[0], 0.5F / std::numbers::sqrt2_v<float>));
    float largestStep = 0;
    for (std::size_t index = 2; index < out.size(); index += 2) {
        largestStep = std::max(largestStep, std::abs(out[index] - out[index - 2]));
    }
    RAWFRAME_EXPECT(largestStep < 0.002F);
    out = render(*mixer, 256);
    RAWFRAME_EXPECT(near(out[0], gainOf(-6) * 0.5F / std::numbers::sqrt2_v<float>));
    // Muted: silence after one ramped block. The meter saw the last block.
    mixer->setBusMuted(kMusic, true);
    static_cast<void>(render(*mixer, 256));
    out = render(*mixer, 256);
    RAWFRAME_EXPECT(out[0] == 0 && out[511] == 0 && mixer->meter(kMaster).peakLeft == 0);
    mixer->setBusMuted(kMusic, false);
    static_cast<void>(render(*mixer, 512));
    RAWFRAME_EXPECT(near(mixer->meter(kMusic).peakLeft, gainOf(-6) * 0.5F / std::numbers::sqrt2_v<float>) &&
                    near(mixer->meter(kMusic).rmsLeft, mixer->meter(kMusic).peakLeft));
}

RAWFRAME_TEST(AMixPastFullScaleIsCounted) {
    auto mixer = *Mixer::create(layout(), {});
    const auto kLoud = constant(0.9F, 480, 2);
    RAWFRAME_EXPECT(mixer->play(kLoud, {.bus = kMusic}).has_value());
    static_cast<void>(render(*mixer, 480));
    RAWFRAME_EXPECT(mixer->pastFullScale().frames == 0);
    // Two of them, for as long as they sound.
    for (int each = 0; each < 2; ++each) {
        RAWFRAME_EXPECT(mixer->play(kLoud, {.bus = kMusic}).has_value());
    }
    static_cast<void>(render(*mixer, 960));
    const PastFullScale kPast = mixer->pastFullScale();
    RAWFRAME_EXPECT(kPast.frames > 200 && kPast.frames <= 480 && kPast.peak > 1.2F && kPast.peak < 1.81F);
    // What is no number is told apart, and hides nothing of the rest.
    RAWFRAME_EXPECT(kPast.broken == 0);
    auto wrong = std::make_shared<Clip>();
    wrong->samples.assign(480, 0.1F);
    wrong->samples[100] = std::numeric_limits<float>::quiet_NaN();
    RAWFRAME_EXPECT(mixer->play(std::shared_ptr<const Clip>{wrong}, {.bus = kMusic}).has_value());
    static_cast<void>(render(*mixer, 960));
    RAWFRAME_EXPECT(mixer->pastFullScale().broken >= 1 && mixer->pastFullScale().broken <= 4 &&
                    mixer->pastFullScale().frames == kPast.frames);
}

RAWFRAME_TEST(APanMovesAcrossABlock) {
    auto mixer = *Mixer::create(layout(), {});
    const auto kPlay = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .pan = -1});
    static_cast<void>(render(*mixer, 256));
    mixer->setPan(kPlay, 1);
    // A camera's cut: from hard left to hard right.
    const auto kOut = render(*mixer, 256);
    float largestStep = 0;
    for (std::size_t index = 2; index < kOut.size(); ++index) {
        largestStep = std::max(largestStep, std::abs(kOut[index] - kOut[index - 2]));
    }
    RAWFRAME_EXPECT(near(kOut[0], 0.5F) && near(kOut[1], 0) && largestStep < 0.005F);
    const auto kAfter = render(*mixer, 1);
    RAWFRAME_EXPECT(near(kAfter[0], 0) && near(kAfter[1], 0.5F));
}

RAWFRAME_TEST(AVoicesHighsFadeOverItsAir) {
    // The left channel's peak over the last 2,048 frames of a 12 kHz and a
    // 200 Hz tone a second long, played through `meters` of air.
    const auto kLevel = [](float hertz, float meters, std::uint32_t rate) {
        auto mixer = *Mixer::create(layout(), {.rate = rate});
        auto clip = std::make_shared<Clip>();
        clip->rate = rate;
        for (std::uint32_t frame = 0; frame < rate; ++frame) {
            clip->samples.push_back(std::sin(2.0F * std::numbers::pi_v<float> * hertz * static_cast<float>(frame) /
                                             static_cast<float>(rate)));
        }
        RAWFRAME_EXPECT(mixer->play(clip, {.bus = kMusic, .airDistance = meters}).has_value());
        static_cast<void>(render(*mixer, rate / 2));
        const auto kOut = render(*mixer, 2048);
        float peak = 0;
        for (std::size_t index = 0; index < kOut.size(); index += 2) {
            peak = std::max(peak, std::abs(kOut[index]));
        }
        return 20.0F * std::log10(std::max(peak, 1e-9F));
    };
    const float kHigh = kLevel(12'000, 0, 48'000);
    const float kHighFar = kLevel(12'000, 100, 48'000);
    const float kLow = kLevel(200, 0, 48'000);
    const float kLowFar = kLevel(200, 100, 48'000);
    // Measured: 23.6 dB down at 12 kHz, 0.14 dB at 200 Hz.
    RAWFRAME_EXPECT(near(kHighFar - kHigh, -23.6F, 1.5F) && near(kLowFar - kLow, -0.14F, 0.1F));
    // As well in a mixer at 30 kHz: 4 kHz over 100 m, 3.3 dB at 48 kHz and 2.6 there.
    // At 16 kHz none.
    RAWFRAME_EXPECT(near(kLevel(4'000, 100, 30'000) - kLevel(4'000, 0, 30'000), -3, 0.8F));
    RAWFRAME_EXPECT(near(kLevel(2'000, 100, 16'000), kLevel(2'000, 0, 16'000), 0.05F));

    // Air given while playing, then taken back to nought: the highs fall,
    // then come back whole, the filter flat.
    auto mixer = *Mixer::create(layout(), {});
    const auto kPlay = mixer->play(sine(12'000, 96'000), {.bus = kMusic, .loop = true});
    RAWFRAME_EXPECT(kPlay.has_value());
    if (!kPlay.has_value()) {
        return;
    }
    const auto kPeak = [&mixer] {
        static_cast<void>(render(*mixer, 4096));
        const auto kOut = render(*mixer, 2048);
        float peak = 0;
        for (std::size_t index = 0; index < kOut.size(); index += 2) {
            peak = std::max(peak, std::abs(kOut[index]));
        }
        return peak;
    };
    const float kFull = kPeak();
    mixer->setAirDistance(*kPlay, 100);
    const float kFaded = kPeak();
    mixer->setAirDistance(*kPlay, 0);
    const float kBack = kPeak();
    RAWFRAME_EXPECT(kFaded < kFull * 0.3F && near(kBack, kFull, 1e-3F));
    // Negative and not finite change nothing.
    mixer->setAirDistance(*kPlay, -1);
    mixer->setAirDistance(*kPlay, std::numeric_limits<float>::quiet_NaN());
    RAWFRAME_EXPECT(near(kPeak(), kFull, 1e-3F));
}

RAWFRAME_TEST(AnOccludedVoiceIsHeardThroughWhatHidesIt) {
    // The left channel's peak, in decibels, over the last 2,048 frames of a
    // tone a second long played with `occlusion`.
    const auto kLevel = [](float hertz, Occlusion occlusion, std::uint32_t rate) {
        auto mixer = *Mixer::create(layout(), {.rate = rate});
        auto clip = std::make_shared<Clip>();
        clip->rate = rate;
        for (std::uint32_t frame = 0; frame < rate; ++frame) {
            clip->samples.push_back(std::sin(2.0F * std::numbers::pi_v<float> * hertz * static_cast<float>(frame) /
                                             static_cast<float>(rate)));
        }
        RAWFRAME_EXPECT(mixer->play(clip, {.bus = kMusic, .occlusion = occlusion}).has_value());
        static_cast<void>(render(*mixer, rate / 2));
        const auto kOut = render(*mixer, 2048);
        float peak = 0;
        for (std::size_t index = 0; index < kOut.size(); index += 2) {
            peak = std::max(peak, std::abs(kOut[index]));
        }
        return 20.0F * std::log10(std::max(peak, 1e-9F));
    };
    // Hidden whole behind a wall that lets a tenth of the highs through.
    const Occlusion kHighsStopped{.hidden = 1, .transmission = {1, 1, 0.1F}};
    const float kHigh = kLevel(12'000, {}, 48'000);
    const float kLow = kLevel(200, {}, 48'000);
    const float kHighBehind = kLevel(12'000, kHighsStopped, 48'000);
    const float kLowBehind = kLevel(200, kHighsStopped, 48'000);
    // Half hidden behind one that lets nothing through.
    const float kLowHalf = kLevel(200, {.hidden = 0.5F, .transmission = {0, 0, 0}}, 48'000);
    // Measured: 19.85 dB down at 12 kHz, 0.12 dB at 200 Hz (the band
    // equalizer's fit), and 6.02 dB half hidden.
    RAWFRAME_EXPECT(near(kHighBehind - kHigh, -20, 1) && near(kLowBehind - kLow, -0.12F, 0.1F) &&
                    near(kLowHalf - kLow, -6.02F, 0.1F));
    // Out of range, a clear path; hidden as well in a mixer at the lowest rate.
    RAWFRAME_EXPECT(near(kLevel(200, {.hidden = 2, .transmission = {0, 0, 0}}, 48'000), kLow));
    RAWFRAME_EXPECT(
        near(kLevel(200, {.hidden = 0.5F, .transmission = {0, 0, 0}}, 8'000) - kLevel(200, {}, 8'000), -6.02F, 0.1F));

    // Hidden while playing, then clear again: the tone falls, then comes back
    // whole; values out of range change nothing.
    auto mixer = *Mixer::create(layout(), {});
    const auto kPlay = mixer->play(sine(12'000, 96'000), {.bus = kMusic, .loop = true});
    RAWFRAME_EXPECT(kPlay.has_value());
    if (!kPlay.has_value()) {
        return;
    }
    const auto kPeak = [&mixer] {
        static_cast<void>(render(*mixer, 4096));
        const auto kOut = render(*mixer, 2048);
        float peak = 0;
        for (std::size_t index = 0; index < kOut.size(); index += 2) {
            peak = std::max(peak, std::abs(kOut[index]));
        }
        return peak;
    };
    const float kFull = kPeak();
    mixer->setOcclusion(*kPlay, kHighsStopped);
    const float kHidden = kPeak();
    mixer->setOcclusion(*kPlay, {});
    const float kBack = kPeak();
    RAWFRAME_EXPECT(kHidden < kFull * 0.15F && near(kBack, kFull, 1e-3F));
    mixer->setOcclusion(*kPlay, {.hidden = std::numeric_limits<float>::quiet_NaN()});
    mixer->setOcclusion(*kPlay, {.hidden = 1, .transmission = {0, -1, 0}});
    RAWFRAME_EXPECT(near(kPeak(), kFull, 1e-3F));
}

RAWFRAME_TEST(WhatComesBeforeASoundingVoiceIsNoStep) {
    // A voice begun clear goes behind what lets a tenth of it through.
    auto mixer = *Mixer::create(layout(), {});
    const auto kPlay = mixer->play(constant(0.5F, 48'000), {.bus = kMusic});
    RAWFRAME_EXPECT(kPlay.has_value());
    if (!kPlay.has_value()) {
        return;
    }
    std::vector<float> out = render(*mixer, 2048);
    mixer->setOcclusion(*kPlay, {.hidden = 1, .transmission = {0.1F, 0.1F, 0.1F}});
    const std::vector<float> kAfter = render(*mixer, 2048);
    out.insert(out.end(), kAfter.begin(), kAfter.end());
    float largestStep = 0;
    for (std::size_t index = 2048; index < out.size(); index += 2) {
        largestStep = std::max(largestStep, std::abs(out[index] - out[index - 2]));
    }
    std::printf("from %.3f to %.3f, at most %.4f a frame\n", out[2048], out[out.size() - 2], largestStep);
    RAWFRAME_EXPECT(largestStep < 0.02F && std::abs(out[out.size() - 2]) < out[2048] * 0.15F);
}

RAWFRAME_TEST(APlacedVoiceIsHeardThroughTheHrtfSet) {
    // Maul Audio's SADIE II KU100 set, loaded at 48 and at 44.1 kHz.
    const std::string kRead = test::readFile(RAWFRAME_HRTF_SET);
    const auto kSet = std::as_bytes(std::span{kRead.data(), kRead.size()});
    const auto kAt48 = Hrtf::load(kSet, 48'000);
    const auto kAt44 = Hrtf::load(kSet, 44'100);
    RAWFRAME_EXPECT(kAt48.has_value() && kAt44.has_value());
    if (!kAt48.has_value() || !kAt44.has_value()) {
        return;
    }
    RAWFRAME_EXPECT((*kAt48)->rate() == 48'000 && (*kAt44)->rate() == 44'100 && (*kAt48)->directions() > 1'000 &&
                    (*kAt48)->name().contains("SADIE") && (*kAt48)->license().contains("Apache"));
    // Bytes cut short, flipped, or none, and rates out of range, are no set.
    const auto kRefused = [](std::span<const std::byte> bytes, std::uint32_t rate) {
        const auto kLoaded = Hrtf::load(bytes, rate);
        return !kLoaded.has_value() && kLoaded.error().code() == code(AudioError::BadHrtf);
    };
    std::string flipped = kRead;
    flipped[flipped.size() / 2] = static_cast<char>(flipped[flipped.size() / 2] ^ 0x40);
    RAWFRAME_EXPECT(kRefused(kSet.first(kSet.size() / 2), 48'000) &&
                    kRefused(std::as_bytes(std::span{flipped.data(), flipped.size()}), 48'000) &&
                    kRefused({}, 48'000) && kRefused(kSet, 7'999) && kRefused(kSet, 384'001));
    // A set is used at the rate it was loaded for.
    const auto kElsewhere = Mixer::create(layout(), {.rate = 44'100, .hrtf = *kAt48});
    RAWFRAME_EXPECT(!kElsewhere.has_value() && kElsewhere.error().code() == code(AudioError::BadHrtf));

    // Each ear's root mean square over the last 4,096 of 24,000 frames of a
    // 1 kHz tone, mono, from `place` (none: panned to the centre).
    const auto kEars = [](const std::shared_ptr<const Hrtf>& hrtf,
                          std::uint32_t rate,
                          std::optional<Place> place,
                          bool binaural = true) {
        auto mixer = *Mixer::create(layout(), {.rate = rate, .hrtf = hrtf});
        mixer->setBinaural(binaural);
        auto clip = std::make_shared<Clip>();
        clip->rate = rate;
        for (std::uint32_t frame = 0; frame < rate; ++frame) {
            clip->samples.push_back(0.5F * std::sin(2.0F * std::numbers::pi_v<float> * 1'000.0F *
                                                    static_cast<float>(frame) / static_cast<float>(rate)));
        }
        RAWFRAME_EXPECT(mixer->play(clip, {.bus = kMusic, .place = place}).has_value());
        const auto kOut = render(*mixer, 24'000);
        float left = 0;
        float right = 0;
        for (std::size_t frame = 24'000 - 4'096; frame < 24'000; ++frame) {
            left += kOut[frame * 2] * kOut[frame * 2];
            right += kOut[(frame * 2) + 1] * kOut[(frame * 2) + 1];
        }
        return std::pair{std::sqrt(left / 4'096.0F), std::sqrt(right / 4'096.0F)};
    };
    // Measured on the owner's Mac; Maul Audio's HRTF path is close across
    // platforms but not bit for bit, so each level is held to -50 dB of it.
    const auto kHeld = [](std::pair<float, float> ears, float left, float right) {
        return near(ears.first, left, left * 0.0032F) && near(ears.second, right, right * 0.0032F);
    };
    // Two meters to the right: the right ear 6.8 dB above the left; to the
    // left, the other way; ahead, nearly even (the dummy head's own
    // asymmetry). At 44.1 kHz the resampled set hears the same within
    // 0.12 percent.
    RAWFRAME_EXPECT(kHeld(kEars(*kAt48, 48'000, Place{.x = 2}), 0.189199F, 0.412035F));
    RAWFRAME_EXPECT(kHeld(kEars(*kAt48, 48'000, Place{.x = -2}), 0.416646F, 0.196513F));
    RAWFRAME_EXPECT(kHeld(kEars(*kAt48, 48'000, Place{.z = -2}), 0.252033F, 0.261485F));
    RAWFRAME_EXPECT(kHeld(kEars(*kAt44, 44'100, Place{.x = 2}), 0.189109F, 0.411553F));
    RAWFRAME_EXPECT(kHeld(kEars(*kAt44, 44'100, Place{.z = -2}), 0.252349F, 0.261731F));
    // Without a place, with binaural off, or without a set: panned to the
    // centre, a half of the tone's 0.354 each side, exactly as before.
    const float kCentred = 0.5F / std::numbers::sqrt2_v<float> / std::numbers::sqrt2_v<float>;
    for (const auto& [kLeft, kRight] : {kEars(*kAt48, 48'000, std::nullopt),
                                        kEars(*kAt48, 48'000, Place{.x = 2}, false),
                                        kEars(nullptr, 48'000, Place{.x = 2})}) {
        RAWFRAME_EXPECT(near(kLeft, kCentred, 1e-3F) && near(kRight, kCentred, 1e-3F));
    }

    // While playing: moved from the right to the left, its ears change sides;
    // binaural turned off, it is panned; a place not finite changes nothing;
    // a stereo clip is panned whatever its place.
    auto mixer = *Mixer::create(layout(), {.hrtf = *kAt48});
    RAWFRAME_EXPECT(mixer->binaural());
    const auto kPlay = mixer->play(sine(1'000, 96'000), {.bus = kMusic, .loop = true, .place = Place{.x = 2}});
    RAWFRAME_EXPECT(kPlay.has_value());
    if (!kPlay.has_value()) {
        return;
    }
    const auto kNow = [&mixer] {
        const auto kOut = render(*mixer, 8'192);
        float left = 0;
        float right = 0;
        for (std::size_t frame = 4'096; frame < 8'192; ++frame) {
            left += kOut[frame * 2] * kOut[frame * 2];
            right += kOut[(frame * 2) + 1] * kOut[(frame * 2) + 1];
        }
        return std::pair{std::sqrt(left / 4'096.0F), std::sqrt(right / 4'096.0F)};
    };
    const auto [kRightLeft, kRightRight] = kNow();
    RAWFRAME_EXPECT(kRightRight > 2 * kRightLeft);
    mixer->setPlace(*kPlay, Place{.x = -2});
    const auto [kLeftLeft, kLeftRight] = kNow();
    RAWFRAME_EXPECT(kLeftLeft > 2 * kLeftRight);
    mixer->setPlace(*kPlay, Place{.x = std::numeric_limits<float>::infinity()});
    const auto [kStillLeft, kStillRight] = kNow();
    RAWFRAME_EXPECT(near(kStillLeft, kLeftLeft, 1e-3F) && near(kStillRight, kLeftRight, 1e-3F));
    mixer->setBinaural(false);
    RAWFRAME_EXPECT(!mixer->binaural());
    const auto [kPannedLeft, kPannedRight] = kNow();
    RAWFRAME_EXPECT(near(kPannedLeft, kPannedRight, 1e-3F));
    mixer->setBinaural(true);
    const auto [kBackLeft, kBackRight] = kNow();
    RAWFRAME_EXPECT(near(kBackLeft, kLeftLeft, 1e-3F) && near(kBackRight, kLeftRight, 1e-3F));
    mixer->stop(*kPlay);
    static_cast<void>(render(*mixer, 1'024));
    mixer->collect();
    RAWFRAME_EXPECT(mixer->play(constant(0.5F, 48'000, 2), {.bus = kMusic, .place = Place{.x = 2}}).has_value());
    const auto kStereo = render(*mixer, 512);
    RAWFRAME_EXPECT(near(kStereo[510], 0.5F) && near(kStereo[511], 0.5F));
    // A placed voice played on a frame begins there: both ears are silent
    // before it and hear it through the set after.
    auto later = *Mixer::create(layout(), {.hrtf = *kAt48});
    RAWFRAME_EXPECT(later->play(sine(1'000, 96'000), {.bus = kMusic, .loop = true, .place = Place{.x = 2}, .at = 1'000})
                        .has_value());
    const auto kLater = render(*later, 8'192);
    float laterLeft = 0;
    float laterRight = 0;
    for (std::size_t frame = 4'096; frame < 8'192; ++frame) {
        laterLeft += kLater[frame * 2] * kLater[frame * 2];
        laterRight += kLater[(frame * 2) + 1] * kLater[(frame * 2) + 1];
    }
    RAWFRAME_EXPECT(std::all_of(kLater.begin(),
                                kLater.begin() + 2'000,
                                [](float sample) {
                                    return sample == 0;
                                }) &&
                    laterRight > 4 * laterLeft);
    // A mixer without a set is never binaural.
    auto plain = *Mixer::create(layout(), {});
    plain->setBinaural(true);
    RAWFRAME_EXPECT(!plain->binaural());
}

RAWFRAME_TEST(ARolesVolumeIsThePlayersOnTopOfItsBus) {
    auto mixer = *Mixer::create(layout(), {});
    RAWFRAME_EXPECT(mixer->play(constant(0.5F, 48'000), {.bus = kMusic}).has_value());
    const float kCentre = 0.5F / std::numbers::sqrt2_v<float>;
    static_cast<void>(render(*mixer, 256));
    // The music's own fader down 6, the player's music down 6 more: 12, a
    // block to ramp to it.
    mixer->setBusVolume(kMusic, -6);
    mixer->setRoleVolume(Role::Music, -6);
    static_cast<void>(render(*mixer, 256));
    RAWFRAME_EXPECT(near(render(*mixer, 256)[0], gainOf(-12) * kCentre));
    // The bus's own set again keeps the player's.
    mixer->setBusVolume(kMusic, 0);
    static_cast<void>(render(*mixer, 256));
    RAWFRAME_EXPECT(near(render(*mixer, 256)[0], gainOf(-6) * kCentre));
    // Past its range, held at -80; nought again, as declared.
    mixer->setRoleVolume(Role::Music, -500);
    static_cast<void>(render(*mixer, 256));
    RAWFRAME_EXPECT(near(render(*mixer, 256)[0], gainOf(-80) * kCentre));
    mixer->setRoleVolume(Role::Music, 0);
    static_cast<void>(render(*mixer, 256));
    RAWFRAME_EXPECT(near(render(*mixer, 256)[0], kCentre));
    // Another role's, none's, and one not finite leave the music alone.
    mixer->setRoleVolume(Role::Sfx, -20);
    mixer->setRoleVolume(Role::None, -20);
    mixer->setRoleVolume(Role::Music, std::numeric_limits<float>::quiet_NaN());
    static_cast<void>(render(*mixer, 256));
    RAWFRAME_EXPECT(near(render(*mixer, 256)[0], kCentre));
}

RAWFRAME_TEST(AMixInTheBackgroundFadesAndPlaysOnButForTheBusesThatAreHeardThere) {
    // Master <- music, effects <- (footsteps, sending to calls and to echoes), calls, echoes.
    Layout made = layout();
    made.buses[kEffects].sends.clear();
    made.buses.push_back(Bus{.id = 5, .name = "calls", .playsInBackground = true, .parent = 0});
    made.buses.push_back(
        Bus{.id = 6, .name = "footsteps", .sends = {Send{.target = 4}, Send{.target = kEchoes}}, .parent = kEffects});
    const float kCentre = 1 / std::numbers::sqrt2_v<float>;
    constexpr std::size_t kFade = 14'400;
    const auto kLast = [](Mixer& mixer, std::size_t frames) {
        const std::vector<float> kOut = render(mixer, frames);
        return kOut[kOut.size() - 2];
    };
    // Whichever bus a sound is in, and however it is sent, nothing of it is left; a call's
    // whole. Two of a footstep's three ways are its sends.
    struct Case {
        std::size_t bus;
        float before;
        float after;
    };
    for (const Case& each :
         {Case{kMusic, 1, 0}, Case{kMaster, 1, 0}, Case{kEffects, 1, 0}, Case{5, 3, 0}, Case{4, 1, 1}}) {
        auto mixer = *Mixer::create(made, {});
        mixer->setBackground(0);
        RAWFRAME_EXPECT(mixer->play(constant(0.125F, 96'000), {.bus = each.bus}).has_value());
        RAWFRAME_EXPECT(near(kLast(*mixer, 512), each.before * 0.125F * kCentre));
        mixer->setBackground(-80);
        // Even all the way, half of it at half the fade.
        const float kHalf = (each.before + each.after) / 2;
        RAWFRAME_EXPECT(near(kLast(*mixer, kFade / 2), kHalf * 0.125F * kCentre, 1e-3F));
        RAWFRAME_EXPECT(near(kLast(*mixer, kFade / 2), each.after * 0.125F * kCentre));
        mixer->setBackground(0);
        RAWFRAME_EXPECT(near(kLast(*mixer, kFade + 512), each.before * 0.125F * kCentre));
    }
    // Turned back on its way it goes on from there, never in a step.
    auto mixer = *Mixer::create(made, {});
    mixer->setBackground(0);
    RAWFRAME_EXPECT(mixer->play(constant(0.5F, 96'000), {.bus = kMusic}).has_value());
    static_cast<void>(render(*mixer, 512));
    float before = 0.5F * kCentre;
    float lowest = before;
    float largest = 0;
    for (const float kLevel : {-80.0F, 0.0F, -80.0F, 0.0F}) {
        mixer->setBackground(kLevel);
        const std::vector<float> kOut = render(*mixer, 1'000);
        for (std::size_t frame = 0; frame < 1'000; ++frame) {
            largest = std::max(largest, std::abs(kOut[frame * 2] - before));
            before = kOut[frame * 2];
            lowest = std::min(lowest, before);
        }
    }
    RAWFRAME_EXPECT(lowest < 0.48F * kCentre && largest < 1.0F / 14'400 && near(before, 0.5F * kCentre, 1e-3F));
    // A mix that is in the background from the first has no fade. One that begins while
    // nothing is heard is where it would be once it is.
    auto ramp = std::make_shared<Clip>();
    for (std::size_t frame = 0; frame < 96'000; ++frame) {
        ramp->samples.push_back(static_cast<float>(frame) / 96'000);
    }
    auto silent = *Mixer::create(made, {});
    silent->setBackground(-80);
    RAWFRAME_EXPECT(silent->play(ramp, {.bus = kMusic}).has_value());
    RAWFRAME_EXPECT(std::ranges::all_of(render(*silent, 24'000), [](float sample) {
        return sample == 0;
    }));
    silent->setBackground(0);
    RAWFRAME_EXPECT(near(kLast(*silent, 24'000), 0.5F * kCentre, 1e-3F));
}

RAWFRAME_TEST(PitchResamplesAndPlaybacksFinish) {
    auto mixer = *Mixer::create(layout(), {});
    // A clip of 1000 frames at an octave up lasts 500.
    auto ramp = std::make_shared<Clip>();
    for (int frame = 0; frame < 1000; ++frame) {
        ramp->samples.push_back(static_cast<float>(frame) / 1000.0F);
    }
    ramp->channels = 1;
    const auto kPlay = *mixer->play(ramp, {.bus = kMusic, .pitch = 2, .pan = -1});
    auto out = render(*mixer, 400);
    RAWFRAME_EXPECT(near(out[2 * 100], 200.0F / 1000.0F) && mixer->state(kPlay) == PlaybackState::Playing);
    out = render(*mixer, 400);
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(kPlay) == PlaybackState::Finished && out[2 * 150] == 0);
    // A looping clip plays on.
    const auto kLoop = *mixer->play(ramp, {.bus = kEffects, .loop = true});
    static_cast<void>(render(*mixer, 5000));
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(kLoop) == PlaybackState::Playing);
}

RAWFRAME_TEST(ABentToneStaysNearTheTrueOne) {
    // 3 kHz a sixteenth lower, round a loop of whole waves: what the voice gives
    // beside the tone itself.
    constexpr float kPitch = 0.9375F;
    auto mixer = *Mixer::create(layout(), {});
    RAWFRAME_EXPECT(
        mixer->play(sine(3'000, 1'600), {.bus = kMusic, .pitch = kPitch, .pan = -1, .loop = true}).has_value());
    const auto kOut = render(*mixer, 4'000);
    float furthest = 0;
    // The first frame has nothing before it to bend by.
    for (std::size_t frame = 2; frame < 4'000; ++frame) {
        const double kAt = std::fmod(static_cast<double>(frame) * double{kPitch}, 16.0);
        furthest =
            std::max(furthest, std::abs(kOut[frame * 2] - static_cast<float>(std::sin(std::numbers::pi / 8.0 * kAt))));
    }
    // A straight line between samples is off by 0.019.
    std::printf("off the tone by %.4f at most\n", furthest);
    RAWFRAME_EXPECT(furthest < 0.005F);
}

RAWFRAME_TEST(APitchToldOnceATickClimbsWithoutSteps) {
    // From one to two in three seconds, as an engine that a car's speed drives: by its own
    // pitch, by its bus's and the one's above, and with its Doppler, which each frame
    // changes. The frames and the device's blocks fall unevenly on the ticks.
    constexpr double kRate = 48'000;
    double worst = 0;
    enum class By : std::uint8_t {
        Sound,
        Buses,
        Doppler,
    };
    for (const By kBy : {By::Sound, By::Buses, By::Doppler}) {
        const auto kOther = [kBy](double seconds) {
            return kBy == By::Doppler ? 1 + (0.05 * seconds) : 1;
        };
        for (const int kTicks : {20, 30, 60}) {
            auto mixer = *Mixer::create(layout(), {});
            const auto kPlay = mixer->play(sine(1'000, 48'000 * 7), {.bus = kMusic});
            RAWFRAME_EXPECT(kPlay.has_value());
            std::vector<float> heard;
            std::size_t frameAt = 0;
            for (std::size_t frame = 0; heard.size() < 48'000 * 3;) {
                for (; frameAt <= heard.size(); frameAt += 784 + (16 * (++frame % 3))) {
                    const double kSeconds = static_cast<double>(frameAt) / kRate;
                    const auto kPitch =
                        static_cast<float>((1 + (std::floor(kSeconds * kTicks) / kTicks / 3)) * kOther(kSeconds));
                    if (kBy == By::Buses) {
                        RAWFRAME_EXPECT(mixer->setBusDrive(kMusic, 0, std::sqrt(kPitch)) &&
                                        mixer->setBusDrive(kMaster, 0, std::sqrt(kPitch)));
                    } else {
                        mixer->setPitch(*kPlay, kPitch);
                    }
                }
                const std::vector<float> kOut = render(*mixer, 512);
                for (std::size_t at = 0; at < kOut.size(); at += 2) {
                    heard.push_back(kOut[at]);
                }
            }
            // Four waves at a time, how many cents their pitch lies beside an even climb.
            std::vector<double> rises;
            for (std::size_t at = 24'000; at + 1 < heard.size(); ++at) {
                if (heard[at] < 0 && heard[at + 1] >= 0) {
                    rises.push_back(static_cast<double>(at) +
                                    (heard[at] / static_cast<double>(heard[at] - heard[at + 1])));
                }
            }
            std::vector<std::pair<double, double>> off;
            for (std::size_t at = 0; at + 4 < rises.size(); at += 4) {
                const double kPitch = 4 * kRate / (rises[at + 4] - rises[at]) / 1'000;
                const double kSeconds = (rises[at] + rises[at + 4]) / 2 / kRate;
                off.emplace_back(kSeconds, 1'200 * std::log2(kPitch / ((1 + (kSeconds / 3)) * kOther(kSeconds))));
            }
            // What is heard as a step: how far that goes within a hundredth of a second.
            double most = 0;
            for (std::size_t at = 0; at < off.size(); ++at) {
                for (std::size_t to = at; to < off.size() && off[to].first < off[at].first + 0.01; ++to) {
                    most = std::max(most, std::abs(off[to].second - off[at].second));
                }
            }
            std::printf("by %s, %d times a second: at most %.1f cents within 10 ms beside an even climb\n",
                        kBy == By::Sound   ? "its own pitch"
                        : kBy == By::Buses ? "its bus and the one above"
                                           : "its own and its Doppler",
                        kTicks,
                        most);
            worst = std::max(worst, most);
        }
    }
    RAWFRAME_EXPECT(worst < 4);
    // One that stood for long is there at once.
    auto mixer = *Mixer::create(layout(), {});
    const auto kPlay = mixer->play(constant(0.5F, 48'000), {.bus = kMusic});
    static_cast<void>(render(*mixer, 12'000));
    mixer->setPitch(*kPlay, 4);
    static_cast<void>(render(*mixer, 9'216));
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(*kPlay) == PlaybackState::Finished);
}

RAWFRAME_TEST(ALoopRepeatsItsRegion) {
    auto mixer = *Mixer::create(layout(), {});
    auto counting = std::make_shared<Clip>();
    for (int frame = 0; frame < 100; ++frame) {
        counting->samples.push_back(static_cast<float>(frame) / 100.0F);
    }
    // Into the region from the start, then round frames 50 to 59.
    const auto kPlay = *mixer->play(counting, {.bus = kMusic, .pan = -1, .loop = true, .loopStart = 50, .loopEnd = 60});
    const auto kOut = render(*mixer, 1000);
    RAWFRAME_EXPECT(near(kOut[2 * 45], 0.45F) && near(kOut[2 * 59], 0.59F) && near(kOut[2 * 60], 0.50F) &&
                    near(kOut[2 * 75], 0.55F) && near(kOut[2 * 999], 0.59F));
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(kPlay) == PlaybackState::Playing);
    // A region outside the clip is refused.
    RAWFRAME_EXPECT(!mixer->play(counting, {.bus = kMusic, .loop = true, .loopStart = 50, .loopEnd = 101}).has_value());
    RAWFRAME_EXPECT(!mixer->play(counting, {.bus = kMusic, .loop = true, .loopStart = 60, .loopEnd = 60}).has_value());
}

RAWFRAME_TEST(AStopFadesAndNeverClicks) {
    auto mixer = *Mixer::create(layout(), {});
    const auto kPlay = *mixer->play(constant(0.8F, 48'000), {.bus = kMusic});
    static_cast<void>(render(*mixer, 256));
    // No fade asked: the shortest fade, 5 ms at 48 kHz, 240 frames.
    mixer->stop(kPlay);
    RAWFRAME_EXPECT(mixer->state(kPlay) == PlaybackState::Stopping);
    const auto kOut = render(*mixer, 512);
    float largestStep = 0;
    for (std::size_t index = 2; index < kOut.size(); index += 2) {
        largestStep = std::max(largestStep, std::abs(kOut[index] - kOut[index - 2]));
    }
    RAWFRAME_EXPECT(largestStep < 0.01F && kOut[2 * 100] > 0 && kOut[2 * 300] == 0);
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(kPlay) == PlaybackState::Finished);
}

RAWFRAME_TEST(APlayAndAStopLandOnTheFrameAskedFor) {
    auto mixer = *Mixer::create(layout(), {});
    static_cast<void>(render(*mixer, 100));
    RAWFRAME_EXPECT(mixer->clock() == 100);
    // Frame 700, in the third block from here: silent to frame 699, then
    // the clip, on the left only.
    const auto kPlay = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .pan = -1, .at = 700});
    auto out = render(*mixer, 1000);
    RAWFRAME_EXPECT(out[2 * 599] == 0 && out[2 * 600] == 0.5F && out[2 * 999] == 0.5F && mixer->clock() == 1100);
    // Its stop from frame 1500: whole to frame 1499, then the shortest
    // fade, 240 frames, from there.
    mixer->stop(kPlay, 0, 1500);
    out = render(*mixer, 1000);
    RAWFRAME_EXPECT(out[2 * 399] == 0.5F && out[2 * 400] < 0.5F && out[2 * 400] > 0.49F && out[2 * 640] == 0);
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(kPlay) == PlaybackState::Finished && mixer->statistics().late == 0);
    // Stopped before its frame, at once or from an earlier frame: it never
    // sounds.
    const auto kNever = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .at = 2500});
    mixer->stop(kNever);
    const auto kNeither = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .at = 2500});
    mixer->stop(kNeither, 0, 2400);
    out = render(*mixer, 2000);
    mixer->collect();
    RAWFRAME_EXPECT(std::ranges::all_of(out,
                                        [](float sample) {
                                            return sample == 0;
                                        }) &&
                    mixer->state(kNever) == PlaybackState::Finished &&
                    mixer->state(kNeither) == PlaybackState::Finished);
    // A frame already rendered begins at once, and counts late.
    const auto kLate = *mixer->play(constant(0.25F, 48'000), {.bus = kMusic, .pan = -1, .at = 50});
    out = render(*mixer, 10);
    RAWFRAME_EXPECT(out[0] == 0.25F && mixer->statistics().late == 1);
    mixer->stop(kLate);
    static_cast<void>(render(*mixer, 512));
    // A voice through its air's filter begins on its frame too.
    const std::uint64_t kAt = mixer->clock() + 300;
    const auto kAired = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .pan = -1, .airDistance = 10, .at = kAt});
    out = render(*mixer, 600);
    RAWFRAME_EXPECT(out[2 * 299] == 0 && out[2 * 310] > 0.1F);
    mixer->stop(kAired);
    static_cast<void>(render(*mixer, 512));
    // Its volume set before its frame, it begins at that volume, not
    // ramping from the one it was played at.
    const auto kQuieter = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .pan = -1, .at = mixer->clock() + 100});
    mixer->setVolume(kQuieter, -6.0206F);
    out = render(*mixer, 256);
    RAWFRAME_EXPECT(out[2 * 99] == 0 && near(out[2 * 100], 0.25F) && near(out[2 * 255], 0.25F));
}

RAWFRAME_TEST(ASoonerStopReplacesOneStillToCome) {
    auto mixer = *Mixer::create(layout(), {});
    // Stopped from a far frame, then at once: it fades now, not there.
    const auto kNow = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .pan = -1});
    mixer->stop(kNow, 0, 40'000);
    mixer->stop(kNow);
    auto out = render(*mixer, 512);
    RAWFRAME_EXPECT(out[2 * 300] == 0 && out[2 * 511] == 0);
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(kNow) == PlaybackState::Finished);
    // From a far frame, then a nearer one, then a later one: the nearer
    // stands, whole to it and the shortest fade from it.
    const std::uint64_t kFrom = mixer->clock();
    const auto kNearer = *mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .pan = -1});
    mixer->stop(kNearer, 0, kFrom + 40'000);
    mixer->stop(kNearer, 0, kFrom + 600);
    mixer->stop(kNearer, 0, kFrom + 20'000);
    out = render(*mixer, 1000);
    RAWFRAME_EXPECT(out[2 * 599] == 0.5F && out[2 * 600] < 0.5F && out[2 * 840] == 0 && out[2 * 999] == 0);
    mixer->collect();
    RAWFRAME_EXPECT(mixer->state(kNearer) == PlaybackState::Finished && mixer->statistics().late == 0);
}

RAWFRAME_TEST(ABusDriveTakesItsSoundsLevelAndPitch) {
    auto mixer = *Mixer::create(layout(), {});
    // The master's pitch twice and the music 6 dB down: a sound on the
    // music plays twice as fast at a quarter, once the fader has moved
    // across the first block.
    mixer->setBusDrive(kMaster, 0, 2);
    mixer->setBusDrive(kMusic, -6.0206F, 1);
    const auto kPlay = mixer->play(constant(0.5F, 1'000), {.bus = kMusic, .pan = -1});
    RAWFRAME_EXPECT(kPlay.has_value());
    auto out = render(*mixer, 1'024);
    RAWFRAME_EXPECT(near(out[2 * 300], 0.25F) && near(out[2 * 499], 0.25F) && out[2 * 500] == 0);
    mixer->collect();
    RAWFRAME_EXPECT(kPlay.has_value() && mixer->state(*kPlay) == PlaybackState::Finished);
    // The music's own pitch on top of the master's; its role's volume on
    // top of its drive; a pitch not above nought or not finite, and a bus
    // the layout lacks, change nothing.
    mixer->setBusDrive(kMusic, -6.0206F, 0.5F);
    mixer->setRoleVolume(Role::Music, -6.0206F);
    mixer->setBusDrive(kMusic, 0, 0);
    mixer->setBusDrive(kMusic, std::numeric_limits<float>::infinity(), 1);
    mixer->setBusDrive(9, 0, 4);
    static_cast<void>(render(*mixer, 24'000));
    static_cast<void>(mixer->play(constant(0.5F, 1'000), {.bus = kMusic, .pan = -1}));
    out = render(*mixer, 1'280);
    RAWFRAME_EXPECT(near(out[2 * 600], 0.125F) && near(out[2 * 999], 0.125F) && out[2 * 1'000] == 0);
    // One that keeps its own time goes on by it.
    mixer->setBusDrive(kMaster, 0, 4);
    mixer->collect();
    static_cast<void>(render(*mixer, 24'000));
    static_cast<void>(mixer->play(constant(0.5F, 1'000), {.bus = kMusic, .pan = -1, .keepsTime = true}));
    out = render(*mixer, 1'280);
    RAWFRAME_EXPECT(near(out[2 * 999], 0.125F) && out[2 * 1'000] == 0);
    // Three octaves up is the most, with those above: a clip of 8000 frames in 1000.
    mixer->setBusDrive(kMaster, 0, 8);
    mixer->setBusDrive(kMusic, 0, 8);
    mixer->collect();
    static_cast<void>(render(*mixer, 24'000));
    static_cast<void>(mixer->play(constant(0.5F, 8'000), {.bus = kMusic, .pan = -1}));
    out = render(*mixer, 1'280);
    RAWFRAME_EXPECT(near(out[2 * 998], 0.25F) && out[2 * 1'001] == 0);
    // Back to nought and one, it plays as declared.
    mixer->setRoleVolume(Role::Music, 0);
    mixer->setBusDrive(kMaster, 0, 1);
    mixer->setBusDrive(kMusic, 0, 1);
    mixer->collect();
    static_cast<void>(render(*mixer, 24'000));
    static_cast<void>(mixer->play(constant(0.5F, 600), {.bus = kMusic, .pan = -1}));
    out = render(*mixer, 768);
    RAWFRAME_EXPECT(near(out[2 * 300], 0.5F) && near(out[2 * 599], 0.5F) && out[2 * 600] == 0);
}

RAWFRAME_TEST(SendsTapBeforeOrAfterTheFader) {
    auto mixer = *Mixer::create(layout(), {});
    RAWFRAME_EXPECT(mixer->play(constant(0.5F, 48'000, 2), {.bus = kEffects}).has_value());
    auto out = render(*mixer, 256);
    // Two channels at the centre are unchanged: the bus and its send, each 0.5.
    RAWFRAME_EXPECT(near(out[0], 1.0F) && near(out[1], 1.0F));
    // Muting the bus leaves its pre-fader send.
    mixer->setBusMuted(kEffects, true);
    static_cast<void>(render(*mixer, 256));
    out = render(*mixer, 256);
    RAWFRAME_EXPECT(near(out[0], 0.5F) && near(mixer->meter(kEchoes).peakLeft, 0.5F) &&
                    mixer->meter(kEffects).peakLeft == 0);
}

RAWFRAME_TEST(AFilterAndADelayDoWhatTheySay) {
    const Effect kLowPass{.type = EffectType::Filter, .shape = FilterShape::LowPass, .cutoff = 200, .slope = 24};
    auto mixer = *Mixer::create(layout({kLowPass}), {});
    RAWFRAME_EXPECT(mixer->play(sine(5000, 48'000), {.bus = kMusic}).has_value());
    const float kHigh = rmsLeft(render(*mixer, 4800), 480);
    auto low = *Mixer::create(layout({kLowPass}), {});
    RAWFRAME_EXPECT(low->play(sine(50, 48'000), {.bus = kMusic}).has_value());
    const float kLow = rmsLeft(render(*low, 4800), 2400);
    // A sine's RMS is 1/sqrt(2); centred mono is 1/sqrt(2) more.
    RAWFRAME_EXPECT(kHigh < 0.001F && kLow > 0.45F);

    // An impulse through an echo 10 ms later, at half level, fed back half.
    const Effect kDelay{.type = EffectType::Delay, .time = 0.01F, .feedback = 0.5F, .mix = 0.5F};
    auto echo = *Mixer::create(layout({}, {kDelay}), {});
    auto impulse = std::make_shared<Clip>();
    impulse->channels = 2;
    impulse->samples = {1.0F, 1.0F};
    RAWFRAME_EXPECT(echo->play(impulse, {.bus = kEchoes}).has_value());
    const auto kOut = render(*echo, 1200);
    RAWFRAME_EXPECT(near(kOut[0], 0.5F) && near(kOut[2 * 480], 0.5F) && near(kOut[2 * 960], 0.25F) &&
                    kOut[2 * 300] == 0);
}

RAWFRAME_TEST(VoicesAndTheQueueAreFinite) {
    auto mixer = *Mixer::create(layout(), {.voices = 2, .commandQueue = 4});
    const auto kClip = constant(0.1F, 100);
    RAWFRAME_EXPECT(mixer->play(kClip, {.bus = kMusic}).has_value() && mixer->play(kClip, {.bus = kMusic}).has_value());
    const auto kThird = mixer->play(kClip, {.bus = kMusic});
    RAWFRAME_EXPECT(!kThird.has_value() && kThird.error().code() == code(AudioError::NoVoice) &&
                    mixer->statistics().voicesExhausted == 1);
    // Finished and collected, the voices are free again.
    static_cast<void>(render(*mixer, 256));
    mixer->collect();
    RAWFRAME_EXPECT(mixer->play(kClip, {.bus = kMusic}).has_value());
    // Commands wait for a render: the queue of four fills.
    for (int change = 0; change < 8; ++change) {
        mixer->setBusVolume(kMusic, -1);
    }
    RAWFRAME_EXPECT(mixer->statistics().queueFull > 0);
    RAWFRAME_EXPECT(!mixer->play(kClip, {.bus = 9}).has_value() &&
                    !mixer->play(std::shared_ptr<const Clip>{}, {}).has_value());
}

RAWFRAME_TEST(WhatFindsTheQueueFullIsDoneOnceThereIsRoom) {
    auto mixer = *Mixer::create(layout(), {.commandQueue = 4});
    const auto kEndless = mixer->play(constant(0.5F, 100), {.bus = kMusic, .loop = true});
    const auto kOther = mixer->play(constant(0.5F, 100), {.bus = kMusic, .loop = true});
    RAWFRAME_EXPECT(kEndless.has_value() && kOther.has_value());
    if (!kEndless.has_value() || !kOther.has_value()) {
        return;
    }
    // Nobody takes them for a while: the last volume counts, however many there were.
    for (int change = 0; change < 1000; ++change) {
        mixer->setVolume(*kOther, -40);
    }
    mixer->setVolume(*kOther, -20);
    mixer->setBusMuted(kEchoes, true);
    mixer->stop(*kEndless);
    RAWFRAME_EXPECT(!mixer->play(constant(0.5F, 100), {.bus = kMusic}).has_value());
    for (int block = 0; block < 8; ++block) {
        static_cast<void>(render(*mixer, 256));
        mixer->collect();
    }
    RAWFRAME_EXPECT(mixer->state(*kEndless) == PlaybackState::Finished);
    RAWFRAME_EXPECT(mixer->state(*kOther) == PlaybackState::Playing);
    RAWFRAME_EXPECT(near(mixer->meter(kMusic).peakLeft, 0.05F / std::numbers::sqrt2_v<float>));
}

// The mixer's owner and its mix thread, where there are threads.
#if RAWFRAME_THREADS
RAWFRAME_TEST(TheMixThreadRendersWhileTheOwnerPlays) {
    auto mixer = *Mixer::create(layout(), {.voices = 16});
    std::atomic<bool> done{false};
    std::thread mix([&] {
        std::vector<float> out(512);
        while (!done.load(std::memory_order_acquire)) {
            mixer->render(out);
        }
    });
    const auto kClip = constant(0.01F, 480);
    int played = 0;
    std::vector<Playback> playing;
    // Until three hundred plays went through, however slowly a loaded
    // machine schedules the mix thread, within ten seconds.
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (int round = 0; played < 300 && std::chrono::steady_clock::now() < kDeadline; ++round) {
        mixer->collect();
        if (auto playback = mixer->play(kClip, {.bus = round % 2 == 0 ? kMusic : kEffects}); playback.has_value()) {
            ++played;
            playing.push_back(*playback);
        }
        if (round % 3 == 0 && !playing.empty()) {
            mixer->stop(playing.front(), 0.001F);
            playing.erase(playing.begin());
        }
        mixer->setBusVolume(kMusic, static_cast<float>(-(round % 12)));
        std::this_thread::yield();
    }
    // Everything ends: stop what is left and let the mix thread finish it.
    for (const Playback& playback : playing) {
        mixer->stop(playback);
    }
    while (std::chrono::steady_clock::now() < kDeadline + std::chrono::seconds(10)) {
        mixer->collect();
        bool any = false;
        for (const Playback& playback : playing) {
            any = any || mixer->state(playback) != PlaybackState::Finished;
        }
        if (!any) {
            break;
        }
        std::this_thread::yield();
    }
    done.store(true, std::memory_order_release);
    mix.join();
    mixer->collect();
    bool anyLeft = false;
    for (const Playback& playback : playing) {
        anyLeft = anyLeft || mixer->state(playback) != PlaybackState::Finished;
    }
    RAWFRAME_EXPECT(played > 100 && !anyLeft);
}
#endif

RAWFRAME_TEST(AMixerGivenItsHrtfSetLaterHearsTheFirstVoicesThroughIt) {
    const std::string kRead = test::readFile(RAWFRAME_HRTF_SET);
    const auto kSet = Hrtf::load(std::as_bytes(std::span{kRead.data(), kRead.size()}), 48'000);
    RAWFRAME_EXPECT(kSet.has_value());
    if (!kSet.has_value()) {
        return;
    }
    // Two may be heard so, and three play to the right through some air.
    auto mixer = *Mixer::create(layout(), {.headphoneVoices = 2});
    std::vector<Playback> playing;
    for (int at = 0; at < 3; ++at) {
        playing.push_back(*mixer->play(constant(0.1F, 480'000),
                                       {.bus = kMusic, .pan = 1, .airDistance = 30, .place = Place{.x = 2}}));
    }
    // What the left ear hears: nothing of a voice panned to the right.
    const auto kLeft = [&mixer] {
        const std::vector<float> kOut = render(*mixer, 2'048);
        return kOut[kOut.size() - 2];
    };
    RAWFRAME_EXPECT(!mixer->binaural() && near(kLeft(), 0, 1e-6F));
    // From one to the other in a fade: no frame jumps from the last by more than
    // that takes it.
    const auto kLargestStep = [&mixer] {
        const std::vector<float> kOut = render(*mixer, 1'024);
        float largest = 0;
        for (std::size_t at = 2; at < kOut.size(); ++at) {
            largest = std::max(largest, std::abs(kOut[at] - kOut[at - 2]));
        }
        return largest;
    };
    RAWFRAME_EXPECT(mixer->giveHrtf(*kSet).has_value() && mixer->binaural());
    const float kOn = kLargestStep();
    const float kTwo = kLeft();
    mixer->setBinaural(false);
    const float kOff = kLargestStep();
    std::printf("the left ear hears %.4f of two, and a step of %.4f on, %.4f off\n", kTwo, kOn, kOff);
    RAWFRAME_EXPECT(kTwo > 0.01F && kOn < 0.01F && kOff < 0.01F && near(kLeft(), 0, 1e-6F));
    mixer->setBinaural(true);
    static_cast<void>(kLargestStep());
    // A little louder, the third is panned still; clearly louder, it takes over from
    // one, in a fade too, and keeps the ears once it is like the others again.
    mixer->setVolume(playing[2], 2);
    RAWFRAME_EXPECT(near(kLeft(), kTwo, 0.001F));
    mixer->setVolume(playing[2], 6);
    RAWFRAME_EXPECT(kLargestStep() < 0.01F && near(kLeft(), kTwo * 1.5F, 0.001F));
    mixer->setVolume(playing[2], 0);
    RAWFRAME_EXPECT(near(kLeft(), kTwo, 0.001F));
    // One that ends leaves its own to the one without.
    mixer->stop(playing[2]);
    RAWFRAME_EXPECT(near(kLeft(), kTwo, 0.001F));
    // One set a mixer, at its own rate.
    RAWFRAME_EXPECT(!mixer->giveHrtf(*kSet).has_value());
    auto other = *Mixer::create(layout(), {.rate = 44'100});
    RAWFRAME_EXPECT(!other->giveHrtf(*kSet).has_value() && !other->giveHrtf(nullptr).has_value() && !other->binaural());
}

RAWFRAME_TEST(ABusLevelShowsAShortSoundToWhoLooksLater) {
    auto mixer = *Mixer::create(layout(), {});
    RAWFRAME_EXPECT(mixer->level(kMusic).peak == 0 && mixer->level(99).peak == 0);
    // A click of 48 frames to the left, and 0.3 s of silence after it: its last block tells
    // nothing of it, its level that it fell to 1/e.
    RAWFRAME_EXPECT(mixer->play(constant(0.5F, 48), {.bus = kMusic, .pan = -1}).has_value());
    static_cast<void>(render(*mixer, 14'400));
    RAWFRAME_EXPECT(mixer->meter(kMusic).peakLeft == 0);
    RAWFRAME_EXPECT(near(mixer->level(kMusic).peak, 0.5F / std::numbers::e_v<float>, 0.01F));
    RAWFRAME_EXPECT(mixer->level(kMusic).rms < 0.02F);
    // A level sound: its root mean square goes to it, by a tenth of a second at a time.
    RAWFRAME_EXPECT(mixer->play(constant(0.5F, 48'000), {.bus = kMusic, .pan = -1}).has_value());
    static_cast<void>(render(*mixer, 4'800));
    RAWFRAME_EXPECT(near(mixer->level(kMusic).rms, 0.5F * std::sqrt(1 - (1 / std::numbers::e_v<float>)), 0.02F));
    static_cast<void>(render(*mixer, 38'400));
    RAWFRAME_EXPECT(near(mixer->level(kMusic).rms, 0.5F, 0.001F) && near(mixer->level(kMusic).peak, 0.5F));
    // A bus turned up past what a float holds, for a moment: its level does not stay there.
    mixer->setBusVolume(kMusic, 24);
    RAWFRAME_EXPECT(mixer->play(constant(3e38F, 48), {.bus = kMusic, .pan = -1}).has_value());
    static_cast<void>(render(*mixer, 48'000));
    RAWFRAME_EXPECT(mixer->level(kMusic).peak < 1 && mixer->level(kMusic).rms < 1);
}

RAWFRAME_TEST(ABusIsReadInOctaveBands) {
    auto mixer = *Mixer::create(layout(), {});
    // Not asked for: every band silent. A bus the layout lacks is refused.
    RAWFRAME_EXPECT(mixer->bands(kMusic)[5] == kSilentBand && mixer->bands(99)[0] == kSilentBand);
    RAWFRAME_EXPECT(!mixer->analyze(99).has_value());
    RAWFRAME_EXPECT(mixer->analyze(kMusic).has_value() && mixer->analyze(kMusic).has_value());
    // A full-scale 1 kHz sine at the centre: half its power in each
    // channel, -3 dB in all, in the band centred on 1 kHz.
    RAWFRAME_EXPECT(mixer->play(sine(1'000, 48'000), {.bus = kMusic}).has_value());
    static_cast<void>(render(*mixer, 4'800));
    const auto kBands = mixer->bands(kMusic);
    RAWFRAME_EXPECT(near(kBands[5], -3.01F, 0.1F));
    // The others hold only what its first frame's step spread, falling
    // since: each at least 20 dB under it.
    for (std::size_t band = 0; band < kSpectrumBands; ++band) {
        RAWFRAME_EXPECT(band == 5 || kBands[band] < kBands[5] - 20);
    }
    // Another bus, not asked for, stays silent.
    RAWFRAME_EXPECT(mixer->bands(kEffects)[5] == kSilentBand);
}

RAWFRAME_TEST(BandsAboveHalfTheRateReadSilence) {
    // At 8 kHz the band centred on 4 kHz is cut at 4 kHz, and the two
    // above it are never read.
    auto mixer = *Mixer::create(layout(), {.rate = 8'000});
    RAWFRAME_EXPECT(mixer->analyze(kMusic).has_value());
    auto clip = std::make_shared<Clip>();
    clip->rate = 8'000;
    for (std::size_t frame = 0; frame < 8'000; ++frame) {
        clip->samples.push_back(
            std::sin(2.0F * std::numbers::pi_v<float> * 3'000.0F * static_cast<float>(frame) / 8'000.0F));
    }
    RAWFRAME_EXPECT(mixer->play(clip, {.bus = kMusic}).has_value());
    static_cast<void>(render(*mixer, 4'000));
    const auto kBands = mixer->bands(kMusic);
    RAWFRAME_EXPECT(near(kBands[7], -3.01F, 0.2F) && kBands[8] == kSilentBand && kBands[9] == kSilentBand);
}
