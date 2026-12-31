#pragma once

// The 3D scene's GPU half: the draws the
// queue stage built recorded into the frame `render` owns, first. Each mesh they name is
// uploaded once, positions and normals together; each frame writes the
// draws' placements and the frame's view and light, and records a depth
// prepass, the models lit by the sun and sky into a scene-linear FP16
// target, pre-exposed, over a reversed-Z depth, and
// the frame's picture: the scene target mapped for display by AgX into
// sRGB, every pixel of it.
// Consecutive draws of one mesh are one instanced draw.
//
// Its own module, apart from the CPU half, as the canvas's is: the
// device is not on every client yet. Client only.

#include "rawframe/base/bits128.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/render_scene_gpu/states.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rawframe::render_scene_gpu {

/// The mesh a draw names; none for one that cannot be drawn. A source that lets
/// a mesh go once the device has it (`SceneRenderer::takeSent`) tells how much
/// there is of it too, and gives none while the mesh is read again.
class MeshSource {
public:
    using Given = std::function<std::shared_ptr<const mesh::Mesh>(std::uint64_t id)>;
    using Known = std::function<std::optional<mesh::Extent>(std::uint64_t id)>;

    MeshSource() = default;
    template <typename Gives>
        requires(!std::same_as<std::remove_cvref_t<Gives>, MeshSource> && std::constructible_from<Given, Gives>)
    MeshSource(Gives&& gives) : given_(std::forward<Gives>(gives)) {
    }
    MeshSource(Given given, Known known) : given_(std::move(given)), known_(std::move(known)) {
    }

    explicit operator bool() const noexcept {
        return static_cast<bool>(given_);
    }
    [[nodiscard]] std::shared_ptr<const mesh::Mesh> operator()(std::uint64_t id) const {
        return given_(id);
    }
    /// How much there is of mesh `id`, given or still to be read again; none
    /// for one that cannot be drawn.
    [[nodiscard]] std::optional<mesh::Extent> extent(std::uint64_t id) const;

private:
    Given given_;
    Known known_;
};
/// The texture a material samples, decoded; none while it is not ready.
using TextureSource = std::function<std::shared_ptr<const texture::Texture>(std::uint64_t id)>;

/// The limit points as the scene's GPU half has them.
struct RendererLimits {
    /// Meshes a view draws in a frame at the most. One that would draw more
    /// leaves out those past them, and `meshesPast` says so.
    std::size_t maximumMeshes = 1024;
    /// Textures the views of a frame draw from together at the most; a material
    /// sampling one past them samples white, and `refusedTextures` names it.
    /// What they take is bounded where they are read.
    std::size_t maximumTextures = 4096;
    /// The `upload_bytes_per_frame`: the frame's placements first,
    /// then meshes, then the materials' textures; one that would pass it
    /// has what is left of it and the rest in later frames (`deferred`), a
    /// mesh's draws left out and a texture sampled as white until it is
    /// whole. At most three quarters of what the device uploads in a frame
    /// by default, and less where other views, the canvas or the UI draw in
    /// the same frame (`render::UploadBudget`).
    std::uint64_t uploadBytesPerFrame = render::kFrameUploadBytes / 4 * 3;
    /// The most a frame uploads of what the Worlds' models draw out of every
    /// view (`SceneFrame::named`), so that a cut finds it there: a third of what
    /// is left for what is in view, so the frames before a cut are no slower for
    /// it. Nought loads nothing ahead.
    std::uint64_t uploadBytesAhead = render::kFrameUploadBytes / 4;
    /// The meshes and the textures held on the device beside `maximumMeshes` and
    /// `maximumTextures`, all views' together: where room is short, the one
    /// longest not drawn goes. Of these, as of the bytes ahead, a view that
    /// shares another's (`create`) takes the first one's.
    std::size_t meshesAhead = 3072;
    std::size_t texturesAhead = 1024;
    /// The clumps of its covers a view has room for, 116 bytes each on the
    /// device for the frame; past them, the furthest blocks go without
    /// (`clumpsLeftOut`).
    std::uint32_t maximumClumps = 1U << 18U;
    /// The grounds in reach a view grows them on, the nearest; the others go
    /// without (`coverGroundsLeftOut`).
    std::uint32_t maximumCoverGrounds = 64;
    /// The same of its stands' plants, the camera's view and the shadows'
    /// together (`plantsLeftOut`).
    std::uint32_t maximumPlants = 1U << 18U;
};

