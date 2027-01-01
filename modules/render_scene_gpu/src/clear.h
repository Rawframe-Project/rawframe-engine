#pragma once

#include "pipelines.h"
#include "rawframe/render_scene/clear_sky.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"
#include "timing.h"

#include <array>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <optional>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the shader reads of a clear sky: the way to the sun and the roughness
/// from a level to the next, the sky's own light, the ground's, and the dome in
/// two parts (clear.slang).
struct DomeBlock {
    std::array<float, 4> toSun{};
    std::array<float, 4> night{};
    std::array<float, 4> ground{};
    std::array<std::array<float, 4>, render_scene::SkyDome::kAround * render_scene::SkyDome::kUp> even{};
    std::array<std::array<float, 4>, render_scene::SkyDome::kAround * render_scene::SkyDome::kUp> haze{};
};
static_assert(sizeof(DomeBlock) == 32816, "the clear sky's shader reads it as 2,051 rows");

/// A clear sky's cube, which every pass samples as it does a picture's. Its light
/// is told beside the sky's mean, so a dusk that darkens changes the numbers it is
/// multiplied by and not the cube: that is drawn again when the sun has moved by a
/// twentieth of a degree, or what the ground and the night have beside the sky's
/// light has changed.
class ClearSkyCube {
public:
    static constexpr std::uint32_t kSide = 128;
    static constexpr std::uint32_t kLevels = 6;

    explicit ClearSkyCube(mrhiDevice* native) noexcept;
    ClearSkyCube(const ClearSkyCube&) = delete;
    ClearSkyCube& operator=(const ClearSkyCube&) = delete;
    ~ClearSkyCube();

    /// Joins the open frame with `asked`, or leaves it out of the frame when none is.
    result::Status declare(const render_scene::SceneSky* asked, std::vector<mrhiAccess>& writes);
    /// The cube joined to the open frame, none where it is left out.
    [[nodiscard]] mrhiResourceId cube() const noexcept;
    /// The sky the cube shows this frame, and its irradiance.
    [[nodiscard]] const render_scene::SceneSky& shown() const noexcept;
    [[nodiscard]] const texture::Irradiance& irradiance() const noexcept;

    /// Its passes, a face of a level each, when it is drawn again.
    result::Status addPasses();
    result::Status write(mrhiPassId upload);
    result::Status record(const Pipelines& pipelines);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

    /// The frame ended: what it drew is held only when it was submitted.
    void ended(bool submitted) noexcept;

private:
    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    mrhiTextureId texture_{};
    /// What the cube shows, nothing before it is drawn, and its irradiance; what
    /// the open frame draws into it; and whether it does.
    std::optional<render_scene::SceneSky> held_;
    texture::Irradiance irradiance_{};
    bool draws_ = false;
    mrhiResourceId cube_{};
    mrhiResourceId block_{};
    std::vector<mrhiPassId> passes_;
};

} // namespace rawframe::render_scene_gpu
