#pragma once

// The UI's draw-command list on the device (the one render path): a
// tree's boxes drawn over the frame's picture in their
// paint order, each a rounded box by its signed distance, its border
// inside it, smoothed over a pixel, inside its clip, premultiplied and
// blended over what is behind it in linear light, inside its clip and
// every clip that one is inside; and its images in their place in
// the order, each its texture's part stretched or in nine slices;
// its shadows, as CSS's box-shadow, blurred by a Gaussian; and its
// boxes' gradients over their fills, moving through premultiplied Oklab;
// and its glyph runs, each glyph's coverage read from the tree's
// glyph atlas, held on the device as a texture made again when the atlas
// changes. A target that shows the UI apart, a headset's panel,
// has it drawn there, on clear, instead of over the picture.

#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/textures.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"
#include "rawframe/ui/frames.h"
#include "rawframe/ui/tree.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace rawframe::render_canvas_gpu {

/// The image a list names, decoded; none while it is not ready.
using ImageSource = std::function<std::shared_ptr<const texture::Texture>(std::uint64_t id)>;
/// An image the list names drawn from a texture already on the device
/// (`ui::UiFrames::deviceImage`); none for one drawn from the ImageSource.
using DeviceImageSource = std::function<std::optional<ui::UiFrames::DeviceImage>(std::uint64_t id)>;

struct UiStatistics {
    /// Frames the list was drawn in, those on a headset's panel,
    /// and its boxes drawn in all.
    std::uint64_t frames = 0;
    std::uint64_t framesOnPanel = 0;
    std::uint64_t boxes = 0;
    /// Images drawn in all, and those left out while their texture was not
    /// ready or past the textures held.
    std::uint64_t images = 0;
    std::uint64_t imagesWaiting = 0;
    /// Shadows drawn in all.
    std::uint64_t shadows = 0;
    /// Runs of glyphs drawn in all, and their glyphs (spaces among them),
    /// and runs left out while the atlas was not held.
    std::uint64_t glyphRuns = 0;
    std::uint64_t glyphs = 0;
    std::uint64_t glyphRunsWaiting = 0;
    /// Of the runs drawn, those drawn from distance fields.
    std::uint64_t fieldRuns = 0;
    /// And those with color glyphs.
    std::uint64_t colorRuns = 0;
};

class UiRenderer final : public render::FrameRecorder {
public:
    /// On `device`, which must be ready and must outlive it.
    [[nodiscard]] static result::Result<std::unique_ptr<UiRenderer>> create(render::Device& device);

    UiRenderer(const UiRenderer&) = delete;
    UiRenderer& operator=(const UiRenderer&) = delete;
    ~UiRenderer() override;

    /// What the next frame draws: `list`, from the picture's top left, its
    /// logical pixels `list.scale` of the picture's each, its images from
    /// `images`, uploaded once and held, or from textures already on the
    /// device (`deviceImages`), sampled where they are, a shared one only
    /// in this side's turn; nothing for none. It is read until the frame is
    /// made.
    void prepare(const ui::DrawList* list, ImageSource images = {}, DeviceImageSource deviceImages = {}) noexcept;
    /// Draws in the frame's aside of `window` (`render::Frame::asides`),
    /// and nothing where the frame has none of it, rather than over
    /// the picture; none draws over the picture again.
    void aim(std::optional<std::uint64_t> window) noexcept;
    /// What a picture nothing else draws into is while this one's pipelines are
    /// compiled, in linear light: the ground of a list that covers all, so that
    /// no black comes before it.
    void meanwhile(const std::array<float, 3>& ground) noexcept;

    /// How strongly a list that covers all lies over what is behind it, 0 to 1,
    /// from the next frame on. It fades as one picture: what a box or an image
    /// of it hides stays hidden.
    void fade(float strength) noexcept;

    void plan(render::UploadBudget& uploads, std::uint32_t height) override;
    [[nodiscard]] result::Status declare(render::Frame& frame) override;
    [[nodiscard]] result::Status record(render::Frame& frame) override;
    void ended(bool submitted) noexcept override;

    /// The textures refused since it was last asked, each once: they are drawn
    /// as white.
    [[nodiscard]] std::vector<render::RefusedTexture> refusedTextures();
    [[nodiscard]] const UiStatistics& statistics() const noexcept;

    struct State;

private:
    explicit UiRenderer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::render_canvas_gpu
