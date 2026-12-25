#pragma once

// The canvas's GPU half: the draws the
// queue stage built recorded into the frame `render` owns. Each
// texture they name is uploaded once as it was decoded, and again when a
// reload replaces it; the quads' vertices and indices are written each
// frame; and the draws are made in their order, each blending over what is
// behind it, into the frame's picture, after the scene's; then the
// particles, trails, and beams, over every sprite, through the device half
// the scene's share.
//
// Its own module, apart from the CPU half, because the device is not on
// every client yet: the bots count draws without a device, so the CPU half
// builds everywhere and this only where Maul RHI does. Client only.

#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_canvas/canvas.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::render_canvas_gpu {

/// The texture the game names `id`, decoded; none while it is not ready.
using TextureSource = std::function<std::shared_ptr<const texture::Texture>(std::uint64_t id)>;

/// The limit points as the canvas's GPU half has them.
struct RendererLimits {
    /// Textures held on the device at once; a draw naming one past them is
    /// left out.
    std::size_t maximumTextures = 256;
    /// The `upload_bytes_per_frame`: a texture that would pass it has what
    /// is left of it and the rest in later frames (`deferred`), its draws
    /// left out until it is whole. At most three quarters of what the
    /// device uploads in a frame by default, and less where others draw in
    /// the same frame (`render::UploadBudget`).
    std::uint64_t uploadBytesPerFrame = render::kFrameUploadBytes / 4 * 3;
};

struct RendererStatistics {
    /// Frames it drew in, submitted.
    std::uint64_t frames = 0;
    /// Frames with a canvas to draw before its pipeline was ready.
    std::uint64_t framesWaiting = 0;
    std::uint64_t draws = 0;
    /// Draws left out: their texture not ready, in a format the device does
    /// not take, deferred, or past the textures held.
    std::uint64_t drawsLeftOut = 0;
    std::uint64_t texturesUploaded = 0;
    std::uint64_t uploadBytes = 0;
    std::uint64_t uploadsDeferred = 0;
    /// Textures made anew for a reload's new revision of another shape.
    std::uint64_t texturesReplaced = 0;
    /// Written again in place for a reload's new revision of the same
    /// shape.
    std::uint64_t texturesRewritten = 0;
    /// Emitters, their particles, and the trails and beams drawn, over
    /// every frame.
    std::uint64_t emittersDrawn = 0;
    std::uint64_t particlesDrawn = 0;
    /// Particles past what its views may upload of them in a frame.
    std::uint64_t particlesLeftOut = 0;
    std::uint64_t ribbonsDrawn = 0;
};

class CanvasRenderer final : public render::FrameRecorder {
public:
    /// Makes the sprite pipeline on `device`, which must be ready and must
    /// outlive this. The pipeline is made as Maul RHI answers: frames made
    /// before then draw no canvas.
    [[nodiscard]] static result::Result<std::unique_ptr<CanvasRenderer>> create(render::Device& device,
                                                                                RendererLimits limits = {});

    ~CanvasRenderer() override;

    /// What the next frame draws: `frame`'s draws, the textures they name
    /// uploaded if they must be; nothing for none; in `region` of the
    /// frame's picture (left, top, width, height in pixels: a local
    /// player's in split-screen), or the whole for none, the picture
    /// cleared to `bars` (8-bit sRGB) if this is the first to draw
    /// into it. All are held until the frame is made.
    void prepare(const render_canvas::CanvasFrame* frame,
                 TextureSource textures,
                 std::optional<std::array<std::uint32_t, 4>> region = std::nullopt,
                 std::array<std::uint8_t, 3> bars = {});

    void plan(render::UploadBudget& uploads, std::uint32_t height) override;
    [[nodiscard]] result::Status declare(render::Frame& frame) override;
    [[nodiscard]] result::Status record(render::Frame& frame) override;
    void ended(bool submitted) noexcept override;

    /// What its last frame lacked: its pipelines, textures not there, and the
    /// picture itself. Nothing once one was drawn whole.
    [[nodiscard]] render::Lacking lacking() const noexcept;
    /// The textures refused since it was last asked, each once: they are drawn
    /// as white.
    [[nodiscard]] std::vector<render::RefusedTexture> refusedTextures();
    [[nodiscard]] const RendererStatistics& statistics() const noexcept;

    struct State;

private:
    explicit CanvasRenderer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::render_canvas_gpu
