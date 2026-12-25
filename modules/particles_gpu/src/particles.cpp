#include "rawframe/particles_gpu/particles.h"

#include "generated/billows_container.h"
#include "generated/particle_container.h"
#include "rawframe/particles_gpu/errors.h"
#include "rawframe/render/pipelines.h"
#include "rawframe/render/timing.h"
#include "rawframe/render/uploads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <maul-rhi/shader.h>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::particles_gpu {

namespace {

/// Maul RHI's refusal, named.
std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kParticlesGpuDomain, code(ParticlesGpuError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

mrhiBinding bufferAt(std::uint32_t slot, mrhiResourceId resource, std::uint64_t bytes) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = resource,
                       .offset = 0,
                       .size = bytes,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = {}};
}

mrhiBinding depthAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    return mrhiBinding{
        .slot = slot,
        .resource = resource,
        .offset = 0,
        .size = 0,
        .viewKind = mrhi_texture2d,
        .viewFormat = mrhi_formatNone,
        .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = mrhi_aspectDepthOnly},
        .sampler = {}};
}

mrhiBinding textureAt(std::uint32_t slot) noexcept {
    return mrhiBinding{
        .slot = slot,
        .resource = {},
        .offset = 0,
        .size = 0,
        .viewKind = mrhi_texture2d,
        .viewFormat = mrhi_formatNone,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}},
        .sampler = {}};
}

mrhiBinding samplerAt(std::uint32_t slot) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = {},
                       .offset = 0,
                       .size = 0,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = {}};
}

/// The stride between emitters', ribbons', or materials' blocks: no device
/// asks uniform offsets aligned past 256 bytes (Vulkan's and WebGPU's
/// bound).
constexpr std::uint64_t kBlockStride = 256;

/// An emitter as the shader reads it (std140): the acceleration its
/// particles have, and their drag; and the seconds of a particle's past its
/// streak shows, the fewest seconds one lives, and its flipbook's columns
/// and rows; one where light falls on it, and the share of its life after
/// which the air eats more of it, and its body's channel, and nought for a
/// haze, or one and the share of its light that a surface lets through; and
/// what the air eats: at birth, by how much more at death, cubes of the
/// billows' noise a meter (nought where it eats none), and how thick a
/// whole puff is (nought for a picture, which hides as its opacity says); and
/// where the eye is in those cubes, and how far the smaller billows have gone
/// on; and its body as the sun sees it (`Particles::State::placeBodies`).
struct EmitterBlock {
    std::array<float, 4> acceleration{};
    std::array<float, 4> shown{};
    std::array<float, 4> lit{};
    std::array<float, 4> wear{};
    std::array<float, 4> billows{};
    std::array<float, 4> sunken{};
};
static_assert(sizeof(EmitterBlock) == 96, "the particles' shader reads an emitter as 96 bytes");

/// A ribbon's point as the ribbons' shader reads it (std430): where
/// it is relative to the eye and its width; its color; and its texture's
/// coordinate along the ribbon.
constexpr std::uint64_t kPointBytes = 48;

EmitterBlock blockOf(const particles::EmitterDraw& emitter) noexcept {
    const particles::WearDraw kWear = emitter.wear.value_or(particles::WearDraw{});
    // Light falls on no streak, nor does the air eat one: it is a picture.
    const bool kSmoke = emitter.streak <= 0 && ((emitter.lit && !emitter.surface) || emitter.wear.has_value());
    return EmitterBlock{
        .acceleration = {emitter.acceleration[0], emitter.acceleration[1], emitter.acceleration[2], emitter.drag},
        .shown = {emitter.streak,
                  emitter.lifetime,
                  static_cast<float>(emitter.columns),
                  static_cast<float>(emitter.rows)},
        .lit = {emitter.lit ? 1.0F : 0.0F,
                kWear.wear.after,
                static_cast<float>(emitter.channel),
                emitter.surface ? 1.0F + emitter.subsurfaceWeight : 0.0F},
        .wear = {kWear.wear.from,
                 kWear.wear.to - kWear.wear.from,
                 emitter.wear.has_value() ? 1 / kWear.across : 0.0F,
                 kSmoke ? emitter.thickness : 0.0F},
        .billows = {kWear.eye[0], kWear.eye[1], kWear.eye[2], kWear.gone}};
}

/// A resource or sampler of the open frame from the key the host names it
/// by.
mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

mrhiSamplerId samplerOf(std::uint64_t key) noexcept {
    return mrhiSamplerId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                         .generation = static_cast<std::uint32_t>(key)};
}

/// A pipeline asked of the device: the request's key until it is answered,
/// and whether it was asked for and made.
struct Asked {
    std::uint64_t request = 0;
    bool asked = false;
    bool made = false;
};

/// An emitter the open frame draws: its first particle and how many, its
/// material's place, and the corners each particle takes: a quad's, or a
/// streak's.
struct Drawn {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t material = 0;
    std::uint32_t corners = 6;
    /// Whether it is lit by how thick all that are so together are, and which
    /// of them it is.
    bool hazy = false;
    std::uint32_t channel = 0;
};

static_assert(particles::kBodyChannels == 4, "a body's thickness is one of a texel's four channels");

/// The picture of how thick the lit bodies are, its cells across and down
/// whatever the view's: the light asks for it softer than this.
constexpr std::array<std::uint32_t, 2> kThicknessSides = {240, 135};

/// The picture of the lit bodies as the sun sees them: 128 texels a side for
/// each of four, two by two, as the shader has it.
constexpr std::uint32_t kSunSide = 2 * 128;

/// Its passes: where each body begins and ends, and how thick it is from its
/// end nearest the sun on.
constexpr std::size_t kSunPasses = 2;

/// A streak's corners: eight quads, as the shaders cut it.
constexpr std::uint32_t kStreakCorners = 8 * 6;

/// The cells of the billows' noise a side, and those its shader fills at once.
constexpr std::uint32_t kBillowsSide = 64;
constexpr std::uint32_t kBillowsGroup = 4;

