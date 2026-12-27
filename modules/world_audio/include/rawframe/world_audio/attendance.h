#pragma once

#include <cstdint>
#include <optional>

namespace rawframe::world_audio {

/// What a client's hearing finds at a frame.
struct Attended {
    /// Whether the client has a World, and whether its server is gone.
    bool there = false;
    bool gone = false;
    /// Whether the World's time is known: from the first state on.
    bool known = false;
    /// The revision of what present systems asked of the sound.
    std::uint64_t asked = 0;
};

/// What the hearing does then, in this order.
struct Heeded {
    /// What the World made heard fades out, and the music.
    bool leaves = false;
    /// The music goes by what was asked for after this revision; none for
    /// nothing new.
    std::optional<std::uint64_t> musicAfter;
};

/// When a client's hearing leaves what it heard, and when it heeds what is asked
/// of the music: what a World made is left once, as it or its server goes, and
/// the music begins anew as last asked for once a World's time is known again.
/// What is asked for while the server is gone is heard at once, and plays on
/// where it is lost again before any state came.
class Attendance {
public:
    [[nodiscard]] Heeded heed(const Attended& now) noexcept {
        Heeded does;
        if (now.there && !now.gone) {
            met_ = met_ || now.known;
            if (left_ && now.known) {
                left_ = false;
                seen_ = 0;
            }
        } else if (met_ || (!now.there && !left_)) {
            does.leaves = true;
            left_ = true;
            met_ = false;
        }
        // Let in again, it waits for the World's bars.
        if (now.there && now.asked != seen_ && (!left_ || now.gone)) {
            does.musicAfter = seen_;
            seen_ = now.asked;
        }
        return does;
    }

private:
    /// Whether a World's time was known since what was heard was last left.
    bool met_ = false;
    bool left_ = false;
    std::uint64_t seen_ = 0;
};

} // namespace rawframe::world_audio
