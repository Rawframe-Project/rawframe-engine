#include "description_lines.h"

#include "description_words.h"
#include "rawframe/base/hex64.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace rawframe::world_kest {

namespace {

/// A whole number from 1 to 65536 in its canonical spelling, or nothing.
std::optional<std::uint32_t> queueCount(std::string_view word) {
    std::uint32_t count = 0;
    const auto kRead = std::from_chars(word.data(), word.data() + word.size(), count);
    if (kRead.ec != std::errc{} || kRead.ptr != word.data() + word.size() || count == 0 || count > 65'536 ||
        word.front() == '0') {
        return std::nullopt;
    }
    return count;
}

} // namespace

std::optional<GameQueue> queueOf(const std::vector<std::string_view>& words) {
    if ((words.size() != 5 && words.size() != 7) || !lowerSnake(words[1]) || words[3] != "lasts" ||
        (words.size() == 7 && words[5] != "holds")) {
        return std::nullopt;
    }
    const std::optional<std::uint32_t> kLasts = queueCount(words[4]);
    const std::optional<std::uint32_t> kHolds = words.size() == 7 ? queueCount(words[6]) : 1024U;
    if (!kLasts.has_value() || !kHolds.has_value()) {
        return std::nullopt;
    }
    return GameQueue{
        .name = std::string{words[1]}, .kestType = std::string{words[2]}, .lasts = *kLasts, .holds = *kHolds};
}

std::optional<GameEffect> parseEffect(const std::vector<std::string_view>& words) {
    if (words.size() < 3 || !lowerSnake(words[1]) || (words[2] != "predicted" && words[2] != "confirmed_only")) {
        return std::nullopt;
    }
    GameEffect effect{.name = std::string{words[1]},
                      .effectClass = words[2] == "predicted" ? world_replication::EffectClass::Predicted
                                                             : world_replication::EffectClass::ConfirmedOnly};
    std::size_t at = 3;
    if (at + 1 < words.size() && words[at] == "sound") {
        const auto kSound = base::parseHex64(words[at + 1]);
        if (!kSound.has_value() || *kSound == 0) {
            return std::nullopt;
        }
        effect.sound = *kSound;
        at += 2;
    }
    if (at + 5 == words.size() && words[at] == "felt") {
        const auto kAmplitude = parseReal(words[at + 2], 0, 1);
        const auto kFrequency = parseReal(words[at + 3], 0, 1000);
        const auto kMilliseconds = parseReal(words[at + 4], 1, 5000);
        if (!lowerSnake(words[at + 1]) || !kAmplitude.has_value() || *kAmplitude == 0 || !kFrequency.has_value() ||
            !kMilliseconds.has_value() || *kMilliseconds != std::floor(*kMilliseconds)) {
            return std::nullopt;
        }
        effect.felt = GameFelt{.haptic = std::string{words[at + 1]},
                               .amplitude = static_cast<float>(*kAmplitude),
                               .frequency = static_cast<float>(*kFrequency),
                               .milliseconds = static_cast<std::uint32_t>(*kMilliseconds)};
        at += 5;
    }
    return at == words.size() ? std::optional{std::move(effect)} : std::nullopt;
}

} // namespace rawframe::world_kest
