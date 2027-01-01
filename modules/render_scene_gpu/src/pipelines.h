#pragma once

#include "rawframe/material/material.h"
#include "rawframe/render/builds.h"
#include "rawframe/render/device.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/result/result.h"
#include "runs.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <maul-rhi/shader.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace rawframe::render_scene_gpu {

/// The shadow maps' depth: the sun's cascades' and the punctual
/// lights' atlas.
constexpr mrhiFormat kShadowFormat = mrhi_formatDepth32Float;

constexpr mrhiFormat kSceneFormat = mrhi_formatRgba16Float;
/// Where each texel's point moved since the frame before.
constexpr mrhiFormat kMotionFormat = mrhi_formatRg16Float;
constexpr mrhiFormat kDepthFormat = mrhi_formatDepth32Float;
/// How bright a place is in stops, and how many the local exposure lifts it
/// by, as a line over that.
constexpr mrhiFormat kStopsFormat = mrhi_formatR16Float;
constexpr mrhiFormat kLiftFormat = mrhi_formatRg16Float;
/// Each point's normal and roughness, the prepass's auxiliary target when
/// a screen-space effect asks for it.
constexpr mrhiFormat kSurfaceFormat = mrhi_formatRgba16Float;
/// The normal each point's material bends, folded onto an octahedron.
constexpr mrhiFormat kBentFormat = mrhi_formatRg16Float;
/// What of the light from all around reaches each point.
constexpr mrhiFormat kAmbientFormat = mrhi_formatR8Unorm;
/// What each point reflects of the picture before, and how much.
constexpr mrhiFormat kReflectionFormat = mrhi_formatRgba16Float;
/// The reflection probes' atlas, as the pictures it holds are.
constexpr mrhiFormat kProbeFormat = mrhi_formatRgba16Float;
/// What of the sun is left on the side seen, and past what stands close by.
constexpr mrhiFormat kContactFormat = mrhi_formatRg8Unorm;
/// The land's heights, and how high its shadow reaches with how far off
/// what casts it is, in meters.
constexpr mrhiFormat kLandHeightFormat = mrhi_formatR32Float;
constexpr mrhiFormat kLandFormat = mrhi_formatRg32Float;
/// The frame's picture, as `render` declares it.
constexpr mrhiFormat kPictureFormat = mrhi_formatRgba8UnormSrgb;

/// What a frame spends on asking for programs it sees for the first time: half
/// of one at 60 a second, so that what a player sees goes on moving.
inline constexpr std::chrono::milliseconds kLongestAsking{8};
/// The same while a loading covers the picture: its bar goes on moving, and the
/// compilers do not wait for the next frame of a slow card.
inline constexpr std::chrono::milliseconds kLongestAskingCovered{50};

/// A pipeline asked of the device, graphics or compute, and whether it is
/// made.
struct Asked {
    mrhiGraphicsPipelineId pipeline{};
    mrhiComputePipelineId compute{};
    std::uint64_t request = 0;
    bool ready = false;
};

/// The models' passes' pipelines multisampled: the prepass's, whole
/// and masked, with and without the surfaces; the lit, masked, and
/// translucent models', plain and under decals; the sky's; and the resolve
/// of the prepass's depth to one sample.
struct Multisampled {
    Asked depth;
    Asked cutout;
    Asked surfaces;
    Asked cutSurfaces;
    /// Those with the bent normals beside them, for a mirror, which alone
    /// reflects in a multisampled view (`Effect::MultisampledMirror`).
    Asked bentSurfaces;
    Asked cutBentSurfaces;
    Asked lit;
    Asked maskedLit;
    Asked glass;
    Asked litDecaled;
    Asked maskedLitDecaled;
    Asked glassDecaled;
    Asked sky;
    Asked resolveDepth;
};

/// The models' pipelines a material's program draws with, by what they
/// draw: lit, the opaque, the masked, and the translucent;
/// in the prepass, the masked cut, and each point's surface, whole and
/// masked, alone and with the normal its material bends beside it; the
/// masked casters into the shadow maps;
/// and, for a material that moves its vertices, the opaque models'
/// depth and the solid casters, which run no other material's code.
enum class Shade : std::uint8_t {
    Lit,
    Masked,
    Glass,
    Cut,
    Surfaces,
    CutSurfaces,
    CutCasting,
    Depth,
    Casting,
    BentSurfaces,
    CutBentSurfaces,
    Water
};

