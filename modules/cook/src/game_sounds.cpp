#include "game_sounds.h"

#include "rawframe/cook/errors.h"

#include <algorithm>
#include <array>

namespace rawframe::cook {

namespace {

result::Error badReference(std::string_view why, const std::string& source) {
    return result::fail(result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadReference), why)
        .error()
        .withContext("path", source);
}

} // namespace

std::string soundOf(std::string_view how, base::Bits128 clip) {
    std::array<char, base::kBits128HexDigits> digits{};
    base::formatBits128Hex(clip, digits);
    return std::string{how}.append(digits.data(), digits.size());
}

void GameSounds::take(const std::string& source, base::Bits128 id, std::string_view name, std::int64_t count) {
    if (name == kDecodedSoundBytes || name == kWaveSound) {
        Clip& clip = clips_[soundOf("", id)];
        clip.source = source;
        clip.wave = clip.wave || name == kWaveSound;
        clip.bytes += name == kDecodedSoundBytes ? count : 0;
        return;
    }
    for (const std::string_view kHow : {kHeldSound, kStreamedSound, kDemandedSound}) {
        if (name.starts_with(kHow)) {
            const std::string kClip{name.substr(kHow.size())};
            Played& game = games_[source];
            game.all.insert(kClip);
            if (kHow == kHeldSound) {
                game.held.insert(kClip);
            } else if (kHow == kStreamedSound) {
                game.streamed.insert(kClip);
            }
        }
    }
}

void GameSounds::tell(std::int64_t heldBytes, CookReport& report) const {
    // A clip that failed to cook has said so itself.
    const bool kAllCooked = report.failures.empty();
    for (const auto& [kGame, kPlayed] : games_) {
        CookReport::HeldSounds held;
        for (const std::string& kId : kPlayed.all) {
            const auto kClip = clips_.find(kId);
            if (kClip == clips_.end()) {
                if (kAllCooked) {
                    report.soundsElsewhere[kGame].push_back(kId);
                }
                continue;
            }
            if (kClip->second.wave && kPlayed.streamed.contains(kId)) {
                report.failures.push_back(badReference(
                    "a sound streams this clip, whose sidecar needs \"tier\": \"opus\"", kClip->second.source));
            }
            if (kPlayed.held.contains(kId)) {
                held.bytes += kClip->second.bytes;
                held.clips.emplace_back(kClip->second.source, kClip->second.bytes);
            }
        }
        if (held.bytes > heldBytes) {
            std::ranges::stable_sort(held.clips, std::greater{}, &std::pair<std::string, std::int64_t>::second);
            report.heldSounds.emplace(kGame, std::move(held));
        }
    }
}

} // namespace rawframe::cook
