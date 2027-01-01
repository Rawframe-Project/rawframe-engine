#pragma once

// The sky's picture on the device: a cooked environment, a cube of
// half floats whose levels are its light as ever rougher surfaces reflect
// it, sampled behind everything by the sky's pass and along each
// reflection by the lit shader; and the air's color in it. The reflection
// probes' pictures, cooked environments too, are the probes' atlas's.

#include "blocks.h"
#include "rawframe/render_scene/clear_sky.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cstdint>
#include <memory>

namespace rawframe::render_scene_gpu {

/// The id the stand-in cube is held as among the frame's textures: bound
/// where the frame has no environment, since a cube's slot takes a cube.
inline constexpr std::uint64_t kNoEnvironment = 0x9d3c5a0e71b2f486ULL;

/// A black cube of one texel a face.
[[nodiscard]] std::shared_ptr<const texture::Texture> darkCube();

/// The air's color in the cube's picture: what its lowest four degrees
/// show all round, as the nearest a phase of `glow` about `toSun` comes to
/// it by the relative error. Where the sun stands too high for the horizon
/// to tell its light apart, all of it is the same every way.
[[nodiscard]] Horizon horizonOf(const texture::Texture& cube, const std::array<float, 3>& toSun, float glow) noexcept;

/// The same of a clear sky, and the irradiance a surface facing each way takes from it.
[[nodiscard]] Horizon horizonOf(const render_scene::SceneSky& sky, float glow) noexcept;
[[nodiscard]] texture::Irradiance irradianceOf(const render_scene::SceneSky& sky) noexcept;

/// A sky's picture, its irradiance taken once, and which reading it is.
struct SkyPicture {
    std::uint64_t id = 0;
    std::shared_ptr<const texture::Texture> texture;
    std::array<std::array<float, 4>, 9> irradiance{};
    std::uint64_t read = 0;
};

/// The sky's pictures last seen, a changing sky's two.
class SkyPictures {
public:
    /// Keeps `picture` as `id`, in the place of the one that is not `other`.
    void keep(std::uint64_t id, std::uint64_t other, const std::shared_ptr<const texture::Texture>& picture);
    [[nodiscard]] const SkyPicture* find(std::uint64_t id) const noexcept;

private:
    std::array<SkyPicture, 2> pictures_;
    std::uint64_t readings_ = 0;
};

/// The inverse of a column-major matrix, found in doubles; nought for one
/// that has none.
[[nodiscard]] Matrix4 inverseOf(const Matrix4& matrix) noexcept;

} // namespace rawframe::render_scene_gpu
