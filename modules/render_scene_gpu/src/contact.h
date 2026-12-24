#pragma once

#include "blocks.h"
#include "land.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the contact shadows' pass reads (std140): the jittered
/// view's inverse, from clip space to the eye-relative World, and the view
/// itself; the direction toward the sun; the length (nought where the view
/// asks for none), the near plane, how many bodies cast a shadow, and one
/// for the land's; where the eye is on the land's map; the sun's width with
/// the meters between the map's texels; and half a line of the picture a meter
/// ahead, with how much of the sun's disc is over the horizon.
struct ContactBlock {
    Matrix4 toPoint{};
    Matrix4 viewProjection{};
    std::array<float, 4> toSun{};
    std::array<float, 4> settings{};
    std::array<float, 4> eye{};
    std::array<float, 4> land{};
    std::array<float, 4> far{};
};
static_assert(sizeof(ContactBlock) == 208, "the contact shadows' shader reads its block as 208 bytes");

/// What of the sun's light reaches each point the prepass left, past what
/// its shadow maps hold, in one target the lit pass reads: the screen-space
/// contact shadows, when the view asks, which follow the point toward the
/// sun through the prepass's depth; what the bodies of lit particles between
/// it and the sun, steam and smoke, leave of it; and the far land's shadow,
/// by its map. The target is the frame's own.
class ContactPass {
public:
    explicit ContactPass(mrhiDevice* native) noexcept;

    /// Whether `frame` needs it whatever its land: its view asks, or a body
    /// casts a shadow.
    [[nodiscard]] static bool asked(const render_scene::SceneFrame& frame) noexcept;
    /// Whether it has to tell what casts nothing from the rest, which only the
    /// prepass's surfaces do: a view asks, and such a model is drawn.
    [[nodiscard]] static bool tells(const render_scene::SceneFrame& frame) noexcept;

    /// Joins the open frame if it is asked or has `land`'s map, and
    /// `made`, its pipeline is made, at `width` by `height`, seen through
    /// `block`'s view: its target and block declared, and what the upload
    /// pass writes added to `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const LandShadow& land,
                           const FrameBlock& block,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);

    [[nodiscard]] bool enabled() const noexcept;
    /// Whether it looks for what stands close by, as the view asked.
    [[nodiscard]] bool close() const noexcept;
    /// How much of the sun's light reaches each point.
    [[nodiscard]] mrhiResourceId lit() const noexcept;

    /// Its pass, after the prepass that wrote `depth` and, where `surfaced`,
    /// `surfaces`, without which all that is drawn casts; and after `land`'s
    /// own. `none` stands in for a picture the frame has not.
    result::Status addPasses(
        mrhiResourceId depth, mrhiResourceId surfaces, bool surfaced, const LandShadow& land, mrhiResourceId none);

    /// Its write, in the upload pass.
    result::Status write(mrhiPassId upload);

    /// Its pass recorded.
    result::Status record(const Pipelines& pipelines);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    [[nodiscard]] std::uint64_t shadowBytes() const noexcept;
    [[nodiscard]] std::uint64_t cellBytes() const noexcept;

    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    bool enabled_ = false;
    ContactBlock block_;
    /// The frame's bodies, until they are written.
    const particles::Frame* bodies_ = nullptr;
    mrhiResourceId blockResource_{};
    mrhiResourceId shadowsResource_{};
    mrhiResourceId cellsResource_{};
    mrhiResourceId depth_{};
    mrhiResourceId surfaces_{};
    mrhiResourceId reaches_{};
    mrhiResourceId heights_{};
    mrhiResourceId lit_{};
    mrhiPassId pass_{};
};

} // namespace rawframe::render_scene_gpu
