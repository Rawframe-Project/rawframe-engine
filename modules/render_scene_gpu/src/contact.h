#pragma once

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the contact shadows' pass reads (std140): the jittered
/// view's inverse, from clip space to the eye-relative World, and the view
/// itself; the direction toward the sun; the length (nought where the view
/// asks for none), the near plane, and how many bodies cast a shadow.
struct ContactBlock {
    Matrix4 toPoint{};
    Matrix4 viewProjection{};
    std::array<float, 4> toSun{};
    std::array<float, 4> settings{};
};
static_assert(sizeof(ContactBlock) == 160, "the contact shadows' shader reads its block as 160 bytes");

/// The screen-space contact shadows, when the view asks: a
/// pass after the prepass follows each point toward the sun through the
/// prepass's depth, and the lit pass shades the sun's light by what it
/// found, and by what the bodies of lit particles between it and the sun,
/// steam and smoke, leave of it. Its target is the frame's own.
class ContactPass {
public:
    explicit ContactPass(mrhiDevice* native) noexcept;

    /// Whether `frame` needs it: its view asks, or a body casts a shadow.
    [[nodiscard]] static bool asked(const render_scene::SceneFrame& frame) noexcept;
    /// Whether it has to tell what casts nothing from the rest, which only the
    /// prepass's surfaces do: a view asks, and such a model is drawn.
    [[nodiscard]] static bool tells(const render_scene::SceneFrame& frame) noexcept;

    /// Joins the open frame if its view asks and `made`, its pipeline is
    /// made, at `width` by `height`, seen through `block`'s view: its
    /// target and block declared, and what the upload pass writes added to
    /// `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const FrameBlock& block,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);

    [[nodiscard]] bool enabled() const noexcept;
    /// How much of the sun's light reaches each point.
    [[nodiscard]] mrhiResourceId lit() const noexcept;

    /// Its pass, after the prepass that wrote `depth` and `surfaces`; without
    /// those, `surfaces` is any texture and all that is drawn casts.
    result::Status addPasses(mrhiResourceId depth, mrhiResourceId surfaces, bool surfaced);

    /// Its write, in the upload pass.
    result::Status write(mrhiPassId upload);

    /// Its pass recorded.
    result::Status record(const Pipelines& pipelines);

private:
    [[nodiscard]] std::uint64_t shadowBytes() const noexcept;
    [[nodiscard]] std::uint64_t cellBytes() const noexcept;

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
    mrhiResourceId lit_{};
    mrhiPassId pass_{};
};

} // namespace rawframe::render_scene_gpu