/// A frame's meshes left out for want of room: how many, one of them, and how
/// many are drawn.
struct MeshesPast {
    std::uint64_t mesh = 0;
    std::size_t count = 0;
    std::size_t drawn = 0;
};

struct RendererStatistics {
    /// Frames it drew in, submitted.
    std::uint64_t frames = 0;
    /// Frames with a scene to draw before its pipelines were ready.
    std::uint64_t framesWaiting = 0;
    /// Models drawn, and the draw calls they took.
    std::uint64_t models = 0;
    std::uint64_t drawCalls = 0;
    /// Models left out: their mesh not given, deferred, or past the meshes
    /// held.
    std::uint64_t modelsLeftOut = 0;
    /// Posed models whose vertices were skinned, summed over frames.
    std::uint64_t modelsSkinned = 0;
    /// The draws covers' clumps took, one a mesh of a kind in a ring, and
    /// the clumps there was no room for at most, summed over frames.
    std::uint64_t clumpDraws = 0;
    std::uint64_t clumpsLeftOut = 0;
    std::uint64_t coverGroundsLeftOut = 0;
    /// The same of stands: a draw a mesh of a kind in the view or a
    /// shadow's square; and the plants there was no room for.
    std::uint64_t plantDraws = 0;
    std::uint64_t plantsLeftOut = 0;
    /// The squares of the lamps' shadow atlas, summed over frames, and those of
    /// them whose still casters were drawn anew.
    std::uint64_t lightSquares = 0;
    std::uint64_t lightSquaresAnew = 0;
    /// Effects whose pipelines a prewarm asked for before a frame did.
    std::uint64_t effectsPrewarmed = 0;
    std::uint64_t meshesUploaded = 0;
    /// Meshes let go for another's room.
    std::uint64_t meshesLetGo = 0;
    /// Uploads begun or gone on with for what no frame drew yet.
    std::uint64_t uploadsAhead = 0;
    /// Frames that had no room left for any of it, though something was lacking:
    /// where they are many, a cut finds as little there as without.
    std::uint64_t framesNoRoomAhead = 0;
    /// The bytes of the meshes and the textures that lie on the device now, for
    /// all views that share them.
    std::uint64_t meshBytesHeld = 0;
    /// The bytes of the blocks that the meshes lie in; the blocks made for a mesh
    /// that found no room, past those `expect` made; and the longest that the
    /// device took to make one of these.
    std::uint64_t meshBlockBytes = 0;
    std::uint64_t meshBlocksLate = 0;
    std::chrono::nanoseconds slowestMeshBlock{};
    std::uint64_t textureBytesHeld = 0;
    /// The materials' textures uploaded, and their bytes, apart
    /// from the meshes'.
    std::uint64_t texturesUploaded = 0;
    std::uint64_t textureBytes = 0;
    std::uint64_t uploadBytes = 0;
    std::uint64_t uploadsDeferred = 0;
    /// Frames antialiased over time, and those of them that reused the
    /// picture before.
    std::uint64_t framesResolved = 0;
    std::uint64_t historyReused = 0;
    /// Frames whose exposure was metered from what they saw.
    std::uint64_t framesMetered = 0;
    /// Frames antialiased by FXAA.
    std::uint64_t framesSmoothed = 0;
    /// Frames with an editor's overlay drawn over their picture, the
    /// pieces drawn, and the frames of those with the ground's grid.
    std::uint64_t framesOverlaid = 0;
    std::uint64_t overlayPieces = 0;
    std::uint64_t framesGrounded = 0;
    /// Frames with ambient occlusion, with bloom, with local exposure, with
    /// screen-space reflections, with motion blur, with depth
    /// of field, and with contact shadows.
    std::uint64_t framesOccluded = 0;
    std::uint64_t framesBloomed = 0;
    /// Frames whose lamps with a size had soft shadows.
    std::uint64_t framesSoftlyLit = 0;
    std::uint64_t framesLocallyExposed = 0;
    std::uint64_t framesReflected = 0;
    /// Frames with a mirror.
    std::uint64_t framesMirrored = 0;
    std::uint64_t framesMotionBlurred = 0;
    std::uint64_t framesFocused = 0;
    std::uint64_t framesContactShadowed = 0;
    /// Frames shaded by the far land, and how many times its map was made.
    std::uint64_t framesLandShadowed = 0;
    std::uint64_t landShadowsMade = 0;
    /// Decals drawn, summed over the frames.
    std::uint64_t decalsDrawn = 0;
    /// Reflection probes drawn, summed over the frames.
    std::uint64_t probesDrawn = 0;
    /// The rooms whose air had the light around them, a frame each: too many of the
    /// frame's reach into one another (`render::kMostAirAsked`).
    std::uint64_t airRoomsLeftOut = 0;
    /// The rooms lit by the places of a light volume, a frame each.
    std::uint64_t roomsLitByPlace = 0;
    /// Frames whose models' passes were multisampled.
    std::uint64_t framesMultisampled = 0;
    /// Post processes run, summed over the frames, and those left out: by
    /// the scene's stage, or over a composed picture no recorder drew
    /// (`final_output`).
    std::uint64_t postProcessesRun = 0;
    std::uint64_t postProcessesLeftOut = 0;
    /// Particle emitters and their particles drawn, summed over the frames.
    std::uint64_t emittersDrawn = 0;
    std::uint64_t particlesDrawn = 0;
    /// Particles past what its views may upload of them in a frame.
    std::uint64_t particlesLeftOut = 0;
    /// Trails and beams drawn, summed over the frames.
    std::uint64_t ribbonsDrawn = 0;
    /// Models drawn by their material's own program in every pass that runs
    /// a material's code, summed over the frames, and those drawn by the
    /// engine's own in any until its pipelines are made, or for good where
    /// they were refused.
    std::uint64_t programModelsDrawn = 0;
    std::uint64_t programModelsWaiting = 0;
    /// Frames that lacked nothing.
    std::uint64_t framesWhole = 0;
    /// Frames, since the first of those, that drew a model as if its
    /// material had no program of its own, since that was not compiled yet; and
    /// the material of the last such model.
    std::uint64_t framesStoodIn = 0;
    std::uint64_t stoodInFor = 0;
    /// Material programs refused, and why the first was: linked with another
    /// scene's shaders, or its shader or a pipeline of it, as the device said.
    std::uint64_t programsRefused = 0;
    std::string programRefusal;
    /// Material programs whose pipelines are held now.
    std::uint64_t programsHeld = 0;
};