/// The shades a view's passes draw a model in: the lit one, and the one of
/// the prepass before it, with its surfaces (`surfaced`) and the normals its
/// material bends (`bends`) or its depth alone; none for glass.
struct Passes {
    Shade lit = Shade::Lit;
    std::optional<Shade> before;
};

[[nodiscard]] constexpr Passes passesOf(Kind kind, bool surfaced, bool bends) noexcept {
    if (kind == Kind::Glass) {
        return {.lit = Shade::Glass};
    }
    if (kind == Kind::Cut) {
        return {.lit = Shade::Masked,
                .before = bends      ? Shade::CutBentSurfaces
                          : surfaced ? Shade::CutSurfaces
                                     : Shade::Cut};
    }
    return {.lit = kind == Kind::Water ? Shade::Water : Shade::Lit,
            .before = bends      ? Shade::BentSurfaces
                      : surfaced ? Shade::Surfaces
                                 : Shade::Depth};
}

/// The shade its shadow is cast in.
[[nodiscard]] constexpr Shade castOf(Kind kind) noexcept {
    return kind == Kind::Whole ? Shade::Casting : Shade::CutCasting;
}

/// A material's own program's pipelines: the engine's own
/// models' but for the shader, by what they draw; lit, plain and under
/// decals; each single- and multisampled; each asked for when a frame first
/// wants it (`variantOf`); refused where its shader or a pipeline could not
/// be made, its models then drawn by the engine's own.
inline constexpr std::size_t kVariants = 30;

struct ProgramShading {
    std::shared_ptr<const material::ProgramMaterial> program;
    mrhiShaderId shader{};
    /// The shadow's shader, which its masked casters are cut by.
    mrhiShaderId shadowShader{};
    /// Each side's `kVariants`, the fronts' first.
    std::array<Asked, kVariants * kSides> variants{};
    std::array<bool, kVariants * kSides> asked{};
    /// The shades its models are drawn in, a bit each, by their side.
    std::array<std::uint32_t, kSides> shades{};
    bool refused = false;
    /// What refused it, as the device said, and whether that was told.
    std::string refusal;
    bool told = false;
    /// When the last frame that named it wants it, and the earliest that any did,
    /// by which it is compiled: several views may name it.
    render::Turn turn = render::Turn::Now;
    std::optional<render::Turn> earliest;
    /// Whether it casts a shadow in that frame.
    bool casts = false;
    /// The material that named it first, nought for one without a name.
    std::uint64_t material = 0;
};

/// Where a program's pipeline for `shade` lies among its variants: the lit
/// twelve, then the prepass's six, which no decal changes, then the masked
/// casters', which no view multisamples; then a moving material's depth,
/// single and multisampled, and its solid casters'; then the surfaces with
/// the bent normals, whole and masked, single and multisampled; then the lit
/// ones of a material whose thickness reaches behind it, as the lit twelve.
[[nodiscard]] constexpr std::size_t variantOf(Shade shade, bool decaled, bool multisampled) noexcept {
    const auto kShade = static_cast<std::size_t>(shade);
    if (shade == Shade::Water) {
        return 26U + (decaled ? 1U : 0U) + (multisampled ? 2U : 0U);
    }
    if (shade == Shade::CutCasting) {
        return 18;
    }
    if (shade == Shade::Depth) {
        return multisampled ? 20 : 19;
    }
    if (shade == Shade::Casting) {
        return 21;
    }
    if (shade == Shade::BentSurfaces || shade == Shade::CutBentSurfaces) {
        return 22U + (shade == Shade::CutBentSurfaces ? 1U : 0U) + (multisampled ? 2U : 0U);
    }
    if (kShade >= 3) {
        return 12U + (kShade - 3U) + (multisampled ? 3U : 0U);
    }
    return kShade + (decaled ? 3U : 0U) + (multisampled ? 6U : 0U);
}

/// The optional effects whose pipelines are asked for only when a view
/// first wants them: the prepass's surfaces target, which the
/// ambient occlusion reads, and each effect; the reflections' with a prepass
/// of their own, which leaves the bent normals too.
enum class Effect : std::uint8_t {
    Surfaces,
    Occlusion,
    Reflections,
    MotionBlur,
    DepthOfField,
    Bloom,
    Fxaa,
    ContactShadows,
    Decals,
    Probes,
    Multisampled,
    PostProcess,
    Skinning,
    Overlay,
    Skies,
    Places,
    MultisampledMirror,
    LocalExposure,
    Land,
    LampShades,
    MirrorSight,
    KeptShadows,
    ClearSky,
    Mist
};
inline constexpr std::size_t kEffects = 24;

