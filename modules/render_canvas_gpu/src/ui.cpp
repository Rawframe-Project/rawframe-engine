#include "rawframe/render_canvas_gpu/ui.h"

#include "generated/ui_container.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/pipelines.h"
#include "rawframe/render/textures.h"
#include "rawframe/render/timing.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <maul-rhi/shader.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::render_canvas_gpu {

namespace {

std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, render::kRenderDomain, code(render::RenderError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

/// A resource's access, every level of a texture's.
mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

mrhiBinding bufferAt(std::uint32_t slot, mrhiResourceId resource, std::uint64_t size) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = resource,
                       .offset = 0,
                       .size = size,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = {}};
}

/// A box as the shader reads it (ui.vert): nine vectors of four; a clip
/// (ui.frag): three; an image (ui.image.vert): five; a shadow
/// (ui.shadow.vert): five; a gradient (ui.frag): six; a glyph
/// (ui.glyph.vert): four.
constexpr std::size_t kBoxFloats = 36;
constexpr std::size_t kClipFloats = 12;
constexpr std::size_t kImageFloats = 20;
constexpr std::size_t kShadowFloats = 20;
constexpr std::size_t kGradientFloats = 24;
constexpr std::size_t kGlyphFloats = 16;
/// The glyph atlas among the textures held, by an id no image's key is,
/// and the field atlas.
constexpr std::uint64_t kAtlasId = ~std::uint64_t{0};
constexpr std::uint64_t kFieldsId = ~std::uint64_t{1};
/// And the color atlas.
constexpr std::uint64_t kColorsId = ~std::uint64_t{2};
/// What stands in for an image the device refuses.
constexpr std::uint64_t kWhiteId = ~std::uint64_t{3};

/// A texture's binding, its every level.
mrhiBinding textureAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    return mrhiBinding{
        .slot = slot,
        .resource = resource,
        .offset = 0,
        .size = 0,
        .viewKind = mrhi_texture2d,
        .viewFormat = mrhi_formatNone,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}},
        .sampler = {}};
}

mrhiBinding samplerAt(std::uint32_t slot, mrhiSamplerId sampler) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = {},
                       .offset = 0,
                       .size = 0,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = sampler};
}

/// `box`, in the shader's layout and the picture's pixels.
std::array<float, kBoxFloats> blockOf(const ui::Box& box, float scale) noexcept {
    std::array<float, kBoxFloats> block{};
    std::size_t at = 0;
    const auto kPut = [&](const std::array<float, 4>& values, float by) {
        for (const float kValue : values) {
            block[at++] = kValue * by;
        }
    };
    kPut({box.rect.x, box.rect.y, box.rect.width, box.rect.height}, scale);
    kPut(box.radii, scale);
    kPut(box.fill, 1);
    kPut(box.borderWidths, scale);
    for (const std::array<float, 4>& kColor : box.borderColors) {
        kPut(kColor, 1);
    }
    kPut({static_cast<float>(box.clip), static_cast<float>(box.gradient), 0, 0}, 1);
    return block;
}

/// `list`'s gradients in the shader's layout, the first the placeholder
/// for none.
std::vector<float> gradientsOf(const ui::DrawList& list) {
    std::vector<float> gradients(kGradientFloats, 0);
    for (std::size_t at = 1; at < list.gradients.size(); ++at) {
        const ui::Gradient& kGradient = list.gradients[at];
        gradients.push_back(kGradient.kind == ui::GradientLook::Kind::Radial ? 2.0F : 1.0F);
        gradients.push_back(static_cast<float>(kGradient.stops));
        gradients.push_back(kGradient.angle);
        gradients.push_back(0);
        for (const std::array<float, 4>& kColor : kGradient.colors) {
            gradients.insert(gradients.end(), kColor.begin(), kColor.end());
        }
        gradients.insert(gradients.end(), kGradient.positions.begin(), kGradient.positions.end());
    }
    return gradients;
}

/// `image`, in the shader's layout and the picture's pixels, its texture
/// `width` by `height`.
std::array<float, kImageFloats>
imageBlockOf(const ui::Image& image, float scale, std::uint32_t width, std::uint32_t height) noexcept {
    return {image.rect.x * scale,
            image.rect.y * scale,
            image.rect.width * scale,
            image.rect.height * scale,
            image.uv.x,
            image.uv.y,
            image.uv.width,
            image.uv.height,
            image.slice[0],
            image.slice[1],
            image.slice[2],
            image.slice[3],
            image.tint[0],
            image.tint[1],
            image.tint[2],
            image.tint[3],
            static_cast<float>(image.clip),
            static_cast<float>(width),
            static_cast<float>(height),
            scale};
}

/// `shadow`, in the shader's layout and the picture's pixels.
std::array<float, kShadowFloats> shadowBlockOf(const ui::Shadow& shadow, float scale) noexcept {
    return {shadow.rect.x * scale,
            shadow.rect.y * scale,
            shadow.rect.width * scale,
            shadow.rect.height * scale,
            shadow.radii[0] * scale,
            shadow.radii[1] * scale,
            shadow.radii[2] * scale,
            shadow.radii[3] * scale,
            shadow.color[0],
            shadow.color[1],
            shadow.color[2],
            shadow.color[3],
            shadow.x * scale,
            shadow.y * scale,
            shadow.blur * scale,
            shadow.spread * scale,
            shadow.inset ? 1.0F : 0.0F,
            static_cast<float>(shadow.clip),
            0,
            0};
}

