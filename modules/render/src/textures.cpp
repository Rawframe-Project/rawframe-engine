#include "rawframe/render/textures.h"

#include "rawframe/render/errors.h"

#include <algorithm>
#include <map>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::render {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, RenderError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kRenderDomain, code(error), why).error()};
}

std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kRenderDomain, code(RenderError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

mrhiFormat formatOf(texture::Format format) noexcept {
    switch (format) {
    case texture::Format::Rgba8:
        return mrhi_formatRgba8Unorm;
    case texture::Format::Rgba8Srgb:
        return mrhi_formatRgba8UnormSrgb;
    case texture::Format::Bc7:
        return mrhi_formatBc7RgbaUnorm;
    case texture::Format::Bc7Srgb:
        return mrhi_formatBc7RgbaUnormSrgb;
    case texture::Format::Rgba16Float:
        return mrhi_formatRgba16Float;
    case texture::Format::R8:
        return mrhi_formatR8Unorm;
    case texture::Format::Astc4x4:
        return mrhi_formatAstc4x4Unorm;
    case texture::Format::Astc4x4Srgb:
        return mrhi_formatAstc4x4UnormSrgb;
    case texture::Format::Etc2Rgba8:
        return mrhi_formatEtc2Rgba8Unorm;
    case texture::Format::Etc2Rgba8Srgb:
        return mrhi_formatEtc2Rgba8UnormSrgb;
    }
    return mrhi_formatRgba8Unorm;
}

bool blocks(texture::Format format) noexcept {
    return texture::isBlockCompressed(format);
}

/// Whether a texture made for `held` can draw what `image` holds.
bool sameShape(const texture::Texture& held, const texture::Texture& image) noexcept {
    return held.format == image.format && held.faces == image.faces && held.depth == image.depth &&
           held.levels.size() == image.levels.size() && held.levels[0].width == image.levels[0].width &&
           held.levels[0].height == image.levels[0].height;
}

std::uint64_t bytesOf(const texture::Texture& image) noexcept {
    std::uint64_t bytes = 0;
    for (const texture::Level& level : image.levels) {
        bytes += level.bytes.size();
    }
    return bytes;
}

mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

/// A texture held on the device: the decoded image it was made from, so a
/// reload's new one is seen, and whether its levels are there yet.
struct Held {
    std::shared_ptr<const texture::Texture> source;
    mrhiTextureId texture{};
    bool uploaded = false;
};

} // namespace

struct DeviceTextures::State {
    Device* device = nullptr;
    mrhiDevice* native = nullptr;
    TextureLimits limits;
    TextureStatistics statistics;
    std::map<std::uint64_t, Held> held;
    /// What the frame being declared chose, and the budget it has left.
    std::map<std::uint64_t, Held*> chosen;
    std::map<std::uint64_t, mrhiResourceId> imported;
    /// Textures lent for the frame being declared, by identity.
    std::map<std::uint64_t, mrhiResourceId> lent;
    std::vector<std::uint64_t> uploads;
    std::uint64_t budget = 0;
    /// Refused for their format: every one, so each is said once, and
    /// those not yet asked for.
    std::vector<RefusedTexture> refusedEver;
    std::vector<RefusedTexture> refusedNew;

    ~State() {
        if (native == nullptr) {
            return;
        }
        // Maul RHI retires what a frame still uses once the frame is done.
        for (auto& [id, texture] : held) {
            static_cast<void>(mrhiDestroyTexture(native, texture.texture));
        }
    }
};

bool samples(const AdapterDescription& adapter, texture::Format format) noexcept {
    switch (format) {
    case texture::Format::Bc7:
    case texture::Format::Bc7Srgb:
        return adapter.blockCompression;
    case texture::Format::Astc4x4:
    case texture::Format::Astc4x4Srgb:
        return adapter.astc;
    case texture::Format::Etc2Rgba8:
    case texture::Format::Etc2Rgba8Srgb:
        return adapter.etc2;
    case texture::Format::Rgba8:
    case texture::Format::Rgba8Srgb:
    case texture::Format::Rgba16Float:
    case texture::Format::R8:
        return true;
    }
    return false;
}

