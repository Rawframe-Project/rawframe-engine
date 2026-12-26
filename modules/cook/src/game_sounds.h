#pragma once

// What a cook knows of its games' sounds once every source is cooked: whether
// the clips they play are there and as they are played, and how much a client
// holds of them decoded.

#include "rawframe/base/bits128.h"
#include "rawframe/cook/cook.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::cook {

/// A clip's report: how many bytes it takes decoded, and that it is a wave, so
/// that no sound streams it.
inline constexpr std::string_view kDecodedSoundBytes = "decodedSoundBytes";
inline constexpr std::string_view kWaveSound = "waveSound";
/// A game's: each clip it plays, by how its sound is loaded and its resource.
inline constexpr std::string_view kHeldSound = "heldSound/";
inline constexpr std::string_view kStreamedSound = "streamedSound/";
inline constexpr std::string_view kDemandedSound = "demandedSound/";

[[nodiscard]] std::string soundOf(std::string_view how, base::Bits128 clip);

class GameSounds {
public:
    /// One line of the report of the source `source`, whose resource is `id`.
    void take(const std::string& source, base::Bits128 id, std::string_view name, std::int64_t count);

    /// Once all are taken: fails a streamed clip that cannot stream, and tells of
    /// each game that has a client hold more than `heldBytes`, or that plays what
    /// is not among the sources.
    void tell(std::int64_t heldBytes, CookReport& report) const;

private:
    struct Clip {
        std::string source;
        std::int64_t bytes = 0;
        bool wave = false;
    };
    /// Each by the clip's resource, as `soundOf` writes it.
    std::map<std::string, Clip, std::less<>> clips_;
    struct Played {
        std::set<std::string> held;
        std::set<std::string> streamed;
        std::set<std::string> all;
    };
    /// By the game's source.
    std::map<std::string, Played, std::less<>> games_;
};

} // namespace rawframe::cook
