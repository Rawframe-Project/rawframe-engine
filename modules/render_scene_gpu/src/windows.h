#pragma once

// What is seen past the windows of a room with a baked picture: the picture
// holds the room alone, so what comes in is told beside it, once a frame for
// each room. In a tunnel a coach's windows show the tunnel, and in the open the
// sky over the edge of what stands there.

#include "blocks.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cstddef>
#include <map>
#include <span>

namespace rawframe::render_scene_gpu {

inline constexpr std::size_t kOutlookSide = 8;

/// A room's picture in few.
struct Outlook {
    /// `kOutlookSide` squared ways a face: light, and how much of it is its own.
    std::array<std::array<float, 4>, 6 * kOutlookSide * kOutlookSide> ways{};
    /// How many rooms it was taken in (`texture_import::LightImage::own`), which
    /// it shows with its own: what is seen past its windows is past them all.
    std::uint32_t rooms = 1;
};

[[nodiscard]] Outlook outlookOf(const texture::Texture& cube) noexcept;

/// What is seen each way in the open: the sky, and under the edge of what stands
/// about the eye the land (outside.slang).
class Outside {
public:
    /// Both must outlive it.
    Outside(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept;

    [[nodiscard]] std::array<float, 3> along(const std::array<float, 3>& way) const noexcept;

private:
    const render_scene::SceneFrame* frame_;
    const FrameBlock* block_;
    /// Its picture's light, by where it comes from.
    light_volume::Terms picture_{};
};

/// The most rooms a picture is taken in (`Outlook::rooms`).
constexpr std::size_t kMostTakenIn = 8;

/// The rooms about the one at `at` of `frame` that its picture was taken in, `rooms`
/// with its own: the first after it whose boxes hold its middle, by their places
/// among the probes, and past the last of them no probe's.
[[nodiscard]] std::array<std::size_t, kMostTakenIn>
takenIn(const render_scene::SceneFrame& frame, std::size_t at, std::uint32_t rooms) noexcept;

/// The picture a probe is drawn with, and how bright: its own, or while that is
/// not there yet what it showed last, for so many frames now.
struct ShownPicture {
    std::uint64_t picture = 0;
    float intensity = 0;
    std::uint32_t waited = 0;
};

/// What a room's windows show on the mean over them.
struct PastWindows {
    /// The light of the rooms about it, and the share of them where no wall of
    /// those stands.
    std::array<float, 3> rooms{};
    float open = 1;
    /// All that comes in: that light, and in the open the sky's, but the land's
    /// under the skyline.
    std::array<float, 3> all{};
};

/// The ways a room's windows are asked by: every second cell of an outlook each way,
/// half as many again as a window takes.
inline constexpr std::size_t kAskedSide = kOutlookSide / 2;
inline constexpr std::size_t kAskedWays = 6 * kAskedSide * kAskedSide;

/// What the ways through one of those cells meet: how much of the room's windows
/// they are, the light of the rooms past it, and what of it no wall of those ends.
struct PastCell {
    float weight = 0;
    std::array<float, 3> rooms{};
    float left = 0;
};

/// All of them for one room, kept from frame to frame where it is of a row.
struct PastWays {
    /// Its picture they were asked with.
    std::uint64_t picture = 0;
    std::array<PastCell, kAskedWays> cells{};
    /// The next to be asked again.
    std::size_t next = 0;
    /// Whether rooms begin where those that hold its middle end.
    bool rowed = false;
    /// Whether the last asking ended a round of all of them.
    bool whole = false;
};

/// Asks what the windows of the probe at `at` of `frame` show, whose probes are
/// drawn as `shown`, in their order. The rooms after it whose boxes hold its middle
/// are about it, but for as many of the first as its picture was taken in; `known`
/// has the outlooks by their pictures. What a way meets past them goes on so into
/// the room that begins there, and the next, to the last window of a row: a tunnel
/// in several pictures is open at its mouth alone.
///
/// A row takes many ways, so where `ways` has the room's of before only some of them
/// are asked again, `most` at most; how many that were is returned. One that is of
/// no row, or that shows another picture than before, is asked whole at once, a row
/// by coarser ways.
std::size_t askOn(const render_scene::SceneFrame& frame,
                  std::span<const ShownPicture> shown,
                  std::size_t at,
                  const std::map<std::uint64_t, Outlook>& known,
                  PastWays& ways,
                  std::size_t most);

/// Their mean, where `block` has `frame`'s light.
[[nodiscard]] PastWindows pastWindows(const render_scene::SceneFrame& frame,
                                      std::size_t at,
                                      const PastWays& ways,
                                      const FrameBlock& block) noexcept;

/// What stands outside gives back, over π, into `block`: under a sky with a
/// picture what fields, woods and bare earth do on the mean, half of it lying and
/// half upright, and without one the ground's light.
void landInto(FrameBlock& block) noexcept;

} // namespace rawframe::render_scene_gpu