/// `list`'s glyphs in the shader's layout and the picture's pixels, each
/// with its run's color and clip; a glyph with no image is an empty quad.
/// A glyph drawn from its field also carries how many of the
/// picture's pixels a field's spread spans as drawn, and the field atlas's
/// side; a color glyph, that it is one.
std::vector<float> glyphsOf(const ui::DrawList& list) {
    std::vector<float> glyphs(list.glyphs.size() * kGlyphFloats, 0);
    const ui::FieldAtlas* kFields = list.fields;
    for (const ui::GlyphRun& kRun : list.glyphRuns) {
        const std::uint32_t kClip = kRun.clip < list.clips.size() ? kRun.clip : 0;
        const bool kField = kRun.field && kFields != nullptr;
        for (std::uint32_t at = kRun.first; at < kRun.first + kRun.count && at < list.glyphs.size(); ++at) {
            const ui::Glyph& kGlyph = list.glyphs[at];
            const float kSpread =
                kField && kGlyph.atlas.width > 0
                    ? static_cast<float>(kFields->spread) * kGlyph.image.width * list.scale / kGlyph.atlas.width
                    : 0.0F;
            const std::array<float, kGlyphFloats> kBlock = {kGlyph.image.x * list.scale,
                                                            kGlyph.image.y * list.scale,
                                                            kGlyph.image.width * list.scale,
                                                            kGlyph.image.height * list.scale,
                                                            kGlyph.atlas.x,
                                                            kGlyph.atlas.y,
                                                            kGlyph.atlas.width,
                                                            kGlyph.atlas.height,
                                                            kRun.color[0],
                                                            kRun.color[1],
                                                            kRun.color[2],
                                                            kRun.color[3],
                                                            static_cast<float>(kClip),
                                                            kSpread,
                                                            kField ? static_cast<float>(kFields->side) : 0.0F,
                                                            kGlyph.color ? 1.0F : 0.0F};
            std::ranges::copy(kBlock, glyphs.begin() + static_cast<std::ptrdiff_t>(at * kGlyphFloats));
        }
    }
    return glyphs;
}

/// `list`'s clips in the shader's layout and the picture's pixels, the
/// first the placeholder for none; a parent that is not before its child
/// is taken as none, so every chain ends.
std::vector<float> clipsOf(const ui::DrawList& list) {
    std::vector<float> clips(kClipFloats, 0);
    for (std::size_t at = 1; at < list.clips.size(); ++at) {
        const ui::Clip& kClip = list.clips[at];
        const float kScale = list.scale;
        const std::uint32_t kParent = kClip.parent < at ? kClip.parent : 0;
        const std::array<float, kClipFloats> kBlock = {kClip.rect.x * kScale,
                                                       kClip.rect.y * kScale,
                                                       kClip.rect.width * kScale,
                                                       kClip.rect.height * kScale,
                                                       kClip.radii[0] * kScale,
                                                       kClip.radii[1] * kScale,
                                                       kClip.radii[2] * kScale,
                                                       kClip.radii[3] * kScale,
                                                       static_cast<float>(kParent),
                                                       kClip.invert ? 1.0F : 0.0F,
                                                       0,
                                                       0};
        clips.insert(clips.end(), kBlock.begin(), kBlock.end());
    }
    return clips;
}

} // namespace

struct UiRenderer::State {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    mrhiShaderId shader{};
    /// Boxes, images, shadows, glyphs, glyphs from fields, and color
    /// glyphs.
    std::array<mrhiGraphicsPipelineId, 6> pipelines{};
    std::array<std::uint64_t, 6> requests{};
    bool ready = false;
    mrhiSamplerId nearest{};
    mrhiSamplerId linear{};
    std::unique_ptr<render::DeviceTextures> held;
    /// What an image whose texture is not held samples: none drawn, but a
    /// binding all the same.
    std::shared_ptr<const texture::Texture> clear;
    std::shared_ptr<const texture::Texture> white;
    UiStatistics statistics;
    const ui::DrawList* list = nullptr;
    ImageSource images;
    DeviceImageSource deviceImages;
    /// What the open frame declared, until it is recorded and ends.
    bool declared = false;
    /// Whether the frame declared draws on the target's panel.
    bool onPanel = false;
    /// The window whose aside it draws in, if any.
    std::optional<std::uint64_t> aimed;
    std::optional<std::array<float, 3>> meanwhile;
    float strength = 1;
    std::vector<float> blocks;
    std::vector<float> clips;
    std::vector<float> imageBlocks;
    std::vector<float> shadowBlocks;
    std::vector<float> gradients;
    std::vector<float> glyphBlocks;
    /// The glyph atlas as the textures held take it, made again when its
    /// revision changes, and whether this frame draws from it.
    std::shared_ptr<const texture::Texture> atlas;
    std::uint64_t atlasRevision = 0;
    bool atlasHeld = false;
    /// The field atlas likewise.
    std::shared_ptr<const texture::Texture> fields;
    std::uint64_t fieldsRevision = 0;
    bool fieldsHeld = false;
    /// The color atlas likewise.
    std::shared_ptr<const texture::Texture> colors;
    std::uint64_t colorsRevision = 0;
    bool colorsHeld = false;
    /// Each image's held texture this frame, none for one not drawn.
    std::vector<std::uint64_t> imageTextures;
    std::array<float, 4> view{};
    mrhiResourceId viewResource{};
    mrhiResourceId boxesResource{};
    mrhiResourceId clipsResource{};
    mrhiResourceId imagesResource{};
    mrhiResourceId shadowsResource{};
    mrhiResourceId gradientsResource{};
    mrhiResourceId glyphsResource{};
    mrhiPassId upload{};
    mrhiPassId drawing{};
    /// A list that fades is drawn into a picture of its own, which this pass
    /// lays over the frame's.
    mrhiResourceId whole{};
    std::optional<mrhiPassId> laying;