/// A material's own program that is not drawn: the material by its identity,
/// nought for one without, and why, as the device said.
struct RefusedProgram {
    std::uint64_t material = 0;
    std::string reason;
    /// What it was linked with, where that is another scene's shaders than
    /// this renderer's: the device was not asked then.
    std::optional<base::Bits128> scene = std::nullopt;
};

/// The digest of the scene's shaders this renderer is built of, which a
/// material's program was linked with too, or is not drawn.
[[nodiscard]] base::Bits128 programScene() noexcept;

/// The bytes of one draw's placement as the scene pipeline reads it: the
/// model's rows, the color, the model's rows the frame before, its material's place among the frame's, and the wind
/// at its origin, now and the frame before, or that it brings none.
inline constexpr std::uint32_t kInstanceBytes = 132;

/// A frame's light as its scene target held it before the tonemapper:
/// linear Rec. 709 in candela per square meter, red, green, and
/// blue for each pixel, rows top first. Divided by the exposure the frame
/// names: a metering camera's is off by what its metering moved. With it how
/// many meters ahead of the eye each pixel's surface lies that one does not see
/// through: infinitely far where there is none, and past glass what lies behind.
struct LightCapture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> light;
    std::vector<float> ahead;
};

class TextureView;

class SceneRenderer final : public render::FrameRecorder {
public:
    /// Makes the scene's pipelines on `device`, which must be ready and must
    /// outlive this. They are made as Maul RHI answers: frames made before
    /// then draw no scene.
    [[nodiscard]] static result::Result<std::unique_ptr<SceneRenderer>> create(render::Device& device,
                                                                               RendererLimits limits = {});
    /// Drawing with `sharing`'s shaders, samplers, and pipelines, and holding
    /// its meshes and textures with it, on its device: a second view's renderer
    /// makes none of its own, so the device compiles and holds each once. Both
    /// name a mesh and a texture alike.
    [[nodiscard]] static result::Result<std::unique_ptr<SceneRenderer>>
    create(render::Device& device, const SceneRenderer& sharing, RendererLimits limits = {});

    ~SceneRenderer() override;