/// The drawing's shader and pipelines on one device, for one picture's
/// format: made once and shared by every view drawing into a picture of it,
/// so the device compiles them once.
struct Programs {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    Target target = Target::Light;
    /// The shader, and the particles' and the ribbons' pipelines by blend.
    mrhiShaderId shader{};
    bool made = false;
    std::array<mrhiGraphicsPipelineId, kBlends> particles{};
    std::array<mrhiGraphicsPipelineId, kBlends> ribbons{};
    std::array<Asked, kBlends> particlesAsked{};
    std::array<Asked, kBlends> ribbonsAsked{};
    /// The noise smoke wears away by, and what fills it, once: made for the
    /// first frame that draws any that wears. A frame that draws none binds
    /// `noBillows`, one cell nothing reads.
    mrhiShaderId billowsShader{};
    mrhiComputePipelineId billowsPipeline{};
    Asked billowsAsked{};
    mrhiTextureId billows{};
    mrhiTextureId noBillows{};
    mrhiSamplerId billowsSampler{};
    mrhiGraphicsPipelineId thickness{};
    Asked thicknessAsked{};
    /// What draws the lit bodies as the sun sees them.
    std::array<mrhiGraphicsPipelineId, kSunPasses> sun{};
    std::array<Asked, kSunPasses> sunAsked{};
    bool billowsFilled = false;

    Programs() = default;
    Programs(const Programs&) = delete;
    Programs& operator=(const Programs&) = delete;

    ~Programs() {
        if (native == nullptr) {
            return;
        }
        // Maul RHI retires what a frame still uses once the frame is done.
        for (const auto& kPipelines : {particles, ribbons}) {
            for (const mrhiGraphicsPipelineId kPipeline : kPipelines) {
                static_cast<void>(mrhiDestroyGraphicsPipeline(native, kPipeline));
            }
        }
        static_cast<void>(mrhiDestroyGraphicsPipeline(native, thickness));
        for (const mrhiGraphicsPipelineId kEach : sun) {
            static_cast<void>(mrhiDestroyGraphicsPipeline(native, kEach));
        }
        static_cast<void>(mrhiDestroyComputePipeline(native, billowsPipeline));
        static_cast<void>(mrhiDestroyShader(native, billowsShader));
        static_cast<void>(mrhiDestroySampler(native, billowsSampler));
        static_cast<void>(mrhiDestroyTexture(native, billows));
        static_cast<void>(mrhiDestroyTexture(native, noBillows));
        static_cast<void>(mrhiDestroyShader(native, shader));
    }

    /// The picture's format.
    [[nodiscard]] mrhiFormat format() const noexcept {
        return target == Target::Light ? mrhi_formatRgba16Float : mrhi_formatRgba8UnormSrgb;
    }

    result::Status makeShader() {
        mrhiShaderDef def = mrhiDefaultShaderDef();
        const std::span<const std::uint8_t> kContainer{kParticleContainer};
        def.bytes = kContainer.data();
        def.byteCount = kContainer.size();
        if (const mrhiResult kMade = mrhiCreateShader(native, &def, &shader); kMade != mrhi_success) {
            return failed("the particles' shader could not be made", kMade);
        }
        mrhiSamplerDef samplerDef = mrhiDefaultSamplerDef();
        samplerDef.magFilter = mrhi_filterLinear;
        samplerDef.minFilter = mrhi_filterLinear;
        samplerDef.addressU = mrhi_addressRepeat;
        samplerDef.addressV = mrhi_addressRepeat;
        samplerDef.addressW = mrhi_addressRepeat;
        if (const mrhiResult kMade = mrhiCreateSampler(native, &samplerDef, &billowsSampler); kMade != mrhi_success) {
            return failed("the billows' sampler could not be made", kMade);
        }
        RAWFRAME_TRY(makeNoise(1, mrhi_textureSampled, noBillows));
        made = true;
        return {};
    }

