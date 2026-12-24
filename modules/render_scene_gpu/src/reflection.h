#pragma once

#include "blocks.h"
#include "mirror.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the reflections' pass reads (std140): the jittered view's
/// inverse, from clip space to the eye-relative World; the view itself;
/// the frame before's view taking this frame's places; the distance
/// followed, the near plane, and one where there is a picture before to
/// follow it in, and one where there is a mirror; then that mirror's
/// (`MirrorSeen`), the last of its shift its levels, and the view's air.
struct ReflectionBlock {
    Matrix4 toPoint{};
    Matrix4 viewProjection{};
    Matrix4 previous{};
    std::array<float, 4> settings{};
    Matrix4 mirror{};
    Matrix4 mirrorToPoint{};
    std::array<float, 4> surface{};
    std::array<float, 4> shift{};
    std::array<float, 4> window{};
    std::array<float, 4> turned{};
    render::AirBlock air{};
};
static_assert(sizeof(ReflectionBlock) == 3040, "the reflections' shader reads its block as 3040 bytes");

/// What smooth points reflect of the scene. On the view's mirror, what its
/// picture shows there. Elsewhere, when the view asks for screen-space
/// reflections and the temporal pass holds a picture before: from the
/// prepass's depth and surfaces, each point's reflection is followed through
/// the depth, and what the picture before saw where it meets something is
/// taken, with how much. The lit pass lays it over what the probe or the sky
/// would give. Its target is the frame's own.
class ReflectionPass {
public:
    explicit ReflectionPass(mrhiDevice* native) noexcept;

    /// Joins the open frame if it has a `mirror`, or its view asks and
    /// `before`, the temporal pass's picture before, is one to read (none
    /// for none), at `width` by `height`, seen through `block`'s view: its
    /// target and block declared, and what the upload pass writes added to
    /// `writes`. `white` is bound for a picture there is none of.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const FrameBlock& block,
                           mrhiResourceId before,
                           const MirrorSeen* mirror,
                           mrhiResourceId white,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);

    [[nodiscard]] bool enabled() const noexcept;
    /// What each point reflects, pre-exposed, and how much in its alpha:
    /// below nought where the point is of a model whose thickness reaches
    /// behind it.
    [[nodiscard]] mrhiResourceId reflected() const noexcept;

    /// Its pass, after the prepass that wrote `depth`, which the points are
    /// taken from, `solid`, the opaque models', which their reflections are
    /// followed through, `surfaces`, and
    /// `bent`, the normals the materials bent, seen by the `exposure` the
    /// device holds.
    result::Status addPasses(mrhiResourceId depth,
                             mrhiResourceId solid,
                             mrhiResourceId surfaces,
                             mrhiResourceId bent,
                             mrhiResourceId exposure);

    /// Its write, in the upload pass.
    result::Status write(mrhiPassId upload);

    /// Its pass recorded.
    result::Status record(const Pipelines& pipelines);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    bool enabled_ = false;
    ReflectionBlock block_;
    mrhiResourceId blockResource_{};
    mrhiResourceId before_{};
    mrhiResourceId depth_{};
    mrhiResourceId solid_{};
    mrhiResourceId surfaces_{};
    mrhiResourceId bent_{};
    mrhiResourceId exposure_{};
    /// The mirror's picture and its depth; white and the view's own where
    /// there is none.
    mrhiResourceId mirrored_{};
    mrhiResourceId mirroredDepth_{};
    mrhiResourceId reflected_{};
    mrhiPassId pass_{};
};

} // namespace rawframe::render_scene_gpu