DeviceTextures::DeviceTextures(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

DeviceTextures::~DeviceTextures() = default;

result::Result<std::unique_ptr<DeviceTextures>> DeviceTextures::create(Device& device, TextureLimits limits) {
    if (device.native() == nullptr) {
        return refuse(result::ErrorClass::FailedPrecondition, RenderError::State, "textures need a ready device");
    }
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    state->limits = limits;
    return std::unique_ptr<DeviceTextures>{new DeviceTextures{std::move(state)}};
}

void DeviceTextures::begin(std::uint64_t budget) noexcept {
    state_->chosen.clear();
    state_->imported.clear();
    state_->lent.clear();
    state_->uploads.clear();
    state_->budget = budget;
}

bool DeviceTextures::choose(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) {
    State& state = *state_;
    if (state.chosen.contains(id)) {
        return true;
    }
    if (image == nullptr || image->levels.empty()) {
        return false;
    }
    // A format the device cannot sample is drawn as nothing, and said once.
    if (!state.device->adapter().has_value() || !samples(*state.device->adapter(), image->format)) {
        const RefusedTexture kRefused{.id = id, .format = image->format};
        if (std::ranges::find(state.refusedEver, kRefused) == state.refusedEver.end() &&
            state.refusedEver.size() < state.limits.maximumTextures) {
            state.refusedEver.push_back(kRefused);
            state.refusedNew.push_back(kRefused);
            ++state.statistics.formatsRefused;
        }
        return false;
    }
    auto found = state.held.find(id);
    // A new revision past what is left of the budget, of the size of the
    // one held and uploaded: that one drawn a frame longer. It was
    // destroyed first, and nothing was drawn: an editor's viewport,
    // streamed a picture a frame, went black whenever a changed glyph
    // atlas took the frame's uploads first.
    if (found != state.held.end() && found->second.source != image && found->second.uploaded &&
        bytesOf(*image) > state.budget && sameShape(*found->second.source, *image)) {
        ++state.statistics.uploadsDeferred;
        state.chosen.emplace(id, &found->second);
        return true;
    }
    // A new revision of the same shape: written into the texture held, as
    // a streamed picture is each frame, rather than a texture made and
    // destroyed for every one. The frames before that draw it read it
    // before the upload writes it, in the device's order.
    if (found != state.held.end() && found->second.source != image && sameShape(*found->second.source, *image)) {
        found->second.source = image;
        found->second.uploaded = false;
        ++state.statistics.texturesRewritten;
    }
    if (found != state.held.end() && found->second.source != image) {
        // A reload's new revision of another shape: the old one is retired
        // once the frames that draw it are done.
        static_cast<void>(mrhiDestroyTexture(state.native, found->second.texture));
        state.held.erase(found);
        ++state.statistics.texturesReplaced;
        found = state.held.end();
    }
    if (found == state.held.end()) {
        if (state.held.size() >= state.limits.maximumTextures) {
            return false;
        }
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = formatOf(image->format);
        def.width = image->levels[0].width;
        def.height = image->levels[0].height;
        def.mipLevels = static_cast<std::uint32_t>(image->levels.size());
        if (image->faces == 6) {
            def.kind = mrhi_textureCube;
            def.depthOrLayers = 6;
        }
        // A volume's slices its depth.
        if (image->depth > 1) {
            def.kind = mrhi_texture3d;
            def.depthOrLayers = image->depth;
        }
        def.usage = mrhi_textureSampled | mrhi_textureCopyDestination;
        mrhiTextureId made{};
        if (mrhiCreateTexture(state.native, &def, &made) != mrhi_success) {
            return false;
        }
        found = state.held.emplace(id, Held{.source = image, .texture = made}).first;
    }
    Held& texture = found->second;
    if (!texture.uploaded) {
        const std::uint64_t kBytes = bytesOf(*texture.source);
        if (kBytes > state.budget) {
            ++state.statistics.uploadsDeferred;
            return false;
        }
        state.budget -= kBytes;
        state.uploads.push_back(id);
    }
    state.chosen.emplace(id, &texture);
    return true;
}

result::Status DeviceTextures::import() {
    for (const auto& [id, texture] : state_->chosen) {
        mrhiResourceId resource{};
        if (const mrhiResult kImported = mrhiImportTexture(state_->native, texture->texture, &resource);
            kImported != mrhi_success) {
            return failed("a texture could not join the frame", kImported);
        }
        state_->imported.emplace(id, resource);
    }
    return {};
}

void DeviceTextures::lend(std::uint64_t id, std::uint64_t resource) {
    state_->lent.insert_or_assign(id,
                                  mrhiResourceId{.index1 = static_cast<std::uint32_t>(resource >> 32U),
                                                 .generation = static_cast<std::uint32_t>(resource)});
}

std::vector<std::uint64_t> DeviceTextures::chosen() const {
    std::vector<std::uint64_t> resources;
    resources.reserve(state_->imported.size() + state_->lent.size());
    for (const auto& kTaken : {&state_->imported, &state_->lent}) {
        for (const auto& [id, resource] : *kTaken) {
            resources.push_back(requestKey(resource.index1, resource.generation));
        }
    }
    return resources;
}

std::vector<std::uint64_t> DeviceTextures::uploading() const {
    std::vector<std::uint64_t> resources;
    resources.reserve(state_->uploads.size());
    for (const std::uint64_t kId : state_->uploads) {
        resources.push_back(resource(kId));
    }
    return resources;
}

std::uint64_t DeviceTextures::resource(std::uint64_t id) const noexcept {
    for (const auto& kTaken : {&state_->imported, &state_->lent}) {
        if (const auto kFound = kTaken->find(id); kFound != kTaken->end()) {
            return requestKey(kFound->second.index1, kFound->second.generation);
        }
    }
    return 0;
}

bool DeviceTextures::cube(std::uint64_t id) const noexcept {
    const auto kFound = state_->chosen.find(id);
    return kFound != state_->chosen.end() && kFound->second->source->faces == 6;
}

bool DeviceTextures::volume(std::uint64_t id) const noexcept {
    const auto kFound = state_->chosen.find(id);
    return kFound != state_->chosen.end() && kFound->second->source->depth > 1;
}

std::vector<RefusedTexture> DeviceTextures::refused() {
    return std::exchange(state_->refusedNew, {});
}

bool DeviceTextures::compressed(std::uint64_t id) const noexcept {
    const auto kFound = state_->chosen.find(id);
    return kFound != state_->chosen.end() && blocks(kFound->second->source->format);
}

result::Status DeviceTextures::write(std::uint64_t pass) {
    const mrhiPassId kPass{.index1 = static_cast<std::uint32_t>(pass >> 32U),
                           .generation = static_cast<std::uint32_t>(pass)};
    for (const std::uint64_t kId : state_->uploads) {
        const Held& texture = *state_->chosen.at(kId);
        const bool kBlocks = blocks(texture.source->format);
        for (std::uint32_t mip = 0; mip < texture.source->levels.size(); ++mip) {
            const texture::Level& level = texture.source->levels[mip];
            const std::uint32_t kRowBytes =
                kBlocks ? ((level.width + 3) / 4) * 16
                        : level.width * static_cast<std::uint32_t>(texture::levelBytes(texture.source->format, 1, 1));
            const std::uint32_t kRows = kBlocks ? (level.height + 3) / 4 : level.height;
            const std::size_t kFaceBytes = level.bytes.size() / texture.source->faces;
            const mrhiTexelLayout kLayout{.offset = 0, .bytesPerRow = kRowBytes, .rowsPerImage = kRows};
            // A compressed level's copy covers whole blocks; a volume's, its
            // slices.
            const mrhiExtent3d kExtent{.width = kBlocks ? ((level.width + 3) / 4) * 4 : level.width,
                                       .height = kBlocks ? kRows * 4 : level.height,
                                       .depthOrLayers = texture.source->depth};
            // A cube's faces a layer each.
            for (std::uint32_t face = 0; face < texture.source->faces; ++face) {
                const mrhiTextureCopy kPlace{.resource = resourceOf(resource(kId)), .mip = mip, .z = face};
                if (const mrhiResult kWritten = mrhiPass_WriteTexture(state_->native,
                                                                      kPass,
                                                                      &kPlace,
                                                                      level.bytes.data() + (face * kFaceBytes),
                                                                      kFaceBytes,
                                                                      &kLayout,
                                                                      &kExtent);
                    kWritten != mrhi_success) {
                    return failed("a texture's level could not be written", kWritten);
                }
            }
        }
    }
    return {};
}

void DeviceTextures::ended(bool submitted) noexcept {
    State& state = *state_;
    if (submitted) {
        for (const std::uint64_t kId : state.uploads) {
            Held& texture = *state.chosen.at(kId);
            texture.uploaded = true;
            ++state.statistics.texturesUploaded;
            state.statistics.uploadBytes += bytesOf(*texture.source);
        }
    }
    state.uploads.clear();
}

const TextureStatistics& DeviceTextures::statistics() const noexcept {
    return state_->statistics;
}

} // namespace rawframe::render
