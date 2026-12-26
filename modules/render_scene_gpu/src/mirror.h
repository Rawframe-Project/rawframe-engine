#pragma once

// The mirror in a view: the frame the scene queued for it
// (`SceneFrame::mirror`), drawn by the view's meshes, textures, pipelines
// and exposure into a picture of its own before the view's lit pass, for the
// reflections' pass to read.

#include "casting.h"
#include "meshes.h"
#include "models.h"
#include "pipelines.h"
#include "probes.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "runs.h"
#include "skinning.h"
#include "timing.h"
#include "view_buffers.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A frame's mirror as the reflections' pass reads it: its picture, whose
/// levels are each half the one before, and its depth; its view, taking
/// places relative to the mirror's own eye, and that view's inverse; the
/// surface (`SceneMirror`); and the way from the mirror's eye to the view's.
struct MirrorSeen {
    mrhiResourceId picture{};
    mrhiResourceId depth{};
    std::uint32_t levels = 1;
    Matrix4 viewProjection{};
    Matrix4 toPoint{};
    std::array<float, 4> surface{};
    float waves = 0;
    /// How much of it the surface shows.
    float share = 1;
    std::array<float, 3> shift{};
    /// The part of the picture that is drawn: its low corner and its high
    /// one, from nought to one, the first row at the top.
    std::array<float, 4> window{0, 0, 1, 1};
};

/// The scene's models and sky as the mirror shows them, without what is the
/// view's alone: no effect of the screen, no decals, no samples but for a
/// pane, and no model that lets through what is behind it. The sun's shadows
/// are the view's, or its own where its frame has cascades. The air lies over
/// it from the surface on, as if every way there were straight, so its levels
/// blur a thing and the air before it as one; the reflections' pass lays that
/// before the surface.
class MirrorPass {
public:
    explicit MirrorPass(mrhiDevice* native) noexcept;

    /// Joins the open frame if `frame` has a mirror and the pipelines that
    /// halve its picture are `made`: `view`, the view's block and sky, gives
    /// what the two share. What the upload pass writes is added to `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           bool skinned,
                           const std::map<std::uint64_t, const HeldMesh*>& usable,
                           const MirroredPlants& plants,
                           const ViewBuffers& view,
                           const ProbeAtlas& probes,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::uint32_t samples,
                           std::vector<mrhiAccess>& writes);

    /// `Pipelines::wantSides` and `ModelPasses::settleSides` of what it draws.
    void settleSides(Pipelines& pipelines, bool sampled) {
        if (enabled_) {
            pipelines.wantSides(buffers_.placed, false, sampled);
            models_.settleSides(buffers_.placed, pipelines, false);
        }
    }

    /// What the reflections' pass reads, none where the mirror is a pane; and
    /// what the pane's own model does.
    [[nodiscard]] const MirrorSeen* seen() const noexcept;
    [[nodiscard]] const MirrorSeen* pane() const noexcept;
    /// Whether it is drawn, for either.
    [[nodiscard]] bool enabled() const noexcept {
        return enabled_;
    }
    /// How many draws it makes.
    [[nodiscard]] std::size_t drawn() const noexcept;

    /// Its depth, and what of it asks the view's maps of the sun: seen through
    /// `block`, `width` by `height`.
    [[nodiscard]] mrhiResourceId solidDepth() const noexcept {
        return models_.solidDepth();
    }
    [[nodiscard]] const FrameBlock& block() const noexcept {
        return buffers_.block;
    }
    [[nodiscard]] std::uint32_t width() const noexcept {
        return width_;
    }
    [[nodiscard]] std::uint32_t height() const noexcept {
        return height_;
    }

    /// Its passes, reading `reads`, what any view's lit pass reads, besides
    /// its own: first its depth, and then its light, which reads `late` too, a
    /// sun's map drawn between the two.
    result::Status addDepth(const DeviceMeshes& meshes, const std::vector<mrhiAccess>& reads);
    result::Status addLight(const std::vector<mrhiAccess>& late);
    result::Status write(mrhiPassId upload);
    /// Its passes recorded in that order, with what the view draws with, `table`
    /// having white wherever only the view has something, and the sky's table.
    result::Status recordDepth(const Drawing& view);
    result::Status recordLight(const Drawing& view, std::array<mrhiBinding, 4> sky);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        models_.timeBy(timer, "mirror depth", "mirror lit");
        shadows_.timeBy(timer, "mirror shadows");
    }

private:
    /// `view` as it draws the mirror's own frame.
    [[nodiscard]] Drawing ownOf(const Drawing& view) const;

    mrhiDevice* native_ = nullptr;
    bool enabled_ = false;
    bool pane_ = false;
    MirrorSeen seen_;
    ViewBuffers buffers_;
    DeviceSkinning skinning_;
    ModelPasses models_;
    /// Its own shadow maps of the sun, joined where `shadowed_`.
    ShadowPasses shadows_;
    bool shadowed_ = false;
    /// What its passes read in the open frame.
    std::vector<mrhiAccess> reads_;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    mrhiPassId copying_{};
    std::vector<mrhiPassId> halving_;
};

} // namespace rawframe::render_scene_gpu