/// The scene's shaders, samplers, and pipelines: what every
/// frame draws with asked of the device at once, each effect's when a view
/// first wants it, made as the device answers, and destroyed with
/// it.
struct Pipelines {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    mrhiShaderId sceneShader{};
    mrhiShaderId tonemapShader{};
    mrhiShaderId colorsShader{};
    mrhiShaderId shadowShader{};
    mrhiShaderId temporalShader{};
    mrhiShaderId skyShader{};
    mrhiShaderId meterShader{};
    mrhiShaderId skinShader{};
    mrhiShaderId fxaaShader{};
    mrhiShaderId occlusionShader{};
    mrhiShaderId bloomShader{};
    mrhiShaderId glareShader{};
    mrhiShaderId gatherShader{};
    mrhiShaderId localShader{};
    mrhiShaderId reflectShader{};
    mrhiShaderId motionShader{};
    mrhiShaderId focusShader{};
    mrhiShaderId contactShader{};
    mrhiShaderId mistShader{};
    mrhiShaderId shadesShader{};
    mrhiShaderId decalShader{};
    mrhiShaderId probeShader{};
    mrhiShaderId placesShader{};
    mrhiShaderId sightShader{};
    mrhiShaderId skiesShader{};
    mrhiShaderId clearShader{};
    mrhiShaderId landShader{};
    mrhiShaderId keptShader{};
    mrhiShaderId resolveShader{};
    mrhiShaderId reexposeShader{};
    mrhiShaderId postShader{};
    mrhiShaderId overlayShader{};
    mrhiShaderId overlaidShader{};
    /// Compares a shadow map's depths, blending four (hardware 2x2 PCF).
    mrhiSamplerId shadowSampler{};
    /// Blends four texels, clamped at the edges: the picture before's
    /// and FXAA's taps.
    mrhiSamplerId filteredSampler{};
    /// A material's texture's, by its declared filter and address:
    /// at `samplerOf`.
    std::array<mrhiSamplerId, 4> materialSamplers{};
    /// The shadow maps' casters, the depth prepass, the lit models, the sky
    /// behind them, the metering's two steps, the temporal pass, the
    /// picture, and FXAA over it.
    Asked casting;
    /// The masked casters, cut where their opacity falls below their
    /// cutoff.
    Asked cutCasting;
    Asked depth;
    /// The masked models' depth, cut where their opacity falls below their
    /// cutoff.
    Asked cutout;
    /// The prepass leaving each point's surface too, for the ambient
    /// occlusion, whole and masked.
    Asked surfaces;
    Asked cutSurfaces;
    /// Those with the bent normals beside them, for the reflections.
    Asked bentSurfaces;
    Asked cutBentSurfaces;
    /// The ambient occlusion, and its blur.
    Asked occlude;
    Asked blurOcclusion;
    /// The screen-space reflections.
    Asked march;
    /// The motion blur's tiles, their neighbors, and its gathering.
    Asked motionTiles;
    Asked motionNeighbors;
    Asked motionGather;
    /// The depth of field's halving, its bokeh, and its blend.
    Asked focusPrefilter;
    Asked focusBokeh;
    Asked focusCombine;
    /// The contact shadows.
    Asked contactShade;
    /// The shade in the air, gathered along the view.
    Asked mist;
    /// The lamps' soft shades: found, smoothed over like neighbors, joined with
    /// those before, and how far each place went kept for the next.
    Asked shadesFind;
    Asked shadesEven;
    Asked shadesJoin;
    Asked shadesKeep;
    /// A decal's texture or its normal texture drawn into the atlas, and the
    /// lit, masked, and translucent models under the frame's decals.
    Asked decalFill;
    Asked decalNormalFill;
    Asked litDecaled;
    Asked maskedLitDecaled;
    Asked glassDecaled;
    /// A reflection probe's picture drawn into the atlas.
    Asked probeFill;
    /// The sky between two pictures drawn into a cube.
    Asked skyBlend;
    Asked skyClear;
    /// The land's heights laid into one map, the first look toward the sun,
    /// and each doubling of the way.
    Asked landSeed;
    Asked landBegin;
    Asked landReach;
    /// A lamp's shadow square emptied, and begun with what was kept of it.
    Asked keptEmpty;
    Asked keptRestore;
    Asked lit;
    /// The masked models lit only where their depth is the prepass's.
    Asked maskedLit;
    /// The translucent models, blended over what is behind them.
    Asked glass;
    Asked sky;
    Asked histogram;
    Asked adapt;
    /// A cut's picture scaled by the exposure it was metered to.
    Asked reexpose;
    /// Posed models' vertices skinned.
    Asked skin;
    /// What the places of light volumes make of the sky.
    Asked places;
    /// Which mirrors the view sees.
    Asked mirrorLook;
    Asked temporal;
    Asked tonemap;
    /// What it reads: a camera's table and tonemapper worked out into a volume.
    Asked colors;
    Asked fxaa;
    /// The post processes: in scene-linear light, in the picture's
    /// display-referred light, and the picture graded only, the light the
    /// post processes before the tonemapper take.
    Asked postLinear;
    Asked postDisplay;
    Asked grade;
    /// The bloom's first halving, its others, and its doublings, added to
    /// the level above.
    Asked bloomFirst;
    Asked bloomDown;
    Asked mirrorDown;
    Asked bloomUp;
    /// The glare of a sun outside the picture, added to the finest level.
    Asked bloomGlare;
    /// The local exposure's pyramid laid out and built up again, and the
    /// stops told along the light's edges.
    Asked localFirst;
    Asked localDown;
    Asked localLast;
    Asked localUp;
    Asked localEdges;
    /// The overlay's pieces into its target, and its target over the
    /// picture; and the samples a pixel of its target takes, set before
    /// they are first asked for.
    Asked overlay;
    Asked overlaid;
    std::uint32_t overlaySamples = 1;
    /// The multisampled models' passes, and the samples a pixel they
    /// take: set once, before they are first asked for; nought until then.
    Multisampled multisampled;
    std::uint32_t samples = 0;
    /// Every material's own program a frame has named, by its program,
    /// held so no other takes its place while its pipelines live.
    std::map<const material::ProgramMaterial*, ProgramShading> programs;
    /// The engine's own models' pipelines for mirrored and double-sided models,
    /// asked for once a frame draws one no program does; every other of the
    /// engine's own culls backs.
    ProgramShading sided;
    /// The frame `wantPrograms` was last given draws nothing yet.
    bool drawsNothing = false;

