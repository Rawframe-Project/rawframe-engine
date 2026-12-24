#pragma once

// Whether a view's frames draw the same picture, so a device that
// draws on its processor does not draw an editor's idle view sixty times a
// second: what the frames that join a picture say when they are unchanged.

#include "rawframe/render_scene/scene.h"

#include <cstdint>
#include <optional>

namespace rawframe::render_scene {

/// Whether `frame`'s picture moves with time alone, so it is never the one
/// before: a model drawn with a program material (which may read the
/// World's time), one that only casts and whose program moves its vertices or
/// cuts it, an emitter's particles, or a post process. Trails and beams are
/// drawn from the frame's own points.
[[nodiscard]] bool movesWithTime(const SceneFrame& frame) noexcept;

/// A view's frames, each taken as it is drawn.
class Stillness {
public:
    /// Takes the next frame a view draws: whether its picture has stood
    /// long enough to be the last one's. Equal leaves out what changes
    /// with time alone (the World's time, the temporal jitter and its
    /// history, the metering's step, the particles' clock) and what is only
    /// named for the uploads; it has stood
    /// one frame before counting, as many as a temporal resolve takes to
    /// settle where the frame resolves one, and three seconds of adaptation where
    /// its exposure adapts to what it sees, by the metering's own steps, so
    /// a device slow to draw stands as soon. A frame drawn before the
    /// device had all it needed (`whole` false: an upload unfinished, a
    /// pipeline not made) has not stood at all, nor have those before it.
    [[nodiscard]] bool still(const SceneFrame& frame, bool whole);
    /// Whether what moves with time alone is left out of every frame, as an
    /// editor's edited World is shown as its documents say: its
    /// emitters' particles, its skinned poses, which play on the client
    /// while the documents stand, and its exposure's adapting, which is not
    /// waited for.
    void holdTime(bool held) noexcept {
        timeHeld_ = held;
    }

    /// How many frames the last one's picture has stood.
    [[nodiscard]] std::uint64_t stood() const noexcept {
        return stood_;
    }

private:
    std::optional<SceneFrame> last_;
    /// What its mirror showed.
    std::optional<SceneFrame> shown_;
    std::uint64_t stood_ = 0;
    /// The seconds of adaptation it has stood for.
    double stoodSeconds_ = 0;
    bool timeHeld_ = false;
};

} // namespace rawframe::render_scene
