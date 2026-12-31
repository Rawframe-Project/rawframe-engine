#pragma once

// The scene's frames as a device draws them: what the scene
// participant queued in this Host iteration's `present`, the view's size,
// and the meshes and textures its draws name, for the GPU half to record
// after it.

#include "rawframe/composition/participant.h"
#include "rawframe/execution/time.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/texture/texture.h"
#include "rawframe/world_replication/joining.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// A render texture's frame: its identity and size, and
/// the frame its view queued this Host iteration; none while no view names
/// it.
struct TextureFrame {
    std::uint64_t id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    const SceneFrame* frame = nullptr;
};

/// A local player's region of the window in split-screen, in pixels from its top left, and the frame queued for it;
/// none while its client has no World.
struct RegionFrame {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    const SceneFrame* frame = nullptr;
};

/// A headset's eye's frame: the first local player's view drawn
/// from the eye, `width` by `height` pixels through a frustum as wide each
/// way as the eye's widest angle, and where that picture lies over the
/// eye's image (left, top, width, height in the image's pixels, past its
/// edges where the eye's field is narrower on that side), so the image
/// shows what its field of view sees; none while the headset shows
/// nothing.
struct EyeFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::array<float, 4> viewport{};
    const SceneFrame* frame = nullptr;
};

class SceneFrames {
public:
    SceneFrames() = default;
    SceneFrames(const SceneFrames&) = delete;
    SceneFrames& operator=(const SceneFrames&) = delete;
    virtual ~SceneFrames() = default;

