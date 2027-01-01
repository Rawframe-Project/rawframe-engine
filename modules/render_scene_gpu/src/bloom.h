#pragma once

#include "blocks.h"
#include "land.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the chain's first level reads (std140): how bright light must be to
/// spread, as the exposure scales it, nought for all.
struct GatherBlock {
    std::array<float, 4> threshold{};
};
static_assert(sizeof(GatherBlock) == 16, "the bloom's first shader reads its block as 16 bytes");

/// What the sun's glare reads (std140, `glare.slang`): the view without its jitter; the
/// way to the sun, and the tangent of half its angle; its disc's light; how many times as
/// wide as high the picture is, its lines, how many of its heights what is as high as it is
/// far off takes, and how bright light must be to spread; the sun's maps; and the clouds and
/// the air it is seen through.
struct GlareBlock {
    Matrix4 view{};
    std::array<float, 4> toSun{};
    std::array<float, 4> disc{};
    std::array<float, 4> shape{};
    SunMapsBlock sun{};
    CloudBlock clouds{};
    render::AirBlock air{};
};
static_assert(sizeof(GlareBlock) == 3536, "the glare's shader reads its block as 3536 bytes");

/// How many levels of the chain carry the glow, each half as many lines as the
/// one before and with the same part of the bloom's intensity. They are the same
/// in every picture, and in a finer one the levels before them only lead down to
/// them. So a glow has the same light at any number of lines, and is as wide a
/// part of the picture's height, upright or level.
inline constexpr std::size_t kBloomLevels = 8;

/// The bloom, when the view asks: the scene's light, after
/// the temporal slot, halved level by level into a chain (the last of
/// two lines) by Jimenez's
/// thirteen taps, the first level through Karis's average; then each level
/// doubled by a tent and added to the one above, up to the finest that
/// carries the glow, which then holds every level's light. The picture's pass mixes it with the scene's light before
/// the grade, or adds it where only light over a threshold is spread. Its levels are the frame's own.
/// A sun just outside the picture is no light the chain could spread: what its levels would
/// have of it is worked out and added to the finest (`glare.slang`), as far as the eye sees
/// the sun by its shadow maps.
class BloomPass {
public:
    explicit BloomPass(mrhiDevice* native) noexcept;

    /// Joins the open frame if its view asks, for a target `width` by
    /// `height` under `sky`, whose sun has `maps`: its levels declared.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           std::uint32_t width,
                           std::uint32_t height,
                           const SkyBlock& sky,
                           const SunMapsBlock& maps,
                           std::vector<mrhiAccess>& writes);

    /// Its block, into the frame's `upload`.
    result::Status write(mrhiPassId upload);

    [[nodiscard]] bool enabled() const noexcept;
    /// The finest level that carries the glow, holding every level's light.
    [[nodiscard]] mrhiResourceId spread() const noexcept;

    /// Its passes, reading `scene`; and for a sun outside the picture the `exposure`, its
    /// shadow map and the land's, for which `none` stands in where the frame has not one.
    result::Status addPasses(mrhiResourceId scene,
                             mrhiResourceId exposure,
                             mrhiResourceId sunMap,
                             const LandShadow& land,
                             mrhiResourceId none);

    /// Its passes recorded.
    result::Status record(const Pipelines& pipelines, mrhiResourceId scene);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    /// Which of the chain is the finest that carries the glow.
    [[nodiscard]] std::size_t finest() const noexcept;

    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    bool enabled_ = false;
    GatherBlock block_;
    mrhiResourceId blockResource_{};
    /// Whether the sun is where its glare reaches the picture from outside, and what that
    /// is worked out from.
    bool glares_ = false;
    GlareBlock glare_;
    mrhiResourceId glareResource_{};
    mrhiResourceId exposure_{};
    mrhiResourceId sunMap_{};
    mrhiResourceId reaches_{};
    std::vector<mrhiResourceId> levels_;
    /// Each halving, then each doubling, from the smallest level up.
    std::vector<mrhiPassId> down_;
    std::vector<mrhiPassId> up_;
};

} // namespace rawframe::render_scene_gpu