    ~State() {
        if (native == nullptr) {
            return;
        }
        held.reset();
        // Maul RHI retires what a frame still uses once the frame is done.
        for (const mrhiGraphicsPipelineId kPipeline : pipelines) {
            static_cast<void>(mrhiDestroyGraphicsPipeline(native, kPipeline));
        }
        static_cast<void>(mrhiDestroySampler(native, nearest));
        static_cast<void>(mrhiDestroySampler(native, linear));
        static_cast<void>(mrhiDestroyShader(native, shader));
    }

    result::Status make() {
        mrhiShaderDef shaderDef = mrhiDefaultShaderDef();
        shaderDef.bytes = kUiContainer.data();
        shaderDef.byteCount = kUiContainer.size();
        if (const mrhiResult kMade = mrhiCreateShader(native, &shaderDef, &shader); kMade != mrhi_success) {
            return failed("the UI's shader could not be made", kMade);
        }
        constexpr std::array<std::array<std::string_view, 3>, 6> kEntries = {{
            {"rawframe.ui.boxes", "vs", "fs"},
            {"rawframe.ui.images", "imageVs", "imageFs"},
            {"rawframe.ui.shadows", "shadowVs", "shadowFs"},
            {"rawframe.ui.glyphs", "glyphVs", "glyphFs"},
            {"rawframe.ui.fields", "glyphVs", "fieldFs"},
            {"rawframe.ui.colors", "colorVs", "colorFs"},
        }};
        for (std::size_t at = 0; at < kEntries.size(); ++at) {
            mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
            def.label = kEntries.at(at)[0].data();
            def.labelLength = kEntries.at(at)[0].size();
            def.shader = shader;
            def.vertexEntry = kEntries.at(at)[1].data();
            def.vertexEntryLength = kEntries.at(at)[1].size();
            def.fragmentEntry = kEntries.at(at)[2].data();
            def.fragmentEntryLength = kEntries.at(at)[2].size();
            def.colorTargetCount = 1;
            // Premultiplied, over what is behind, in linear light.
            def.colorTargets[0].format = mrhi_formatRgba8UnormSrgb;
            def.colorTargets[0].blend = true;
            def.colorTargets[0].color = mrhiBlendComponent{
                .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
            def.colorTargets[0].alpha = def.colorTargets[0].color;
            mrhiRequestId asked{};
            if (const mrhiResult kMade = render::createPipeline(*device, def, pipelines.at(at), asked);
                kMade != mrhi_success) {
                return failed("a UI pipeline could not be asked for", kMade);
            }
            requests.at(at) = render::requestKey(asked.index1, asked.generation);
        }
        // Exact images (pixel art) sampled nearest, all others smoothly, as
        // the canvas samples its sprites.
        for (auto [filter, sampler] :
             {std::pair{mrhi_filterNearest, &nearest}, std::pair{mrhi_filterLinear, &linear}}) {
            mrhiSamplerDef samplerDef = mrhiDefaultSamplerDef();
            samplerDef.magFilter = filter;
            samplerDef.minFilter = filter;
            samplerDef.mipFilter = filter;
            samplerDef.addressU = mrhi_addressClampToEdge;
            samplerDef.addressV = mrhi_addressClampToEdge;
            samplerDef.addressW = mrhi_addressClampToEdge;
            if (const mrhiResult kMade = mrhiCreateSampler(native, &samplerDef, sampler); kMade != mrhi_success) {
                return failed("the UI's sampler could not be made", kMade);
            }
        }
        RAWFRAME_TRY_ASSIGN(held, render::DeviceTextures::create(*device));
        texture::Texture clearTexture{.format = texture::Format::Rgba8Srgb};
        clearTexture.levels.push_back(
            texture::Level{.width = 1, .height = 1, .bytes = std::vector<std::byte>(4, std::byte{0})});
        clear = std::make_shared<const texture::Texture>(std::move(clearTexture));
        texture::Texture whiteTexture{.format = texture::Format::Rgba8Srgb};
        whiteTexture.levels.push_back(
            texture::Level{.width = 1, .height = 1, .bytes = std::vector<std::byte>(4, std::byte{0xFF})});
        white = std::make_shared<const texture::Texture>(std::move(whiteTexture));
        return {};
    }

    /// Everything of the list but its images: a block a box, a clip, a
    /// gradient, a glyph, a shadow, and an image's place, one of each at
    /// least.
    void plan(render::UploadBudget& uploads) const {
        if (list == nullptr || list->commands.empty()) {
            return;
        }
        std::uint64_t bytes = render::bufferUploadBytes(sizeof(view));
        for (const auto& [kCount, kFloats] : {std::pair{list->boxes.size(), kBoxFloats},
                                              std::pair{list->clips.size(), kClipFloats},
                                              std::pair{list->gradients.size(), kGradientFloats},
                                              std::pair{list->glyphs.size(), kGlyphFloats},
                                              std::pair{list->shadows.size(), kShadowFloats},
                                              std::pair{list->images.size() + (strength < 1 ? 1 : 0), kImageFloats}}) {
            bytes += render::bufferUploadBytes(std::max<std::size_t>(kCount, 1) * kFloats * sizeof(float));
        }
        uploads.needs(bytes);
    }

    /// Chooses the images this frame draws: each held, or none.
    void choose(render::UploadBudget& uploads) {
        // The UI's share of the frame's uploads, for its images.
        render::UploadShare share = uploads.share(this, render::uiImageUploadBytes(*device));
        held->begin(share);
        static_cast<void>(held->chooseAlways(0, clear));
        // The glyph atlas, a new texture whenever its coverage changed.
        atlasHeld = false;
        const ui::GlyphAtlas* kAtlas = list->atlas;
        if (kAtlas != nullptr && !list->glyphRuns.empty() && kAtlas->side > 0 &&
            kAtlas->coverage.size() == std::size_t{kAtlas->side} * kAtlas->side) {
            if (atlas == nullptr || atlasRevision != kAtlas->revision) {
                texture::Texture made{.format = texture::Format::R8};
                const auto* kBytes = reinterpret_cast<const std::byte*>(kAtlas->coverage.data());
                made.levels.push_back(texture::Level{.width = kAtlas->side,
                                                     .height = kAtlas->side,
                                                     .bytes = {kBytes, kBytes + kAtlas->coverage.size()}});
                atlas = std::make_shared<const texture::Texture>(std::move(made));
                atlasRevision = kAtlas->revision;
            }
            atlasHeld = held->choose(kAtlasId, atlas);
        }
        // The field atlas, a new texture whenever its fields changed.
        fieldsHeld = false;
        const ui::FieldAtlas* kFields = list->fields;
        const bool kAnyField = std::ranges::any_of(list->glyphRuns, &ui::GlyphRun::field);
        if (kFields != nullptr && kAnyField && kFields->side > 0 &&
            kFields->pixels.size() == std::size_t{kFields->side} * kFields->side * 4) {
            if (fields == nullptr || fieldsRevision != kFields->revision) {
                texture::Texture made{.format = texture::Format::Rgba8};
                const auto* kBytes = reinterpret_cast<const std::byte*>(kFields->pixels.data());
                made.levels.push_back(texture::Level{.width = kFields->side,
                                                     .height = kFields->side,
                                                     .bytes = {kBytes, kBytes + kFields->pixels.size()}});
                fields = std::make_shared<const texture::Texture>(std::move(made));
                fieldsRevision = kFields->revision;
            }
            fieldsHeld = held->choose(kFieldsId, fields);
        }
        // The color atlas, a new texture whenever its images changed.
        colorsHeld = false;
        const ui::ColorAtlas* kColors = list->colors;
        const bool kAnyColor = std::ranges::any_of(list->glyphs, &ui::Glyph::color);
        if (kColors != nullptr && kAnyColor && kColors->side > 0 &&
            kColors->pixels.size() == std::size_t{kColors->side} * kColors->side * 4) {
            if (colors == nullptr || colorsRevision != kColors->revision) {
                texture::Texture made{.format = texture::Format::Rgba8Srgb};
                const auto* kBytes = reinterpret_cast<const std::byte*>(kColors->pixels.data());
                made.levels.push_back(texture::Level{.width = kColors->side,
                                                     .height = kColors->side,
                                                     .bytes = {kBytes, kBytes + kColors->pixels.size()}});
                colors = std::make_shared<const texture::Texture>(std::move(made));
                colorsRevision = kColors->revision;
            }
            colorsHeld = held->choose(kColorsId, colors);
        }
        // Then the images, after the text's atlases: a picture streamed
        // every frame (an editor's viewport) would else spend the
        // frame's uploads before a changed atlas, whose words would wait
        // for as long as the picture streams.
        imageBlocks.clear();
        imageTextures.clear();
        for (const ui::Image& kImage : list->images) {
            // One already on the device, sampled where it is: brought into
            // the frame and lent, never uploaded.
            if (const std::optional<ui::UiFrames::DeviceImage> kOnDevice =
                    kImage.image != 0 && deviceImages ? deviceImages(kImage.image) : std::nullopt;
                kOnDevice.has_value()) {
                mrhiResourceId resource{};
                const bool kLent =
                    kOnDevice->width > 0 && kOnDevice->height > 0 &&
                    (!device->shared(kOnDevice->texture) || device->sharedReady(kOnDevice->texture)) &&
                    mrhiImportTexture(native,
                                      mrhiTextureId{.index1 = static_cast<std::uint32_t>(kOnDevice->texture >> 32U),
                                                    .generation = static_cast<std::uint32_t>(kOnDevice->texture)},
                                      &resource) == mrhi_success;
                if (kLent) {
                    held->lend(kImage.image, render::requestKey(resource.index1, resource.generation));
                }
                imageTextures.push_back(kLent ? kImage.image : 0);
                const std::array<float, kImageFloats> kBlock =
                    imageBlockOf(kImage, list->scale, kLent ? kOnDevice->width : 1, kLent ? kOnDevice->height : 1);
                imageBlocks.insert(imageBlocks.end(), kBlock.begin(), kBlock.end());
                ++(kLent ? statistics.images : statistics.imagesWaiting);
                continue;
            }
            const std::shared_ptr<const texture::Texture> kTexture =
                kImage.image != 0 && images ? images(kImage.image) : nullptr;
            const bool kHeld = kTexture != nullptr && !kTexture->levels.empty() && held->choose(kImage.image, kTexture);
            const bool kWhite =
                !kHeld && held->refusedNow(kImage.image) && kImage.image != 0 && held->chooseAlways(kWhiteId, white);
            imageTextures.push_back(kHeld ? kImage.image : kWhite ? kWhiteId : 0);
            const std::array<float, kImageFloats> kBlock = imageBlockOf(
                kImage, list->scale, kHeld ? kTexture->levels[0].width : 1, kHeld ? kTexture->levels[0].height : 1);
            imageBlocks.insert(imageBlocks.end(), kBlock.begin(), kBlock.end());
            if (kHeld || kWhite) {
                ++statistics.images;
            } else {
                ++statistics.imagesWaiting;
            }
        }
    }

    result::Status declare(render::Frame& open) {
        declared = false;
        if (list == nullptr || list->commands.empty()) {
            return {};
        }
        // Aimed at an aside the frame has not: nothing this frame.
        if (aimed.has_value() && !std::ranges::contains(open.asides, *aimed, &render::Frame::Aside::window)) {
            return {};
        }
        if (!ready) {
            device->pump();
            // An answer is taken once: one that came is kept as nought, as
            // the others may come in later frames.
            bool all = true;
            for (std::uint64_t& request : requests) {
                if (request == 0) {
                    continue;
                }
                if (const auto kAnswer = device->answer(request)) {
                    if (!kAnswer->has_value()) {
                        return std::unexpected<result::Error>{kAnswer->error().clone()};
                    }
                    request = 0;
                } else {
                    all = false;
                }
            }
            ready = all;
        }
        if (!ready) {
            open.empty = meanwhile.value_or(open.empty);
            return {};
        }
        blocks.clear();
        for (const ui::Box& kBox : list->boxes) {
            ui::Box box = kBox;
            box.clip = kBox.clip < list->clips.size() ? kBox.clip : 0;
            box.gradient = kBox.gradient < list->gradients.size() ? kBox.gradient : 0;
            const std::array<float, kBoxFloats> kBlock = blockOf(box, list->scale);
            blocks.insert(blocks.end(), kBlock.begin(), kBlock.end());
        }
        clips = clipsOf(*list);
        gradients = gradientsOf(*list);
        glyphBlocks = glyphsOf(*list);
        shadowBlocks.clear();
        for (const ui::Shadow& kShadow : list->shadows) {
            ui::Shadow shadow = kShadow;
            shadow.clip = kShadow.clip < list->clips.size() ? kShadow.clip : 0;
            const std::array<float, kShadowFloats> kBlock = shadowBlockOf(shadow, list->scale);
            shadowBlocks.insert(shadowBlocks.end(), kBlock.begin(), kBlock.end());
        }
        choose(*open.uploads);
        RAWFRAME_TRY(held->import());
        // A buffer bound holds one block at least.
        if (blocks.empty()) {
            blocks.assign(kBoxFloats, 0);
        }
        if (imageBlocks.empty()) {
            imageBlocks.assign(kImageFloats, 0);
        }
        if (shadowBlocks.empty()) {
            shadowBlocks.assign(kShadowFloats, 0);
        }
        if (glyphBlocks.empty()) {
            glyphBlocks.assign(kGlyphFloats, 0);
        }
        // In its window's aside where it is aimed at one, on the
        // target's panel where it shows the UI apart, else over the
        // picture.
        const auto kAside = aimed.has_value() ? std::ranges::find(open.asides, *aimed, &render::Frame::Aside::window)
                                              : open.asides.end();
        const bool kOnPanel = !aimed.has_value() && open.panel != 0;
        view =
            kAside != open.asides.end()
                ? std::array<float, 4>{static_cast<float>(kAside->width), static_cast<float>(kAside->height), 0, 0}
            : kOnPanel
                ? std::array<float, 4>{static_cast<float>(open.panelWidth), static_cast<float>(open.panelHeight), 0, 0}
                : std::array<float, 4>{static_cast<float>(open.width), static_cast<float>(open.height), 0, 0};
        laying.reset();
        const bool kFades = strength < 1;
        if (kFades) {
            const ui::Image kWhole{.rect = {.x = 0, .y = 0, .width = view[0], .height = view[1]},
                                   .uv = {.x = 0, .y = 0, .width = 1, .height = 1},
                                   .tint = {strength, strength, strength, strength}};
            const std::array<float, kImageFloats> kBlock =
                imageBlockOf(kWhole, 1, static_cast<std::uint32_t>(view[0]), static_cast<std::uint32_t>(view[1]));
            // Behind those of the list, one block at least.
            imageBlocks.resize(std::max<std::size_t>(list->images.size(), 1) * kImageFloats);
            imageBlocks.insert(imageBlocks.end(), kBlock.begin(), kBlock.end());
        }
        mrhiBufferDef viewDef = mrhiDefaultBufferDef();
        viewDef.size = sizeof(view);
        mrhiBufferDef boxesDef = mrhiDefaultBufferDef();
        boxesDef.size = blocks.size() * sizeof(float);
        mrhiBufferDef clipsDef = mrhiDefaultBufferDef();
        clipsDef.size = clips.size() * sizeof(float);
        mrhiBufferDef imagesDef = mrhiDefaultBufferDef();
        imagesDef.size = imageBlocks.size() * sizeof(float);
        mrhiBufferDef shadowsDef = mrhiDefaultBufferDef();
        shadowsDef.size = shadowBlocks.size() * sizeof(float);
        mrhiBufferDef gradientsDef = mrhiDefaultBufferDef();
        gradientsDef.size = gradients.size() * sizeof(float);
        mrhiBufferDef glyphsDef = mrhiDefaultBufferDef();
        glyphsDef.size = glyphBlocks.size() * sizeof(float);
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiDeclareBuffer(native, &viewDef, &viewResource)) != mrhi_success ||
            (outcome = mrhiDeclareBuffer(native, &boxesDef, &boxesResource)) != mrhi_success ||
            (outcome = mrhiDeclareBuffer(native, &clipsDef, &clipsResource)) != mrhi_success ||
            (outcome = mrhiDeclareBuffer(native, &imagesDef, &imagesResource)) != mrhi_success ||
            (outcome = mrhiDeclareBuffer(native, &shadowsDef, &shadowsResource)) != mrhi_success ||
            (outcome = mrhiDeclareBuffer(native, &gradientsDef, &gradientsResource)) != mrhi_success ||
            (outcome = mrhiDeclareBuffer(native, &glyphsDef, &glyphsResource)) != mrhi_success) {
            return failed("the UI's boxes could not be declared", outcome);
        }
        std::vector<mrhiAccess> writes = {wholeOf(viewResource, mrhi_accessCopyDestination),
                                          wholeOf(boxesResource, mrhi_accessCopyDestination),
                                          wholeOf(clipsResource, mrhi_accessCopyDestination),
                                          wholeOf(imagesResource, mrhi_accessCopyDestination),
                                          wholeOf(shadowsResource, mrhi_accessCopyDestination),
                                          wholeOf(gradientsResource, mrhi_accessCopyDestination),
                                          wholeOf(glyphsResource, mrhi_accessCopyDestination)};
        for (const std::uint64_t kTexture : held->uploading()) {
            writes.push_back(wholeOf(resourceOf(kTexture), mrhi_accessCopyDestination));
        }
        mrhiPassDef uploadDef = mrhiDefaultPassDef();
        uploadDef.accesses = writes.data();
        uploadDef.accessCount = static_cast<std::uint32_t>(writes.size());
        if (const mrhiResult kAdded = mrhiAddPass(native, &uploadDef, &upload); kAdded != mrhi_success) {
            return failed("the UI's upload could not be added", kAdded);
        }
        std::vector<mrhiAccess> reads = {wholeOf(viewResource, mrhi_accessUniform),
                                         wholeOf(boxesResource, mrhi_accessStorageRead),
                                         wholeOf(clipsResource, mrhi_accessStorageRead),
                                         wholeOf(imagesResource, mrhi_accessStorageRead),
                                         wholeOf(shadowsResource, mrhi_accessStorageRead),
                                         wholeOf(gradientsResource, mrhi_accessStorageRead),
                                         wholeOf(glyphsResource, mrhi_accessStorageRead)};
        for (const std::uint64_t kTexture : held->chosen()) {
            reads.push_back(wholeOf(resourceOf(kTexture), mrhi_accessSampled));
        }
        mrhiPassDef drawDef = mrhiDefaultPassDef();
        const bool kAsideDrawn = kAside != open.asides.end();
        const mrhiResourceId kTarget = resourceOf(kAsideDrawn ? kAside->picture : kOnPanel ? open.panel : open.picture);
        const auto kLoad = (kAsideDrawn ? open.clearsAside(static_cast<std::size_t>(kAside - open.asides.begin()))
                            : kOnPanel  ? open.clearsPanel()
                                        : open.clearsPicture())
                               ? mrhi_loadClear
                               : mrhi_loadKeep;
        if (kFades) {
            mrhiTextureDef wholeDef = mrhiDefaultTextureDef();
            wholeDef.format = mrhi_formatRgba8UnormSrgb;
            wholeDef.width = static_cast<std::uint32_t>(view[0]);
            wholeDef.height = static_cast<std::uint32_t>(view[1]);
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &wholeDef, &whole); kDeclared != mrhi_success) {
                return failed("a fading UI's picture could not be declared", kDeclared);
            }
        }
        drawDef.colorTargets[0].resource = kFades ? whole : kTarget;
        drawDef.colorTargets[0].load = kFades ? mrhi_loadClear : kLoad;
        drawDef.colorTargets[0].store = mrhi_storeKeep;
        drawDef.colorTargets[0].clear = mrhiColor{.red = 0, .green = 0, .blue = 0, .alpha = kOnPanel ? 0.0F : 1.0F};
        drawDef.colorTargetCount = 1;
        drawDef.accesses = reads.data();
        drawDef.accessCount = static_cast<std::uint32_t>(reads.size());
        drawDef.neverCull = true;
        render::timePass(open, drawDef, "ui");
        if (const mrhiResult kAdded = mrhiAddPass(native, &drawDef, &drawing); kAdded != mrhi_success) {
            return failed("the UI's drawing could not be added", kAdded);
        }
        if (kFades) {
            reads.push_back(wholeOf(whole, mrhi_accessSampled));
            mrhiPassDef layDef = mrhiDefaultPassDef();
            layDef.colorTargets[0] = drawDef.colorTargets[0];
            layDef.colorTargets[0].resource = kTarget;
            layDef.colorTargets[0].load = kLoad;
            layDef.colorTargetCount = 1;
            layDef.accesses = reads.data();
            layDef.accessCount = static_cast<std::uint32_t>(reads.size());
            layDef.neverCull = true;
            mrhiPassId made{};
            if (const mrhiResult kAdded = mrhiAddPass(native, &layDef, &made); kAdded != mrhi_success) {
                return failed("a fading UI could not be laid over the picture", kAdded);
            }
            laying = made;
        }
        declared = true;
        onPanel = kOnPanel;
        return {};
    }

    /// The bindings of a draw sampling `texture` (the clear one for none),
    /// `filtered` where it is sampled between texels, as fields are.
    [[nodiscard]] std::array<mrhiBinding, 9> bindings(std::uint64_t texture, bool filtered = false) const noexcept {
        const std::uint64_t kHeld = held->resource(texture);
        return {bufferAt(0, viewResource, sizeof(view)),
                bufferAt(1, boxesResource, blocks.size() * sizeof(float)),
                bufferAt(2, clipsResource, clips.size() * sizeof(float)),
                bufferAt(3, imagesResource, imageBlocks.size() * sizeof(float)),
                textureAt(4, resourceOf(kHeld != 0 ? kHeld : held->resource(0))),
                samplerAt(5, filtered || (texture != 0 && held->smooth(texture)) ? linear : nearest),
                bufferAt(6, shadowsResource, shadowBlocks.size() * sizeof(float)),
                bufferAt(7, gradientsResource, gradients.size() * sizeof(float)),
                bufferAt(8, glyphsResource, glyphBlocks.size() * sizeof(float))};
    }

    result::Status record() {
        if (!declared) {
            return {};
        }
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, upload)) != mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(native, upload, viewResource, 0, view.data(), sizeof(view))) !=
                mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, upload, boxesResource, 0, blocks.data(), blocks.size() * sizeof(float))) != mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, upload, clipsResource, 0, clips.data(), clips.size() * sizeof(float))) != mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, upload, imagesResource, 0, imageBlocks.data(), imageBlocks.size() * sizeof(float))) !=
                mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, upload, shadowsResource, 0, shadowBlocks.data(), shadowBlocks.size() * sizeof(float))) !=
                mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, upload, gradientsResource, 0, gradients.data(), gradients.size() * sizeof(float))) !=
                mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, upload, glyphsResource, 0, glyphBlocks.data(), glyphBlocks.size() * sizeof(float))) !=
                mrhi_success) {
            return failed("the UI's boxes could not be written", outcome);
        }
        RAWFRAME_TRY(held->write(render::requestKey(upload.index1, upload.generation)));
        if (const mrhiResult kOutcome = mrhiPass_End(native, upload); kOutcome != mrhi_success) {
            return failed("the UI's boxes could not be written", kOutcome);
        }
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, drawing); kOutcome != mrhi_success) {
            return failed("the UI could not be drawn", kOutcome);
        }
        // In paint order: each run of boxes, and each of shadows, one
        // instanced draw; each image drawn alone with its texture; each run
        // of glyphs one instanced draw from its atlas, coverage or fields,
        // once it is held.
        const std::vector<ui::DrawCommand>& kCommands = list->commands;
        std::uint64_t boxes = 0;
        for (std::size_t at = 0; at < kCommands.size();) {
            const ui::DrawCommand& kCommand = kCommands[at];
            if (kCommand.kind == ui::DrawCommand::Kind::Glyphs) {
                const ui::GlyphRun& kRun = list->glyphRuns.at(kCommand.index);
                const bool kWhole = kRun.count > 0 && kRun.first + kRun.count <= list->glyphs.size();
                const std::span<const ui::Glyph> kGlyphs =
                    kWhole ? std::span{list->glyphs}.subspan(kRun.first, kRun.count) : std::span<const ui::Glyph>{};
                // Its glyphs with an image, of coverage or a field, and in
                // color: a draw each from its atlas, once both are
                // held.
                const auto kDrawn = [](bool color) {
                    return [color](const ui::Glyph& glyph) {
                        return glyph.color == color && glyph.image.width > 0;
                    };
                };
                const bool kPlain = std::ranges::any_of(kGlyphs, kDrawn(false));
                const bool kColored = std::ranges::any_of(kGlyphs, kDrawn(true));
                const bool kHeld = (!kPlain || (kRun.field ? fieldsHeld : atlasHeld)) && (!kColored || colorsHeld);
                if (!kHeld) {
                    ++statistics.glyphRunsWaiting;
                } else if (kWhole) {
                    // The first of its calls that fails, its result kept.
                    const auto kDraw = [&](std::size_t pipeline, const std::array<mrhiBinding, 9>& kBindings) {
                        mrhiResult outcome = mrhi_success;
                        static_cast<void>(
                            (outcome = mrhiPass_SetGraphicsPipeline(native, drawing, pipelines.at(pipeline))) !=
                                mrhi_success ||
                            (outcome = mrhiPass_SetBindings(native, drawing, 0, kBindings.data(), kBindings.size())) !=
                                mrhi_success ||
                            (outcome = mrhiPass_Draw(native, drawing, 6, kRun.count, 0, kRun.first)) != mrhi_success);
                        return outcome;
                    };
                    if (mrhiResult outcome = mrhi_success;
                        (kPlain && (outcome = kDraw(kRun.field ? 4 : 3,
                                                    kRun.field ? bindings(kFieldsId, true) : bindings(kAtlasId))) !=
                                       mrhi_success) ||
                        (kColored && (outcome = kDraw(5, bindings(kColorsId))) != mrhi_success)) {
                        return failed("the UI's glyphs could not be drawn", outcome);
                    }
                    ++statistics.glyphRuns;
                    statistics.glyphs += kRun.count;
                    statistics.fieldRuns += kRun.field ? 1U : 0U;
                    statistics.colorRuns += kColored ? 1U : 0U;
                }
                ++at;
                continue;
            }
            if (kCommand.kind != ui::DrawCommand::Kind::Image) {
                std::size_t end = at + 1;
                while (end < kCommands.size() && kCommands[end].kind == kCommand.kind &&
                       kCommands[end].index == kCommands[end - 1].index + 1) {
                    ++end;
                }
                const auto kCount = static_cast<std::uint32_t>(end - at);
                const std::array<mrhiBinding, 9> kBindings = bindings(0);
                const bool kBoxes = kCommand.kind == ui::DrawCommand::Kind::Box;
                if (mrhiResult outcome = mrhi_success;
                    (outcome = mrhiPass_SetGraphicsPipeline(native, drawing, pipelines[kBoxes ? 0 : 2])) !=
                        mrhi_success ||
                    (outcome = mrhiPass_SetBindings(native, drawing, 0, kBindings.data(), kBindings.size())) !=
                        mrhi_success ||
                    (outcome = mrhiPass_Draw(native, drawing, 6, kCount, 0, kCommand.index)) != mrhi_success) {
                    return failed("the UI's boxes could not be drawn", outcome);
                }
                (kBoxes ? boxes : statistics.shadows) += kCount;
                at = end;
                continue;
            }
            const std::uint64_t kTexture = imageTextures.at(kCommand.index);
            if (kTexture != 0) {
                const std::array<mrhiBinding, 9> kBindings = bindings(kTexture);
                if (mrhiResult outcome = mrhi_success;
                    (outcome = mrhiPass_SetGraphicsPipeline(native, drawing, pipelines[1])) != mrhi_success ||
                    (outcome = mrhiPass_SetBindings(native, drawing, 0, kBindings.data(), kBindings.size())) !=
                        mrhi_success ||
                    (outcome = mrhiPass_Draw(native, drawing, 6, 1, 0, kCommand.index)) != mrhi_success) {
                    return failed("a UI image could not be drawn", outcome);
                }
            }
            ++at;
        }
        if (const mrhiResult kOutcome = mrhiPass_End(native, drawing); kOutcome != mrhi_success) {
            return failed("the UI could not be drawn", kOutcome);
        }
        if (laying.has_value()) {
            std::array<mrhiBinding, 9> wholes = bindings(0);
            wholes[4] = textureAt(4, whole);
            const auto kAt = static_cast<std::uint32_t>((imageBlocks.size() / kImageFloats) - 1);
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_Begin(native, *laying)) != mrhi_success ||
                (outcome = mrhiPass_SetGraphicsPipeline(native, *laying, pipelines[1])) != mrhi_success ||
                (outcome = mrhiPass_SetBindings(native, *laying, 0, wholes.data(), wholes.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native, *laying, 6, 1, 0, kAt)) != mrhi_success ||
                (outcome = mrhiPass_End(native, *laying)) != mrhi_success) {
                return failed("a fading UI could not be laid over the picture", outcome);
            }
        }
        ++statistics.frames;
        statistics.framesOnPanel += onPanel ? 1U : 0U;
        statistics.boxes += boxes;
        return {};
    }
};