    Pipelines() = default;
    Pipelines(const Pipelines&) = delete;
    Pipelines& operator=(const Pipelines&) = delete;
    ~Pipelines();

    /// Every sampler made, and every shader and pipeline every frame draws
    /// with asked for.
    result::Status make();

    /// Whether every pipeline every frame draws with is made; an error if
    /// one could not be.
    result::Result<bool> ready();

    /// Whether `effect`'s pipelines are made: asked for the first time a
    /// frame wants it, so the frames until the device answers go without
    /// it; an error if one could not be made, the same for whoever asks
    /// again, since the device tells it once.
    result::Result<bool> wanted(Effect effect);
    /// Whether `effect`'s pipelines were asked for, by a frame or a
    /// prewarm.
    [[nodiscard]] bool askedFor(Effect effect) const noexcept {
        return asked_.at(static_cast<std::size_t>(effect));
    }
    /// A frame of this run wants `effect`, as `wanted` asks for it; a
    /// prewarm's asking is not a frame's wanting.
    void frameWants(Effect effect) noexcept {
        framesWanted_.at(static_cast<std::size_t>(effect)) = true;
    }
    /// Whether a frame of this run wanted `effect`.
    [[nodiscard]] bool frameWanted(Effect effect) const noexcept {
        return framesWanted_.at(static_cast<std::size_t>(effect));
    }

    /// The pipelines of each of `frame`'s programs asked for, those its models
    /// and plants are drawn with, whether any is in view yet or not: plain and,
    /// where the frame wants them, under decals and multisampled (`sampled`);
    /// those asked before polled. A program refused is refused for good, and is
    /// no frame's failure. Of the programs not seen before one has its shaders
    /// made, and more until `kLongestAsking` has passed (`kLongestAskingCovered`
    /// while a loading covers the picture, `Device::compilesWide`): whether none
    /// that this frame draws is left for the next. What this frame draws is compiled first, then
    /// what a view to come will, then the rest (`render::Builds`); the shadows'
    /// are quick, and never wait for others.
    bool wantPrograms(const render_scene::SceneFrame& frame, bool decaled, bool sampled);
    /// Those of the sides `placed`'s models are seen from asked for, of their
    /// programs `wantPrograms` holds and of the engine's own; polled.
    void wantSides(const Placed& placed, bool decaled, bool sampled);

