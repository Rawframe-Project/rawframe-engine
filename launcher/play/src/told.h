#pragma once

// What a player is told in a box of the system's, in their own language, where
// the game ended without a word of its own or cannot be started again yet.

#include <cstdint>
#include <string_view>

namespace rawframe::play {

enum class Told : std::uint8_t {
    /// The game ended by a fault.
    Stopped,
    /// Its own server ended, and the game with it.
    ServerStopped,
    /// It never played.
    NotStarted,
    /// The last one started from this folder is not over yet.
    Closing,
    /// Another one plays from this folder, whose window cannot be brought forward.
    Running,
    /// The channel has a version of the game that needs newer programs than this
    /// folder's, so the one it has is played.
    NewerEngine,
    /// This computer's processor lacks what the engine needs.
    OldProcessor
};

/// Shows `told` under the game's `title`, in the first of the player's languages
/// it is written in, else in English, and returns once the player closes it. The
/// log's file is named where `log` is one, and `why` follows in parentheses where
/// there is any. Whether it was shown: a system may have no box, or no screen.
bool tellPlayer(std::string_view title, Told told, std::string_view log, std::string_view why);

} // namespace rawframe::play