UiRenderer::UiRenderer(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

UiRenderer::~UiRenderer() = default;

result::Result<std::unique_ptr<UiRenderer>> UiRenderer::create(render::Device& device) {
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    RAWFRAME_TRY(state->make());
    return std::unique_ptr<UiRenderer>{new UiRenderer{std::move(state)}};
}

void UiRenderer::prepare(const ui::DrawList* list, ImageSource images, DeviceImageSource deviceImages) noexcept {
    state_->list = list;
    state_->images = std::move(images);
    state_->deviceImages = std::move(deviceImages);
}

void UiRenderer::aim(std::optional<std::uint64_t> window) noexcept {
    state_->aimed = window;
}

void UiRenderer::meanwhile(const std::array<float, 3>& ground) noexcept {
    state_->meanwhile = ground;
}

void UiRenderer::fade(float strength) noexcept {
    state_->strength = std::clamp(strength, 0.0F, 1.0F);
}

void UiRenderer::plan(render::UploadBudget& uploads, std::uint32_t /*height*/) {
    state_->plan(uploads);
}

result::Status UiRenderer::declare(render::Frame& frame) {
    return state_->declare(frame);
}

result::Status UiRenderer::record(render::Frame& /*frame*/) {
    return state_->record();
}

void UiRenderer::ended(bool submitted) noexcept {
    if (state_->declared) {
        state_->held->ended(submitted);
    }
    state_->declared = false;
}

std::vector<render::RefusedTexture> UiRenderer::refusedTextures() {
    return state_->held->refused();
}

const UiStatistics& UiRenderer::statistics() const noexcept {
    return state_->statistics;
}

} // namespace rawframe::render_canvas_gpu