    /// The frame queued in this Host iteration's `present`, until the next
    /// iteration's `presentation_extract`; none in an iteration that queued
    /// none, and while the scene is idle.
    [[nodiscard]] virtual const SceneFrame* queued() const noexcept = 0;
    /// Whether nothing is to be waited for: a game without models, or a World
    /// whose server refused this client or was lost.
    [[nodiscard]] virtual bool idle() const noexcept = 0;
    /// Whether the last World copied out had where it is seen from: its
    /// player, or an editor's look. Until then a frame is a sky alone.
    [[nodiscard]] virtual bool seen() const noexcept = 0;
    /// How much of the Worlds is on its way still that the process's local
    /// players joined.
    [[nodiscard]] virtual world_replication::Joining joining() const noexcept = 0;
    /// The game's render textures, each with the frame its view queued in
    /// this Host iteration's `present`, until the next iteration's
    /// `presentation_extract`; a device draws them before the view's.
    [[nodiscard]] virtual std::span<const TextureFrame> textureFrames() const noexcept = 0;
    /// In split-screen, each local player's region and frame, the
    /// first's the frame `queued` gives, in the players' order, each
    /// composed over those before; none while one player fills the window.
    /// Kept as `textureFrames` is.
    [[nodiscard]] virtual std::span<const RegionFrame> regionFrames() const noexcept = 0;
    /// A headset's eyes' frames, the left first, queued in this Host
    /// iteration's `present` and kept as `textureFrames` is; none while no
    /// headset shows the game.
    [[nodiscard]] virtual std::span<const EyeFrame> eyeFrames() const noexcept = 0;
    /// `resting` is asked in each Host iteration's `present`, before a frame
    /// is queued: where it says yes the device draws none in it, so none is
    /// queued, and the next covers the time since the last. Empty, every
    /// iteration queues its frames.
    virtual void restsWhen(std::function<bool(const composition::HostFrame&)> resting) = 0;
    /// A device took this Host iteration's frames to draw: `regionFrames`',
    /// `eyeFrames`' and `textureFrames`', besides those it said it `missed`,
    /// and `queued`'s or a tool's in its place. One whose picture stands, so
    /// is not drawn again, is taken too. A render texture's drawn on demand
    /// that it did not take is offered again, as one missed.
    virtual void taken() noexcept = 0;
    /// `chosen` is told of the frame in each `present` that queues one, before
    /// anything waits for the device: the place for what needs none of it.
    /// Empty, nobody is told.
    virtual void whenChosen(std::function<void(const SceneFrame&)> chosen) = 0;
    /// `lost` is asked before each extraction, where the frames queued last
    /// were `taken`: how many came to nothing on the device
    /// (`render::Frames::lost`). One is as if none had taken it. After two every
    /// scene begins anew. Empty, what is taken is drawn.
    virtual void lostWhen(std::function<std::uint32_t()> lost) = 0;
    /// The color around the regions, 8-bit sRGB: a constrained aspect's
    /// bars, else black.
    [[nodiscard]] virtual std::array<std::uint8_t, 3> bars() const noexcept = 0;
    /// The share of its region's pixels each way a local player's view is
    /// drawn at: `scene.render_scale_percent`, one
    /// unless asked, lower while the frames do not keep up where a client
    /// allows; the view is scaled to its region.
    [[nodiscard]] virtual float renderScale() const noexcept = 0;
    /// A frame the device drew is done: it certainly took `atLeast` there,
    /// and at most `atMost`, where it was to take no longer than `budget`.
    /// Where a client allows a lower render scale, the scale follows.
    virtual void paced(execution::MonotonicDuration atLeast,
                       execution::MonotonicDuration atMost,
                       execution::MonotonicDuration budget) noexcept = 0;
    /// The device did not draw the frame the render texture `id` was last
    /// given: one drawn on demand is offered it again in the next
    /// iteration, unless a new one is due.
    virtual void missed(std::uint64_t id) noexcept = 0;
    /// The view's size in pixels: `scene.width` and `scene.height` until
    /// what shows it sets another.
    [[nodiscard]] virtual std::uint32_t width() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t height() const noexcept = 0;
    /// The view's size from the next frame on, as the window it is shown in
    /// has it: the camera's aspect follows. Sides of nought are ignored.
    virtual void resize(std::uint32_t width, std::uint32_t height) noexcept = 0;
    /// Queues a frame from `camera` now, in place of the one queued, from
    /// the World last extracted: for a tool drawing the scene from
    /// elsewhere. The next `present` queues the view's own again;
    /// the models' motion then is measured from this frame. None while the
    /// scene is idle.
    [[nodiscard]] virtual const SceneFrame* queueFrom(const SceneCamera& camera) noexcept = 0;
    /// Every frame shows the World last extracted, as it was at that moment,
    /// until told otherwise: for a tool taking several pictures that belong
    /// together. The World itself runs on, and what a frame samples is still
    /// read.
    virtual void hold(bool holds) noexcept = 0;
    /// A texture the scene asked for that is still being read, if one is: a
    /// frame that samples it is drawn without. One that could not be read is
    /// none of them.
    [[nodiscard]] virtual std::optional<std::uint64_t> reading() const noexcept = 0;
    /// The reflection probes last extracted, where their poses put them;
    /// none while the scene is idle.
    [[nodiscard]] virtual std::span<const ProbeInstance> probes() const noexcept = 0;
    /// And the punctual lights.
    [[nodiscard]] virtual std::span<const LightInstance> lamps() const noexcept = 0;
    /// The mesh a draw names, the game's or the engine's; none for another,
    /// while the scene is idle, and while one that was let go of is read again.
    [[nodiscard]] virtual std::shared_ptr<const mesh::Mesh> mesh(std::uint64_t id) const = 0;
    /// How much there is of it, there or not; none for another.
    [[nodiscard]] virtual std::optional<mesh::Extent> extent(std::uint64_t id) const = 0;
    /// Of every mesh a draw may name; none while the scene is idle.
    [[nodiscard]] virtual std::vector<mesh::Extent> extents() const = 0;
    /// A device has mesh `id` whole: the scene may let it go.
    virtual void sent(std::uint64_t id) noexcept = 0;
    /// A device needs it again: it is read, if it was let go of.
    virtual void needs(std::uint64_t id) = 0;
    /// The bytes of the textures the game declares, but for the largest, which
    /// have memory of their own on a device; nought while the scene is idle.
    [[nodiscard]] virtual std::uint64_t textureBytes() const noexcept = 0;
    /// The texture a material samples, decoded and held; none while
    /// it is not ready, for one the game does not declare, and while the
    /// scene is idle.
    [[nodiscard]] virtual std::shared_ptr<const texture::Texture> texture(std::uint64_t id) const = 0;
};

inline constexpr composition::Capability<SceneFrames> kSceneFrames{"rawframe.render_scene.frames"};

} // namespace rawframe::render_scene