    /// The pipeline `program` draws `shade` with, made; none before, and
    /// for a program refused. A caster's is one for every side.
    [[nodiscard]] const Asked*
    programPipeline(const material::ProgramMaterial* program, Shade shade, Side side, bool decaled, bool sampled) const;
    /// The engine's own for models seen from another side than their fronts,
    /// made; none before, and for the fronts, which its first ones draw.
    [[nodiscard]] const Asked* sidedPipeline(Shade shade, Side side, bool decaled, bool sampled) const;

    /// Whether pipelines of a program that the frame `wantPrograms` was last given
    /// draws with are asked for and not all made, or its shadows' are of one that
    /// only casts: its models are drawn by the engine's own until they are. A
    /// frame that draws nothing, as before its World is there, cannot tell which
    /// the first picture needs, so there any one's are.
    [[nodiscard]] bool programsWaiting() const;

    /// The programs refused into `statistics`: how many, and why the first
    /// was, if none was told before; and how many are held.
    void tellRefused(RendererStatistics& statistics) const;
    /// The programs refused since this was last asked, each once.
    [[nodiscard]] std::vector<RefusedProgram> refusedPrograms();
    /// Lets go of each program no material holds any longer, its pipelines
    /// all answered: a material's program changed while the game plays
    /// leaves its old one, whose pipelines would otherwise live as
    /// long as the renderer. Maul RHI retires what a frame in flight
    /// still uses once the frame is done.
    void forgetPrograms();

private:
    result::Status askFor(Effect effect);
    /// The pipelines that models of `look` are drawn with told to be wanted:
    /// those of `shading`, `program`'s own, unless it is refused or there is none,
    /// and those the engine's own draw beside it.
    void tellLook(ProgramShading* shading, const material::ProgramMaterial* program, Look look);
    /// The variants of `shading` its shades name asked for; `program` none for
    /// the engine's own.
    void askVariants(ProgramShading& shading, const material::ProgramMaterial* program, bool decaled, bool sampled);
    /// Those asked for and not answered polled; `shading` refused by one that
    /// could not be made.
    void poll(ProgramShading& shading);
    result::Result<bool> answered(std::initializer_list<Asked*> pipelines);
    /// As `wanted`, of what the device has not refused before.
    result::Result<bool> asked(Effect effect);
    result::Status makeShader(std::span<const std::uint8_t> container, mrhiShaderId& shader);
    result::Status ask(const mrhiGraphicsPipelineDef& def, Asked& asked);
    result::Status ask(const mrhiComputePipelineDef& def, Asked& asked);
    /// A pipeline the device refused, named by its label, with Maul RHI's
    /// diagnostic when it recorded one.
    result::Status refused(mrhiResult outcome, const char* label, std::size_t labelLength);

    /// Which effects have been asked for, and the prepass's and the
    /// picture's pipelines, which the surfaces and FXAA are made from.
    std::array<bool, kEffects> asked_{};
    std::array<std::optional<result::Error>, kEffects> refusals_;
    std::array<bool, kEffects> framesWanted_{};
    mrhiGraphicsPipelineDef prepass_{};
    mrhiGraphicsPipelineDef picture_{};
    /// The lit, masked, and translucent models' pipelines, which their
    /// decaled twins are made from; the masked prepass's and the sky's,
    /// which the multisampled ones are made from too.
    std::array<mrhiGraphicsPipelineDef, 3> shading_{};
    mrhiGraphicsPipelineDef cut_{};
    /// The casters' pipelines, which a material's program's are made from.
    mrhiGraphicsPipelineDef casting_{};
    mrhiGraphicsPipelineDef cutCasting_{};
    mrhiGraphicsPipelineDef sky_{};
};

/// Where a material's filter and address put its sampler among
/// `Pipelines::materialSamplers`.
[[nodiscard]] constexpr std::size_t samplerOf(material::Filter filter, material::Address address) noexcept {
    return (static_cast<std::size_t>(filter) * 2) + static_cast<std::size_t>(address);
}

/// Maul RHI's refusal, named.
std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome);

/// A lit pipeline's twin under the decals.
[[nodiscard]] mrhiGraphicsPipelineDef decaledOf(mrhiGraphicsPipelineDef def, std::string_view label);

/// A prepass leaving surfaces, with the bent normals beside them.
[[nodiscard]] mrhiGraphicsPipelineDef bentOf(mrhiGraphicsPipelineDef def, std::string_view label);

/// The prepass also leaving each point's surface, whole and
/// masked, from the prepass's pipeline.
[[nodiscard]] std::array<mrhiGraphicsPipelineDef, 2> surfacing(const mrhiGraphicsPipelineDef& prepass);

} // namespace rawframe::render_scene_gpu