    /// A noise's texture, `side` cells a side.
    result::Status makeNoise(std::uint32_t side, mrhiTextureUsage usage, mrhiTextureId& noise) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.kind = mrhi_texture3d;
        def.format = mrhi_formatRgba8Unorm;
        def.width = side;
        def.height = side;
        def.depthOrLayers = side;
        def.usage = usage;
        if (const mrhiResult kMade = mrhiCreateTexture(native, &def, &noise); kMade != mrhi_success) {
            return failed("the billows could not be made", kMade);
        }
        return {};
    }

    result::Status makeBillows() {
        mrhiShaderDef shaderDef = mrhiDefaultShaderDef();
        const std::span<const std::uint8_t> kContainer{kBillowsContainer};
        shaderDef.bytes = kContainer.data();
        shaderDef.byteCount = kContainer.size();
        if (const mrhiResult kMade = mrhiCreateShader(native, &shaderDef, &billowsShader); kMade != mrhi_success) {
            return failed("the billows' shader could not be made", kMade);
        }
        mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
        constexpr std::string_view kEntry = "billows";
        def.shader = billowsShader;
        def.entry = kEntry.data();
        def.entryLength = kEntry.size();
        mrhiRequestId request{};
        if (const mrhiResult kMade = render::createPipeline(*device, def, billowsPipeline, request);
            kMade != mrhi_success) {
            return failed("the billows' pipeline could not be asked for", kMade);
        }
        RAWFRAME_TRY(makeNoise(kBillowsSide, mrhi_textureSampled | mrhi_textureStorage, billows));
        billowsAsked = Asked{.request = render::requestKey(request.index1, request.generation), .asked = true};
        return {};
    }

    /// Whether what wears can be drawn, asked for the first time one is.
    result::Result<bool> wears() {
        if (!billowsAsked.asked) {
            RAWFRAME_TRY(makeBillows());
        }
        return answered(billowsAsked);
    }

    /// The particles' or the ribbons' pipeline for `blend` asked for:
    /// premultiplied, over what is behind, its coverage hiding it; added to
    /// it; or multiplying it; the last two leaving its alpha as it was.
    result::Status askDrawing(Blend blend, bool ribbon) {
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        const std::string_view kLabel = target == Target::Light
                                            ? (ribbon ? "rawframe.scene.ribbons" : "rawframe.scene.particles")
                                            : (ribbon ? "rawframe.canvas.ribbons" : "rawframe.canvas.particles");
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.shader = shader;
        constexpr std::string_view kParticles = "vs";
        constexpr std::string_view kRibbons = "ribbon";
        constexpr std::string_view kFragments = "fs";
        def.vertexEntry = ribbon ? kRibbons.data() : kParticles.data();
        def.vertexEntryLength = ribbon ? kRibbons.size() : kParticles.size();
        def.fragmentEntry = kFragments.data();
        def.fragmentEntryLength = kFragments.size();
        def.cullMode = mrhi_cullNone;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = format();
        def.colorTargets[0].blend = true;
        switch (blend) {
        case Blend::Over:
            def.colorTargets[0].color = {
                .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
            def.colorTargets[0].alpha = {
                .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
            break;
        case Blend::Add:
            def.colorTargets[0].color = {
                .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
            def.colorTargets[0].alpha = {
                .srcFactor = mrhi_blendZero, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
            break;
        case Blend::Multiply:
            def.colorTargets[0].color = {
                .srcFactor = mrhi_blendDst, .dstFactor = mrhi_blendZero, .operation = mrhi_blendAdd};
            def.colorTargets[0].alpha = {
                .srcFactor = mrhi_blendZero, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
            break;
        }
        const auto kAt = static_cast<std::size_t>(blend);
        Asked& asked = ribbon ? ribbonsAsked.at(kAt) : particlesAsked.at(kAt);
        mrhiRequestId request{};
        if (const mrhiResult kMade =
                render::createPipeline(*device, def, ribbon ? ribbons.at(kAt) : particles.at(kAt), request);
            kMade != mrhi_success) {
            return failed("a particles' pipeline could not be asked for", kMade);
        }
        asked = Asked{.request = render::requestKey(request.index1, request.generation), .asked = true};
        return {};
    }

    /// A pipeline that draws the lit particles into a picture their light
    /// reads, their texels put together by `blend`.
    result::Status askInto(std::string_view label,
                           std::string_view vertex,
                           std::string_view fragment,
                           mrhiBlendOperation blend,
                           mrhiGraphicsPipelineId& into,
                           Asked& asked) {
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        def.label = label.data();
        def.labelLength = label.size();
        def.shader = shader;
        def.vertexEntry = vertex.data();
        def.vertexEntryLength = vertex.size();
        def.fragmentEntry = fragment.data();
        def.fragmentEntryLength = fragment.size();
        def.cullMode = mrhi_cullNone;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = mrhi_formatRgba16Float;
        def.colorTargets[0].blend = true;
        def.colorTargets[0].color = {.srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOne, .operation = blend};
        def.colorTargets[0].alpha = def.colorTargets[0].color;
        mrhiRequestId request{};
        if (const mrhiResult kMade = render::createPipeline(*device, def, into, request); kMade != mrhi_success) {
            return failed("a pipeline of the particles' light could not be asked for", kMade);
        }
        asked = Asked{.request = render::requestKey(request.index1, request.generation), .asked = true};
        return {};
    }

    /// Those that add up how thick the lit particles are along the eye's way,
    /// and draw them as the sun sees them.
    result::Status askLight() {
        RAWFRAME_TRY(
            askInto("rawframe.particles.thickness", "thickVs", "thick", mrhi_blendAdd, thickness, thicknessAsked));
        RAWFRAME_TRY(askInto("rawframe.particles.sun.ends", "sunVs", "sunEnds", mrhi_blendMax, sun[0], sunAsked[0]));
        return askInto("rawframe.particles.sun.quarters", "sunVs", "sunQuarters", mrhi_blendAdd, sun[1], sunAsked[1]);
    }

    /// Whether a pipeline asked for is made, looking for its answer.
    result::Result<bool> answered(Asked& asked) {
        if (asked.made || !asked.asked) {
            return asked.made;
        }
        if (const auto kAnswer = device->answer(asked.request)) {
            if (!kAnswer->has_value()) {
                return std::unexpected<result::Error>{kAnswer->error().clone()};
            }
            asked.made = true;
        }
        return asked.made;
    }

    /// Which of the pipelines are made.
    struct Made {
        std::array<bool, kBlends> particles{};
        std::array<bool, kBlends> ribbons{};
        /// All that lit ones need.
        bool light = false;
    };

    /// The pipelines of the blends `wanted`, asked for the first time one is,
    /// and which of all are made. A scene's first particles ask for the
    /// light's too, lit or not, so the first lit ones seldom wait for them.
    result::Result<Made> ready(const std::array<bool, kBlends>& wanted) {
        if (!made) {
            RAWFRAME_TRY(makeShader());
        }
        Made now;
        if (target == Target::Light && !thicknessAsked.asked) {
            RAWFRAME_TRY(askLight());
        }
        RAWFRAME_TRY_ASSIGN(now.light, answered(thicknessAsked));
        for (Asked& asked : sunAsked) {
            RAWFRAME_TRY_ASSIGN(const bool kMade, answered(asked));
            now.light = now.light && kMade;
        }
        for (std::size_t blend = 0; blend < kBlends; ++blend) {
            if (!wanted.at(blend)) {
                continue;
            }
            for (const bool kRibbon : {false, true}) {
                Asked& asked = (kRibbon ? ribbonsAsked : particlesAsked).at(blend);
                if (!asked.asked) {
                    RAWFRAME_TRY(askDrawing(static_cast<Blend>(blend), kRibbon));
                }
                RAWFRAME_TRY_ASSIGN((kRibbon ? now.ribbons : now.particles).at(blend), answered(asked));
            }
        }
        return now;
    }
};

} // namespace

namespace {

/// What of a frame's particles and ribbons is uploaded: how many of each
/// emitter's, whether the ribbons are, and what it takes of the frame's
/// uploads.
struct Fitting {
    std::vector<std::uint32_t> counts;
    bool ribbons = false;
    std::uint64_t bytes = 0;
};

Fitting fittingOf(const particles::Frame& frame, std::uint64_t most) {
    Fitting made{.counts = std::vector<std::uint32_t>(frame.emitters.size())};
    if (!frame.ribbons.empty()) {
        const std::uint64_t kRibbons =
            render::bufferUploadBytes(std::uint64_t{frame.ribbonPoints.size()} * kPointBytes) +
            render::bufferUploadBytes(std::uint64_t{frame.ribbons.size()} * kBlockStride);
        made.ribbons = kRibbons <= most;
        made.bytes = made.ribbons ? kRibbons : 0;
    }
    if (frame.emitters.empty()) {
        return made;
    }
    // Every emitter's block, then the records in what whole writes leave.
    const std::uint64_t kBeside =
        made.bytes + render::bufferUploadBytes(std::uint64_t{frame.emitters.size()} * kBlockStride);
    const std::uint64_t kStep = render::bufferUploadBytes(1);
    const std::uint64_t kLeft = most > kBeside ? (most - kBeside) / kStep * kStep : 0;
    std::uint64_t room = kLeft / sizeof(particles::ParticleRecord);
    std::uint64_t taken = 0;
    // Drawn farthest first: the last is the nearest.
    for (std::size_t at = frame.emitters.size(); at-- > 0;) {
        const particles::EmitterDraw& kEmitter = frame.emitters[at];
        // What the frame does not hold is not drawn.
        if (kEmitter.first > frame.records.size() || kEmitter.count > frame.records.size() - kEmitter.first) {
            continue;
        }
        made.counts[at] = static_cast<std::uint32_t>(std::min<std::uint64_t>(kEmitter.count, room));
        room -= made.counts[at];
        taken += made.counts[at];
    }
    if (taken > 0) {
        made.bytes = kBeside + render::bufferUploadBytes(taken * sizeof(particles::ParticleRecord));
    }
    return made;
}

} // namespace

std::uint64_t uploadBytesOf(const particles::Frame& frame, std::uint64_t most) {
    return fittingOf(frame, most).bytes;
}

struct Particles::State {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    /// Its shader and pipelines, perhaps shared.
    std::shared_ptr<Programs> programs;
    /// The open frame's: whether it draws particles, and ribbons; its
    /// emitters' blocks, at a stride every device's uniform offsets allow;
    /// its particles; its ribbons' points and blocks; its
    /// materials; its view; and what it declared.
    bool emitting = false;
    bool ribboned = false;
    std::vector<std::uint8_t> blocks;
    std::vector<Drawn> drawing;
    std::vector<particles::ParticleRecord> records;
    std::uint64_t leftOut = 0;
    std::vector<std::array<float, 12>> points;
    std::vector<std::uint8_t> ribbonBlocks;
    std::vector<std::uint32_t> ribbonCounts;
    std::vector<std::uint32_t> ribbonMaterials;
    std::vector<Material> materials;
    std::vector<std::uint8_t> materialBlocks;
    ViewBlock view;
    Drawing with;
    mrhiResourceId recordsResource{};
    mrhiResourceId blocksResource{};
    mrhiResourceId pointsResource{};
    mrhiResourceId ribbonsResource{};
    mrhiResourceId materialsResource{};
    mrhiResourceId viewResource{};
    mrhiResourceId depth{};
    mrhiResourceId sunMap{};
    mrhiResourceId exposure{};
    mrhiResourceId billows{};
    mrhiResourceId thickness{};
    std::optional<mrhiPassId> thicknessPass;
    std::array<mrhiResourceId, kSunPasses> sunBodies{};
    std::array<std::optional<mrhiPassId>, kSunPasses> sunPasses{};
    std::optional<mrhiPassId> billowsPass;
    /// Whether the open frame draws what wears; and whether it leaves some
    /// out for what is still being made.
    bool wearing = false;
    bool waits = false;
    Programs::Made pipelines;
    std::optional<mrhiPassId> uploadPass;
    std::optional<mrhiPassId> depthPass;
    std::optional<mrhiPassId> drawPass;

    [[nodiscard]] std::uint64_t recordBytes() const noexcept {
        return records.size() * sizeof(particles::ParticleRecord);
    }

    /// Where a material's place puts it among the open frame's.
    [[nodiscard]] std::uint32_t placeOf(std::uint32_t material) const noexcept {
        return material < materials.size() ? material : 0;
    }

    void declareEmitters(const particles::Frame& frame, const Fitting& fits) {
        for (std::size_t at = 0; at < frame.emitters.size(); ++at) {
            particles::EmitterDraw emitter = frame.emitters[at];
            const std::uint32_t kCount = fits.counts[at];
            // Each waits for what it is drawn with alone: its blend's
            // pipeline, its noise if it wears, its light's if it is lit.
            if (!pipelines.particles.at(static_cast<std::size_t>(materials[placeOf(emitter.material)].blend)) ||
                (emitter.wear.has_value() && !wearing) || (emitter.lit && !emitter.surface && !pipelines.light)) {
                waits = true;
                continue;
            }
            leftOut += emitter.count - kCount;
            if (kCount == 0) {
                continue;
            }
            // Its last are its nearest.
            const auto kFrom = frame.records.begin() + (emitter.first + (emitter.count - kCount));
            emitter.first = static_cast<std::uint32_t>(records.size());
            emitter.count = kCount;
            records.insert(records.end(), kFrom, kFrom + kCount);
            const std::size_t kAt = blocks.size();
            blocks.resize(kAt + kBlockStride);
            const EmitterBlock kBlock = blockOf(emitter);
            std::memcpy(blocks.data() + kAt, &kBlock, sizeof(kBlock));
            drawing.push_back(Drawn{.first = emitter.first,
                                    .count = kCount,
                                    .material = placeOf(emitter.material),
                                    .corners = emitter.streak > 0 ? kStreakCorners : 6,
                                    // A streak is lit by nothing, and a surface
                                    // adds to no haze.
                                    .hazy = emitter.lit && !emitter.surface && emitter.streak <= 0,
                                    .channel = emitter.channel});
        }
        emitting = !drawing.empty();
    }

    void declareRibbons(const particles::Frame& frame, const Fitting& fits) {
        if (!fits.ribbons) {
            return;
        }
        points.reserve(frame.ribbonPoints.size());
        for (const particles::RibbonPoint& kPoint : frame.ribbonPoints) {
            points.push_back({kPoint.place[0],
                              kPoint.place[1],
                              kPoint.place[2],
                              kPoint.width,
                              kPoint.color[0],
                              kPoint.color[1],
                              kPoint.color[2],
                              kPoint.color[3],
                              kPoint.along,
                              0,
                              0,
                              0});
        }
        for (const particles::Ribbon& kRibbon : frame.ribbons) {
            if (!pipelines.ribbons.at(static_cast<std::size_t>(materials[placeOf(kRibbon.material)].blend))) {
                waits = true;
                continue;
            }
            const std::size_t kAt = ribbonBlocks.size();
            ribbonBlocks.resize(kAt + kBlockStride);
            const std::array<std::uint32_t, 4> kRange = {kRibbon.first, kRibbon.count, 0, 0};
            std::memcpy(ribbonBlocks.data() + kAt, kRange.data(), sizeof(kRange));
            ribbonCounts.push_back(kRibbon.count);
            ribbonMaterials.push_back(placeOf(kRibbon.material));
        }
        ribboned = !ribbonCounts.empty();
    }

    /// A buffer of `bytes` the open frame makes, written by the upload pass.
    result::Status declareBuffer(std::uint64_t bytes, mrhiResourceId& made, std::vector<mrhiAccess>& writes) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = bytes;
        if (const mrhiResult kDeclared = mrhiDeclareBuffer(native, &def, &made); kDeclared != mrhi_success) {
            return failed("the particles' buffers could not be declared", kDeclared);
        }
        writes.push_back(wholeOf(made, mrhi_accessCopyDestination));
        return {};
    }

    result::Status addPass(const mrhiPassDef& def, std::optional<mrhiPassId>& made) {
        mrhiPassId added{};
        if (const mrhiResult kAdded = mrhiAddPass(native, &def, &added); kAdded != mrhi_success) {
            return failed("a particles' pass could not be added", kAdded);
        }
        made = added;
        return {};
    }

    /// The noise smoke wears away by, joined to the open frame, and filled in
    /// it where one that wears is the first to be drawn.
    result::Status declareBillows() {
        if (const mrhiResult kImported =
                mrhiImportTexture(native, wearing ? programs->billows : programs->noBillows, &billows);
            kImported != mrhi_success) {
            return failed("the billows could not join the frame", kImported);
        }
        if (programs->billowsFilled || !wearing) {
            return {};
        }
        const mrhiAccess kWrites = wholeOf(billows, mrhi_accessStorageWrite);
        mrhiPassDef def = mrhiDefaultPassDef();
        def.accesses = &kWrites;
        def.accessCount = 1;
        return addPass(def, billowsPass);
    }

    result::Status recordBillows() {
        mrhiBinding made = textureAt(0);
        made.resource = billows;
        made.viewKind = mrhi_texture3d;
        made.range.mipCount = 1;
        constexpr std::uint32_t kGroups = kBillowsSide / kBillowsGroup;
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, *billowsPass)) != mrhi_success ||
            (outcome = mrhiPass_SetComputePipeline(native, *billowsPass, programs->billowsPipeline)) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native, *billowsPass, 0, &made, 1)) != mrhi_success ||
            (outcome = mrhiPass_Dispatch(native, *billowsPass, kGroups, kGroups, kGroups)) != mrhi_success ||
            (outcome = mrhiPass_End(native, *billowsPass)) != mrhi_success) {
            return failed("the billows could not be filled", outcome);
        }
        programs->billowsFilled = true;
        return {};
    }

    result::Status declare(const particles::Frame& frame,
                           std::span<const Material> given,
                           const ViewBlock& seen,
                           const Drawing& drawingWith) {
        emitting = false;
        ribboned = false;
        drawing.clear();
        records.clear();
        leftOut = 0;
        waits = false;
        blocks.clear();
        points.clear();
        ribbonBlocks.clear();
        ribbonCounts.clear();
        ribbonMaterials.clear();
        thicknessPass.reset();
        sunPasses = {};
        billowsPass.reset();
        uploadPass.reset();
        depthPass.reset();
        drawPass.reset();
        if (frame.emitters.empty() && frame.ribbons.empty()) {
            return {};
        }
        // The materials as the draws find them by place: none is a plain
        // one.
        materials.assign(given.begin(), given.end());
        if (materials.empty()) {
            materials.emplace_back();
        }
        // The pipelines of the blends the frame draws with.
        std::array<bool, kBlends> wanted{};
        for (const particles::EmitterDraw& kEmitter : frame.emitters) {
            wanted.at(static_cast<std::size_t>(materials[placeOf(kEmitter.material)].blend)) = true;
        }
        for (const particles::Ribbon& kRibbon : frame.ribbons) {
            wanted.at(static_cast<std::size_t>(materials[placeOf(kRibbon.material)].blend)) = true;
        }
        RAWFRAME_TRY_ASSIGN(pipelines, programs->ready(wanted));
        wearing = std::ranges::any_of(frame.emitters, [](const particles::EmitterDraw& each) {
            return each.wear.has_value();
        });
        if (wearing) {
            RAWFRAME_TRY_ASSIGN(wearing, programs->wears());
        }
        const Fitting kFits = fittingOf(frame, drawingWith.uploadBytes);
        declareEmitters(frame, kFits);
        declareRibbons(frame, kFits);
        if (!emitting && !ribboned) {
            return {};
        }
        view = seen;
        with = drawingWith;
        placeBodies();
        materialBlocks.assign(materials.size() * kBlockStride, 0);
        for (std::size_t at = 0; at < materials.size(); ++at) {
            std::memcpy(materialBlocks.data() + (at * kBlockStride), &materials[at].block, sizeof(MaterialBlock));
        }
        RAWFRAME_TRY(declareBillows());
        // The upload pass writes what the others read.
        std::vector<mrhiAccess> writes;
        RAWFRAME_TRY(declareBuffer(materialBlocks.size(), materialsResource, writes));
        RAWFRAME_TRY(declareBuffer(sizeof(ViewBlock), viewResource, writes));
        if (emitting) {
            RAWFRAME_TRY(declareBuffer(blocks.size(), blocksResource, writes));
            RAWFRAME_TRY(declareBuffer(recordBytes(), recordsResource, writes));
        }
        if (ribboned) {
            RAWFRAME_TRY(declareBuffer(points.size() * kPointBytes, pointsResource, writes));
            RAWFRAME_TRY(declareBuffer(ribbonBlocks.size(), ribbonsResource, writes));
        }
        // An exposure of one, and a depth of nought, where the host has
        // none.
        if (!with.exposure.has_value()) {
            RAWFRAME_TRY(declareBuffer(16, exposure, writes));
        } else {
            exposure = resourceOf(*with.exposure);
        }
        if (!with.depth.has_value()) {
            mrhiTextureDef def = mrhiDefaultTextureDef();
            def.format = mrhi_formatDepth32Float;
            def.width = 1;
            def.height = 1;
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &def, &depth); kDeclared != mrhi_success) {
                return failed("the particles' depth could not be declared", kDeclared);
            }
        } else {
            depth = resourceOf(*with.depth);
        }
        sunMap = with.sunMap.has_value() ? resourceOf(*with.sunMap) : depth;
        mrhiPassDef uploadDef = mrhiDefaultPassDef();
        uploadDef.passClass = mrhi_passTransfer;
        uploadDef.accesses = writes.data();
        uploadDef.accessCount = static_cast<std::uint32_t>(writes.size());
        RAWFRAME_TRY(addPass(uploadDef, uploadPass));
        if (!with.depth.has_value()) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.depthTarget.resource = depth;
            def.depthTarget.depthLoad = mrhi_loadClear;
            def.depthTarget.depthStore = mrhi_storeKeep;
            def.depthTarget.clearDepth = 0;
            RAWFRAME_TRY(addPass(def, depthPass));
        }
        // The drawing, over the host's picture.
        std::vector<mrhiAccess> reads = {wholeOf(viewResource, mrhi_accessUniform),
                                         wholeOf(materialsResource, mrhi_accessUniform),
                                         wholeOf(exposure, mrhi_accessStorageRead),
                                         wholeOf(billows, mrhi_accessSampled)};
        mrhiAccess behind = wholeOf(depth, mrhi_accessSampled);
        behind.range.aspect = mrhi_aspectDepthOnly;
        reads.push_back(behind);
        if (with.sunMap.has_value()) {
            behind.resource = sunMap;
            reads.push_back(behind);
        }
        if (emitting) {
            reads.push_back(wholeOf(blocksResource, mrhi_accessUniform));
            reads.push_back(wholeOf(recordsResource, mrhi_accessStorageRead));
        }
        if (ribboned) {
            reads.push_back(wholeOf(pointsResource, mrhi_accessStorageRead));
            reads.push_back(wholeOf(ribbonsResource, mrhi_accessUniform));
        }
        // Each texture a drawn material samples, once.
        std::set<std::uint64_t> textures;
        for (const std::uint32_t kMaterial : ribbonMaterials) {
            textures.insert(materials[kMaterial].color.texture);
            textures.insert(materials[kMaterial].emission.texture);
            textures.insert(materials[kMaterial].normal.texture);
        }
        for (const Drawn& kDrawn : drawing) {
            textures.insert(materials[kDrawn.material].color.texture);
            textures.insert(materials[kDrawn.material].emission.texture);
            textures.insert(materials[kDrawn.material].normal.texture);
        }
        for (const std::uint64_t kTexture : textures) {
            if (kTexture != 0) {
                reads.push_back(wholeOf(resourceOf(kTexture), mrhi_accessSampled));
            }
        }
        RAWFRAME_TRY(declareLight(reads));
        mrhiPassDef drawDef = mrhiDefaultPassDef();
        drawDef.colorTargets[0].resource = resourceOf(with.picture);
        drawDef.colorTargets[0].load = mrhi_loadKeep;
        drawDef.colorTargets[0].store = mrhi_storeKeep;
        drawDef.colorTargetCount = 1;
        drawDef.accesses = reads.data();
        drawDef.accessCount = static_cast<std::uint32_t>(reads.size());
        // Kept even where nothing in the frame reads the picture after: it
        // may be shown or read back outside the frame's passes.
        drawDef.neverCull = true;
        if (with.timed != nullptr) {
            render::timePass(*with.timed, drawDef, "particles");
        }
        return addPass(drawDef, drawPass);
    }

    /// Where each lit body lies as the sun sees it, told to its emitters: its
    /// middle across the way to the sun, over it and along it, and its width.
    void placeBodies() {
        const std::array<float, 4>& kSun = view.light.toSun;
        const double kLong = std::hypot(kSun[0], kSun[1], kSun[2]);
        if (kLong < 0.5) {
            return;
        }
        const auto kCross = [](const std::array<double, 3>& a, const std::array<double, 3>& b) {
            return std::array<double, 3>{
                (a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
        };
        // As sunAcross() in the shader.
        const std::array<double, 3> kTo = {kSun[0], kSun[1], kSun[2]};
        std::array<double, 3> beside =
            kCross(kTo, std::abs(kTo[1]) < 0.9 ? std::array<double, 3>{0, 1, 0} : std::array<double, 3>{1, 0, 0});
        const double kSide = std::hypot(beside[0], beside[1], beside[2]);
        for (double& each : beside) {
            each /= kSide;
        }
        const std::array<std::array<double, 3>, 3> kAxes = {beside, kCross(beside, kTo), kTo};
        constexpr double kFar = std::numeric_limits<double>::max();
        std::array<std::array<std::array<double, 2>, 3>, particles::kBodyChannels> reach{};
        for (auto& each : reach) {
            each.fill({kFar, -kFar});
        }
        for (const Drawn& kDrawn : drawing) {
            for (std::uint32_t at = 0; kDrawn.hazy && at < kDrawn.count; ++at) {
                const particles::ParticleRecord& kRecord = records[kDrawn.first + at];
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const std::array<double, 3>& kAxis = kAxes.at(axis);
                    const double kAt =
                        (kAxis[0] * kRecord.place[0]) + (kAxis[1] * kRecord.place[1]) + (kAxis[2] * kRecord.place[2]);
                    std::array<double, 2>& ends = reach.at(kDrawn.channel).at(axis);
                    ends = {std::min(ends[0], kAt - (kRecord.size / 2)), std::max(ends[1], kAt + (kRecord.size / 2))};
                }
            }
        }
        for (std::size_t at = 0; at < drawing.size(); ++at) {
            if (!drawing[at].hazy) {
                continue;
            }
            const auto& [kBeside, kOver, kAlong] = reach.at(drawing[at].channel);
            // Two texels to spare on every side.
            const double kWide = std::max({kBeside[1] - kBeside[0], kOver[1] - kOver[0], 0.01}) * 128 / 124;
            const std::array<float, 4> kSunken = {static_cast<float>((kBeside[0] + kBeside[1]) / 2),
                                                  static_cast<float>((kOver[0] + kOver[1]) / 2),
                                                  static_cast<float>((kAlong[0] + kAlong[1]) / 2),
                                                  static_cast<float>(kWide)};
            std::memcpy(
                blocks.data() + (at * kBlockStride) + offsetof(EmitterBlock, sunken), &kSunken, sizeof(kSunken));
        }
    }

    /// A picture the lit particles' light reads, one cell of nought where none
    /// is lit, and the pass that draws it, which may read `reads`.
    result::Status declareInto(std::array<std::uint32_t, 2> sides,
                               float clear,
                               std::string_view label,
                               const std::vector<mrhiAccess>& reads,
                               mrhiResourceId& picture,
                               std::optional<mrhiPassId>& drawn) {
        const bool kHazy = std::ranges::any_of(drawing, &Drawn::hazy);
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = mrhi_formatRgba16Float;
        def.width = kHazy ? sides[0] : 1;
        def.height = kHazy ? sides[1] : 1;
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &def, &picture); kDeclared != mrhi_success) {
            return failed("a picture of the particles' light could not be declared", kDeclared);
        }
        mrhiPassDef pass = mrhiDefaultPassDef();
        pass.colorTargets[0].resource = picture;
        pass.colorTargets[0].load = mrhi_loadClear;
        pass.colorTargets[0].store = mrhi_storeKeep;
        pass.colorTargets[0].clear = {clear, clear, clear, clear};
        pass.colorTargetCount = 1;
        if (kHazy) {
            pass.accesses = reads.data();
            pass.accessCount = static_cast<std::uint32_t>(reads.size());
            if (with.timed != nullptr) {
                render::timePass(*with.timed, pass, label);
            }
        }
        return addPass(pass, drawn);
    }

    /// How thick the lit particles are together along the eye's way, and how
    /// deep toward the sun; read by what draws them.
    result::Status declareLight(std::vector<mrhiAccess>& reads) {
        // Farther below its body's middle than any particle reaches.
        constexpr float kNowhere = -60000;
        mrhiResourceId& ends = sunBodies[0];
        mrhiResourceId& quarters = sunBodies[1];
        RAWFRAME_TRY(declareInto(kThicknessSides, 0, "particle-thickness", reads, thickness, thicknessPass));
        RAWFRAME_TRY(declareInto({kSunSide, kSunSide}, kNowhere, "particle-sun-ends", reads, ends, sunPasses[0]));
        reads.push_back(wholeOf(ends, mrhi_accessSampled));
        RAWFRAME_TRY(declareInto({kSunSide, kSunSide}, 0, "particle-sun-quarters", reads, quarters, sunPasses[1]));
        reads.push_back(wholeOf(quarters, mrhi_accessSampled));
        reads.push_back(wholeOf(thickness, mrhi_accessSampled));
        return {};
    }

    /// Draws every lit particle into one of those pictures; `ends` is the one
    /// it may read, where it has one.
    result::Status recordInto(mrhiPassId pass, mrhiGraphicsPipelineId pipeline, std::optional<mrhiResourceId> ends) {
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, pass); kOutcome != mrhi_success) {
            return failed("the particles' light could not begin", kOutcome);
        }
        std::array<mrhiBinding, 18> table = tableOf();
        table[1].resource = blocksResource;
        table[2] = bufferAt(2, recordsResource, recordBytes());
        bool begun = false;
        for (std::size_t at = 0; at < drawing.size(); ++at) {
            const Drawn& kDrawn = drawing[at];
            if (!kDrawn.hazy) {
                continue;
            }
            if (!begun) {
                if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(native, pass, pipeline);
                    kOutcome != mrhi_success) {
                    return failed("the particles' light has no pipeline", kOutcome);
                }
                begun = true;
            }
            table[1].offset = at * kBlockStride;
            bindMaterial(table, materials[kDrawn.material], kDrawn.material);
            // It cannot read what it writes: any texture stands there.
            table[15].resource = table[6].resource;
            table[16].resource = ends.value_or(table[6].resource);
            table[17].resource = table[6].resource;
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetBindings(native, pass, 0, table.data(), table.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native, pass, kDrawn.corners, kDrawn.count, 0, kDrawn.first)) !=
                    mrhi_success) {
                return failed("the particles' light could not be drawn", outcome);
            }
        }
        if (const mrhiResult kOutcome = mrhiPass_End(native, pass); kOutcome != mrhi_success) {
            return failed("the particles' light could not end", kOutcome);
        }
        return {};
    }

    result::Status recordUpload() {
        constexpr std::array<float, 4> kExposure = {0, 1, 0, 0};
        const mrhiPassId kPass = *uploadPass;
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' upload could not begin", kOutcome);
        }
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_WriteBuffer(native, kPass, viewResource, 0, &view, sizeof(view))) != mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, kPass, materialsResource, 0, materialBlocks.data(), materialBlocks.size())) != mrhi_success ||
            (!with.exposure.has_value() &&
             (outcome = mrhiPass_WriteBuffer(native, kPass, exposure, 0, kExposure.data(), sizeof(kExposure))) !=
                 mrhi_success) ||
            (emitting &&
             ((outcome = mrhiPass_WriteBuffer(native, kPass, blocksResource, 0, blocks.data(), blocks.size())) !=
                  mrhi_success ||
              (outcome = mrhiPass_WriteBuffer(native, kPass, recordsResource, 0, records.data(), recordBytes())) !=
                  mrhi_success)) ||
            (ribboned &&
             ((outcome = mrhiPass_WriteBuffer(
                   native, kPass, pointsResource, 0, points.data(), points.size() * kPointBytes)) != mrhi_success ||
              (outcome = mrhiPass_WriteBuffer(
                   native, kPass, ribbonsResource, 0, ribbonBlocks.data(), ribbonBlocks.size())) != mrhi_success))) {
            return failed("the particles could not be written", outcome);
        }
        if (const mrhiResult kOutcome = mrhiPass_End(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' upload could not end", kOutcome);
        }
        return {};
    }

    /// What every draw binds, its emitter or ribbon and its material aside.
    [[nodiscard]] std::array<mrhiBinding, 18> tableOf() const noexcept {
        std::array<mrhiBinding, 18> table = {bufferAt(0, viewResource, sizeof(ViewBlock)),
                                             bufferAt(1, {}, sizeof(EmitterBlock)),
                                             bufferAt(2, {}, 0),
                                             bufferAt(3, exposure, 16),
                                             bufferAt(4, materialsResource, sizeof(MaterialBlock)),
                                             depthAt(5, depth),
                                             textureAt(6),
                                             samplerAt(7),
                                             textureAt(8),
                                             samplerAt(9),
                                             depthAt(10, sunMap),
                                             textureAt(11),
                                             samplerAt(12),
                                             textureAt(13),
                                             samplerAt(14),
                                             textureAt(15),
                                             textureAt(16),
                                             textureAt(17)};
        table[13].resource = billows;
        table[13].viewKind = mrhi_texture3d;
        table[14].sampler = programs->billowsSampler;
        return table;
    }

    /// A draw's material bound: its block, and its textures.
    static void bindMaterial(std::array<mrhiBinding, 18>& table, const Material& material, std::uint32_t place) {
        table[4].offset = place * kBlockStride;
        table[6].resource = resourceOf(material.color.texture);
        table[7].sampler = samplerOf(material.color.sampler);
        table[8].resource = resourceOf(material.emission.texture);
        table[9].sampler = samplerOf(material.emission.sampler);
        table[11].resource = resourceOf(material.normal.texture);
        table[12].sampler = samplerOf(material.normal.sampler);
    }

    result::Status recordDraws() {
        const mrhiPassId kPass = *drawPass;
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' drawing could not begin", kOutcome);
        }
        if (with.region.has_value()) {
            const auto& [kX, kY, kWidth, kHeight] = *with.region;
            const mrhiViewport kViewport{.x = static_cast<float>(kX),
                                         .y = static_cast<float>(kY),
                                         .width = static_cast<float>(kWidth),
                                         .height = static_cast<float>(kHeight),
                                         .minDepth = 0,
                                         .maxDepth = 1};
            const mrhiScissorRect kScissor{.x = kX, .y = kY, .width = kWidth, .height = kHeight};
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetViewport(native, kPass, &kViewport)) != mrhi_success ||
                (outcome = mrhiPass_SetScissor(native, kPass, &kScissor)) != mrhi_success) {
                return failed("the particles' region could not be set", outcome);
            }
        }
        std::array<mrhiBinding, 18> table = tableOf();
        table[15].resource = thickness;
        table[16].resource = sunBodies[0];
        table[17].resource = sunBodies[1];
        if (ribboned) {
            table[1].resource = ribbonsResource;
            table[2] = bufferAt(2, pointsResource, points.size() * kPointBytes);
            std::optional<Blend> blending;
            // Each ribbon, two triangles between each point and the next.
            for (std::size_t at = 0; at < ribbonCounts.size(); ++at) {
                const Material& kMaterial = materials[ribbonMaterials[at]];
                if (blending != kMaterial.blend) {
                    blending = kMaterial.blend;
                    if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(
                            native, kPass, programs->ribbons.at(static_cast<std::size_t>(*blending)));
                        kOutcome != mrhi_success) {
                        return failed("the ribbons could not begin", kOutcome);
                    }
                }
                table[1].offset = at * kBlockStride;
                bindMaterial(table, kMaterial, ribbonMaterials[at]);
                if (mrhiResult outcome = mrhi_success;
                    (outcome = mrhiPass_SetBindings(native, kPass, 0, table.data(), table.size())) != mrhi_success ||
                    (outcome = mrhiPass_Draw(native, kPass, (ribbonCounts[at] - 1) * 6, 1, 0, 0)) != mrhi_success) {
                    return failed("a ribbon could not be drawn", outcome);
                }
            }
        }
        if (emitting) {
            table[1].resource = blocksResource;
            table[2] = bufferAt(2, recordsResource, recordBytes());
            std::optional<Blend> blending;
            // Each emitter's particles, an instance each.
            for (std::size_t at = 0; at < drawing.size(); ++at) {
                const Drawn& kDrawn = drawing[at];
                const Material& kMaterial = materials[kDrawn.material];
                if (blending != kMaterial.blend) {
                    blending = kMaterial.blend;
                    if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(
                            native, kPass, programs->particles.at(static_cast<std::size_t>(*blending)));
                        kOutcome != mrhi_success) {
                        return failed("the particles could not begin", kOutcome);
                    }
                }
                table[1].offset = at * kBlockStride;
                bindMaterial(table, kMaterial, kDrawn.material);
                if (mrhiResult outcome = mrhi_success;
                    (outcome = mrhiPass_SetBindings(native, kPass, 0, table.data(), table.size())) != mrhi_success ||
                    (outcome = mrhiPass_Draw(native, kPass, kDrawn.corners, kDrawn.count, 0, kDrawn.first)) !=
                        mrhi_success) {
                    return failed("an emitter's particles could not be drawn", outcome);
                }
            }
        }
        if (const mrhiResult kOutcome = mrhiPass_End(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' drawing could not end", kOutcome);
        }
        return {};
    }

    result::Status record() {
        if (!drawPass.has_value()) {
            return {};
        }
        if (billowsPass.has_value()) {
            RAWFRAME_TRY(recordBillows());
        }
        RAWFRAME_TRY(recordUpload());
        if (mrhiResult outcome = mrhi_success;
            depthPass.has_value() && ((outcome = mrhiPass_Begin(native, *depthPass)) != mrhi_success ||
                                      (outcome = mrhiPass_End(native, *depthPass)) != mrhi_success)) {
            return failed("the particles' depth could not be cleared", outcome);
        }
        RAWFRAME_TRY(recordInto(*thicknessPass, programs->thickness, std::nullopt));
        RAWFRAME_TRY(recordInto(*sunPasses[0], programs->sun[0], std::nullopt));
        RAWFRAME_TRY(recordInto(*sunPasses[1], programs->sun[1], sunBodies[0]));
        return recordDraws();
    }
};

