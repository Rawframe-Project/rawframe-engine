#pragma once

// What is seen past the windows of a room with a baked picture: the picture
// holds the room alone, so what comes in is told beside it, once a frame for
// each room. In a tunnel a coach's windows show the tunnel, and in the open the
// sky over the edge of what stands there.

#include "blocks.h"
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

/// What a room's windows show on the mean over them: the light of the rooms about
/// it; the share of them where no room's walls stand; and of that share how much
/// is under the skyline.
struct PastWindows {
    std::array<float, 3> light{};
    float open = 1;
    float under = 0;
};

/// Of the probe at `at` of `frame`. The rooms after it whose boxes hold its
/// middle are about it, but for as many of the first as its picture was taken in;
/// `known` has the outlooks by their pictures.
[[nodiscard]] PastWindows pastWindows(const render_scene::SceneFrame& frame,
                                      std::size_t at,
                                      const std::map<std::uint64_t, Outlook>& known) noexcept;

/// The light over π that what stands outside sends back: a tenth of what falls
/// on dark ground lying open, in the light `block` has.
[[nodiscard]] std::array<float, 4> landOf(const FrameBlock& block) noexcept;
/// The light of all ways in the open, on the mean.
[[nodiscard]] std::array<float, 3> openMeanOf(const FrameBlock& block) noexcept;

} // namespace rawframe::render_scene_gpu