    /// Makes room on the device for all of `meshes` together, and for textures of
    /// so many bytes, for every view that shares this one's: said before the first
    /// picture, one that comes into view later finds its place there. What finds
    /// none has room made for it as it comes
    /// (`RendererStatistics::meshBlocksLate`).
    void expect(std::span<const mesh::Extent> meshes, std::uint64_t textureBytes = 0);
    /// The meshes all of which reached the device since this was last asked: it
    /// keeps none of them in memory, and asks again for one it let go of.
    [[nodiscard]] std::vector<std::uint64_t> takeSent();
    /// Plans what grows and stands in `frame`, if it is what the next one draws,
    /// while the device may still be handed the one before: nothing here uses it.
    /// Left out, the frame does it as it is made.
    void planEarly(const render_scene::SceneFrame& frame);
    /// What the next frame draws: `frame`'s draws, the meshes they name
    /// and the textures their materials sample uploaded if they must be;
    /// nothing for none; and `views`' pictures, which recorders before it
    /// draw, sampled by the materials naming their render textures.
    /// All are held until the frame is made.
    void prepare(const render_scene::SceneFrame* frame,
                 MeshSource meshes,
                 TextureSource textures = {},
                 std::span<TextureView* const> views = {});
    void plan(render::UploadBudget& uploads, std::uint32_t height) override;
    [[nodiscard]] result::Status declare(render::Frame& frame) override;
    [[nodiscard]] result::Status record(render::Frame& frame) override;
    void ended(bool submitted) noexcept override;

    /// Whether the last frame drew the whole of what it was given, and what
    /// it asked for is given the same now: no mesh or texture was still
    /// uploading, no pipeline still being made, and none it went without has
    /// come since, nor another texture under one's name. A picture that only
    /// looks finished is not.
    [[nodiscard]] bool settled() const;
    /// What its last frame lacked: meshes and textures not given, pipelines
    /// being made, and the picture itself. Nothing once one was drawn whole, but
    /// that a sky did not turn into the next yet.
    [[nodiscard]] render::Lacking lacking() const;

    [[nodiscard]] const RendererStatistics& statistics() const noexcept;
    /// The scene's textures refused since this was last asked for a format
    /// the device does not sample, each once (`DeviceTextures::refused`).
    [[nodiscard]] std::vector<render::RefusedTexture> refusedTextures();
    /// The materials' programs the device refused since this was last asked,
    /// each once, whichever of the scene's views wanted them.
    [[nodiscard]] std::vector<RefusedProgram> refusedPrograms();
    /// The first frame's that drew more meshes than there was room for; none
    /// again after it is taken.
    [[nodiscard]] std::optional<MeshesPast> meshesPast() noexcept;
    /// Why the device could not be asked which mirrors its view sees, the first
    /// time it could not; none again after it is taken. Those mirrors are drawn.
    [[nodiscard]] std::optional<result::Error> mirrorsUnasked() noexcept;

    /// What the scene draws over the composed picture (`final_output` post
    /// processes): a recorder of its own, to be recorded after every
    /// other that draws the picture (the canvas), drawing only what the
    /// scene's frame in the same frame asks. Without it, those are left
    /// out and counted.
    [[nodiscard]] render::FrameRecorder& composed() noexcept;
    /// What is loaded ahead for all views that share with this one
    /// (`RendererLimits::uploadBytesAhead`), as long as the first of them is
    /// there: a recorder of its own, to be recorded once a frame after every
    /// other (`render::Frames::joinLast`), so it takes only what they left.
    [[nodiscard]] render::FrameRecorder& ahead() noexcept;

    /// Reads back the light of the next frame submitted with a scene, one
    /// the device reads back at once (`render::kReadbackBytes`), for a
    /// tool.
    void capture() noexcept;
    /// The light captured, once the device finished its frame; given once.
    /// Never waits. An error, once too, for a light that will not come.
    [[nodiscard]] result::Result<std::optional<LightCapture>> captured();

    /// The effects this run's frames wanted so far, and the samples its
    /// multisampled passes take: what the next run's renderer is handed to
    /// `prewarm`. What a prewarm asked for counts only once a frame wants
    /// it, so an effect a game stopped using drops out.
    [[nodiscard]] PipelineStates pipelineStates() const noexcept;
    /// Asks for the pipelines of the effects `states` names now, as the
    /// game loads, so the frame that first wants each finds it made or
    /// being made (`effectsPrewarmed`). The multisampled passes are left to
    /// the first frame that multisamples, at the count it chooses.
    [[nodiscard]] result::Status prewarm(const PipelineStates& states);

