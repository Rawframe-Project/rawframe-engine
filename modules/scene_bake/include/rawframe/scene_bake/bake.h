#pragma once

// A reflection probe's picture baked: the scene drawn six ways from
// the probe's middle, each way's light read back, and the six resampled
// into the equirectangular picture of all directions the cook makes an
// environment of. Toolchain only: no process that plays reaches it.

#include "rawframe/render_scene/scene.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/texture_import/import.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::scene_bake {

/// The six cameras a probe is baked through, from `eye`: along +X, -X,
/// +Y, -Y, +Z, and -Z, each seeing a little past a quarter turn both ways
/// at `aspect`, so the six overlap; at `exposure` (EV100), unmetered.
[[nodiscard]] std::array<render_scene::SceneCamera, 6>
faceCameras(const std::array<double, 3>& eye, float aspect, float exposure) noexcept;

/// One way the scene was seen: the view and projection it was drawn
/// through, and its light and how far off it lies.
struct BakedFace {
    render_scene::Matrix view{};
    render_scene::Matrix projection{};
    render_scene_gpu::LightCapture light;
};

/// `view` as it takes places along the axes of a box turned by `rotation` (a
/// quaternion; none for one that is no turn): a probe's picture turns with
/// its box.
[[nodiscard]] render_scene::Matrix along(const render_scene::Matrix& view,
                                         const std::array<float, 4>& rotation) noexcept;

/// A room a probe stands in, as the probe's picture sees it: where in the box
/// the probe is and half the box's sides, along the box's axes, and those axes
/// along the picture's.
struct BakedRoom {
    std::array<double, 3> from{};
    std::array<double, 3> half{};
    std::array<std::array<double, 3>, 3> axes{};
};

/// The box of `probe`, and those of `probes` that hold its middle and that a
/// point takes after it: a table's stands in its coach, and both are the
/// picture's. None for a box that holds nothing.
[[nodiscard]] std::vector<BakedRoom> roomsAbout(std::span<const render_scene::ProbeInstance> probes,
                                                const render_scene::ProbeInstance& probe);

/// The equirectangular picture, `width` by half of it, of what `faces`
/// saw: each direction taken from the face it is most ahead of, bilinear
/// between its pixels. None without a face whose light fills its sides.
/// With the `rooms` the probe stands in, only what stands in them is the
/// picture's own: what is seen farther off than the farthest of their walls that
/// way, through a window or a door, fades out from a quarter past it to twice as
/// far, and is not in its light. How many they are is told with it
/// (`LightImage::own`).
[[nodiscard]] std::optional<texture_import::LightImage>
pictureOf(std::span<const BakedFace> faces, std::uint32_t width, std::span<const BakedRoom> rooms = {});

/// A lamp that a closed box parts from what it would light, if light gets by: it
/// stands `within` its `room` and would light what is outside, or in no closed box
/// and would light what is in there.
struct PartedLamp {
    render_scene::LightInstance lamp;
    render_scene::ProbeInstance room;
    bool within = false;
};

/// Every lamp of `lamps` that does not cross and that one of the closed boxes of
/// `probes` parts, with each box it may reach.
[[nodiscard]] std::vector<PartedLamp> partedLamps(std::span<const render_scene::LightInstance> lamps,
                                                  std::span<const render_scene::ProbeInstance> probes);

/// The share of the lamp's light that falls on what lies beyond the box's sides,
/// from where the lamp is: past an opening, or a wall that stands too far from
/// the box. `faces` are what is seen from the lamp, as `faceCameras` looks. What
/// lies a quarter of a meter past a side or less may be the wall itself.
[[nodiscard]] double strayingShare(const PartedLamp& parted, std::span<const BakedFace> faces);

} // namespace rawframe::scene_bake
