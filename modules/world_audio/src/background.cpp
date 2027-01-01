#include "rawframe/world_audio/background.h"

#include "rawframe/composition/errors.h"

#include <array>
#include <charconv>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::world_audio {

namespace {

constexpr std::int64_t kStandsNanoseconds = 500'000'000;

} // namespace

result::Result<audio::Background> backgroundOf(const audio::Background& game,
                                               const composition::Configuration& configuration) {
    audio::Background made = game;
    for (const auto& [kKey, kLevel] : {std::pair{std::string_view{"audio.unfocused"}, &audio::Background::unfocused},
                                       std::pair{std::string_view{"audio.minimized"}, &audio::Background::minimized}}) {
        const auto kText = configuration.text(kKey);
        if (!kText.has_value()) {
            continue;
        }
        int level = 1;
        const auto kRead = std::from_chars(kText->data(), kText->data() + kText->size(), level);
        if (kRead.ec != std::errc{} || kRead.ptr != kText->data() + kText->size() || level > 0 ||
            static_cast<float>(level) < audio::kSilentBackground) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             composition::kCompositionDomain,
                             code(composition::CompositionError::BadConfiguration),
                             "how loud a game is in the background is whole decibels, -80 for silence to 0")
                    .error()
                    .withContext("key", kKey)
                    .withContext("value", *kText)};
        }
        made.*kLevel = static_cast<float>(level);
    }
    return made;
}

float BackgroundWatch::heed(composition::Shown shown, execution::MonotonicInstant now) noexcept {
    const float kAsked = shown == composition::Shown::Minimized ? levels_.minimized
                         : shown == composition::Shown::Behind  ? levels_.unfocused
                                                                : 0;
    const bool kFromTheFirst = !std::exchange(heeded_, true) && shown == composition::Shown::Minimized;
    if (kAsked >= level_ || kFromTheFirst) {
        level_ = kAsked;
        lowerSince_.reset();
        return level_;
    }
    if (!lowerSince_.has_value()) {
        lowerSince_ = now;
    }
    if ((now - *lowerSince_).nanoseconds >= kStandsNanoseconds) {
        level_ = kAsked;
        lowerSince_.reset();
    }
    return level_;
}

} // namespace rawframe::world_audio