    struct State;

private:
    [[nodiscard]] static result::Result<std::unique_ptr<SceneRenderer>>
    made(render::Device& device, RendererLimits limits, const SceneRenderer* sharing);
    explicit SceneRenderer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// Where a view's picture is composed into the frame's: its top
/// left, in pixels; the size it covers there, nought for its own (a view
/// drawn at a render scale is scaled to its region's); and the
/// color, 8-bit sRGB, the frame's picture is cleared to around it (a
/// constrained aspect's bars).
struct Placement {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::array<std::uint8_t, 3> bars{};
};

/// Where a view drawn apart covers an image of the frame's target:
/// the image's place among the target's, and where its picture lies over
/// it (left, top, width, height in the image's pixels, past its edges as
/// far as it reaches).
struct Covering {
    std::size_t image = 0;
    std::array<float, 4> viewport{};
};

/// A view drawn apart on the device: its picture, a
/// texture kept from frame to frame, `width` by `height`, 8-bit sRGB, that
/// a scene renderer of its own draws its view's frame into as it would a
/// frame's picture, display-referred, its post processes over it. A render
/// texture's is then lent to the player's view, whose materials name it by
/// `id`; a frame in which no view names it keeps what it last drew; until
/// one is drawn, none is lent, and the materials sample white. A local
/// player's in split-screen is copied into its region of the frame's
/// picture instead.
class TextureView final : public render::FrameRecorder {
public:
    /// On `device`, which must be ready and must outlive this, its renderer
    /// drawing with `sharing`'s pipelines, meshes and textures (the player's
    /// view's).
    [[nodiscard]] static result::Result<std::unique_ptr<TextureView>> create(render::Device& device,
                                                                             const SceneRenderer& sharing,
                                                                             std::uint64_t id,
                                                                             std::uint32_t width,
                                                                             std::uint32_t height,
                                                                             RendererLimits limits = {});

    ~TextureView() override;

    /// What the next frame draws into it: `frame`, with the meshes and
    /// textures it names and `lent`'s pictures (other views', never its
    /// own); nothing for none. Placed, its picture is then copied into the
    /// frame's there, as far as the frame reaches, the frame's picture
    /// cleared first if nothing drew into it before. Covering, its picture
    /// covers one of the target's images instead (a headset's eye).
    void prepare(const render_scene::SceneFrame* frame,
                 MeshSource meshes,
                 TextureSource textures = {},
                 std::span<TextureView* const> lent = {},
                 std::optional<Placement> placed = std::nullopt,
                 std::optional<Covering> covering = std::nullopt);
    /// Whether its last frame drew the whole of what it was given
    /// (`SceneRenderer::settled`).
    [[nodiscard]] bool settled() const;
    /// What it lacked (`SceneRenderer::lacking`).
    [[nodiscard]] render::Lacking lacking() const;
    /// As the scene's (`SceneRenderer::meshesPast`, `mirrorsUnasked`,
    /// `refusedTextures`).
    [[nodiscard]] std::optional<MeshesPast> meshesPast() noexcept;
    [[nodiscard]] std::optional<result::Error> mirrorsUnasked() noexcept;
    [[nodiscard]] std::vector<render::RefusedTexture> refusedTextures();
    /// Its picture made `width` by `height` from the next frame, nothing
    /// drawn in it yet, when it is not that already.
    [[nodiscard]] result::Status resize(std::uint32_t width, std::uint32_t height);
    /// Whether the frame it was given before this one went undrawn: no
    /// submitted frame drew it.
    [[nodiscard]] bool missed() const noexcept;
    /// The frame prepared draws what the view shows already, so it is not
    /// missed when the frame is not drawn.
    void stands() noexcept;

    void plan(render::UploadBudget& uploads, std::uint32_t height) override;
    [[nodiscard]] result::Status declare(render::Frame& frame) override;
    [[nodiscard]] result::Status record(render::Frame& frame) override;
    void ended(bool submitted) noexcept override;

    /// Its render texture's identity.
    [[nodiscard]] std::uint64_t id() const noexcept;
    [[nodiscard]] std::uint32_t width() const noexcept;
    [[nodiscard]] std::uint32_t height() const noexcept;
    /// Its picture in the open frame, named as `render::requestKey` names
    /// ids, once a submitted frame drew into it; none before.
    [[nodiscard]] std::optional<std::uint64_t> picture() const noexcept;
    /// What its renderer drew, over every frame.
    [[nodiscard]] const RendererStatistics& statistics() const noexcept;

    struct State;

private:
    explicit TextureView(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::render_scene_gpu