Particles::Particles(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Particles::~Particles() = default;

result::Result<std::unique_ptr<Particles>> Particles::create(render::Device& device, Target target) {
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    state->programs = std::make_shared<Programs>();
    state->programs->device = &device;
    state->programs->native = device.native();
    state->programs->target = target;
    return std::unique_ptr<Particles>{new Particles{std::move(state)}};
}

result::Result<std::unique_ptr<Particles>> Particles::create(render::Device& device, const Particles& sharing) {
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    state->programs = sharing.state_->programs;
    return std::unique_ptr<Particles>{new Particles{std::move(state)}};
}

result::Status Particles::declare(const particles::Frame& frame,
                                  std::span<const Material> materials,
                                  const ViewBlock& view,
                                  const Drawing& with) {
    return state_->declare(frame, materials, view, with);
}

result::Status Particles::record() {
    return state_->record();
}

bool Particles::enabled() const noexcept {
    return state_->drawPass.has_value();
}

bool Particles::waits() const noexcept {
    return state_->waits;
}

std::size_t Particles::emittersDrawn() const noexcept {
    return state_->emitting ? state_->drawing.size() : 0;
}

std::uint64_t Particles::particlesDrawn() const noexcept {
    if (!state_->emitting) {
        return 0;
    }
    std::uint64_t drawn = 0;
    for (const Drawn& kDrawn : state_->drawing) {
        drawn += kDrawn.count;
    }
    return drawn;
}

std::uint64_t Particles::particlesLeftOut() const noexcept {
    return state_->leftOut;
}

std::size_t Particles::ribbonsDrawn() const noexcept {
    return state_->ribboned ? state_->ribbonCounts.size() : 0;
}

std::uint64_t besideBytesOf(const particles::Frame& frame, std::size_t materials) noexcept {
    if (frame.emitters.empty() && frame.ribbons.empty()) {
        return 0;
    }
    return render::bufferUploadBytes(sizeof(ViewBlock)) + render::bufferUploadBytes(4 * sizeof(float)) +
           render::bufferUploadBytes(std::uint64_t{std::max<std::size_t>(materials, 1)} * kBlockStride);
}

} // namespace rawframe::particles_gpu
