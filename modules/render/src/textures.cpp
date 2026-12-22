#include "rawframe/render/textures.h"

#include "rawframe/render/errors.h"

#include <algorithm>
#include <limits>
#include <map>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <optional>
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
    case texture::Format::R32Float:
        return mrhi_formatR32Float;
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

/// A texture held on the device: the decoded image it was made from, so a
/// reload's new one is seen, and how many of its bytes are there yet, its
/// levels in order; drawn once all are.
struct Held {
    std::shared_ptr<const texture::Texture> source;
    mrhiTextureId texture{};
    std::uint64_t written = 0;

    [[nodiscard]] bool whole() const noexcept {
        return written == bytesOf(*source);
    }
};

/// What one write takes of a texture: rows of a face of a level, in one
/// slice of it or whole in every slice, and their bytes in the level.
struct Piece {
    std::uint32_t mip = 0;
    std::uint32_t face = 0;
    std::uint32_t slice = 0;
    std::uint32_t slices = 1;
    std::uint32_t firstRow = 0;
    std::uint32_t rows = 0;
    std::uint64_t offset = 0;
    std::uint64_t bytes = 0;
    /// What the write takes of the frame's uploads.
    std::uint64_t staged = 0;
};

/// A level's rows, of texels or of blocks, and the bytes of each.
struct Rows {
    std::uint32_t count = 0;
    std::uint32_t bytes = 0;
};

Rows rowsOf(const texture::Texture& image, const texture::Level& level) noexcept {
    if (blocks(image.format)) {
        return {.count = (level.height + 3) / 4, .bytes = ((level.width + 3) / 4) * 16};
    }
    return {.count = level.height,
            .bytes = level.width * static_cast<std::uint32_t>(texture::levelBytes(image.format, 1, 1))};
}

/// What uploading all of `image` takes of a frame's uploads.
std::uint64_t stagedBytesOf(const texture::Texture& image) noexcept {
    std::uint64_t bytes = 0;
    for (const texture::Level& kLevel : image.levels) {
        const Rows kRows = rowsOf(image, kLevel);
        bytes += image.faces * textureUploadBytes(kRows.bytes, std::uint64_t{kRows.count} * image.depth);
    }
    return bytes;
}

/// The pieces of `image` past its first `from` bytes that `budget` bytes of
/// a frame's uploads have room for, each face written whole where it is
/// taken whole.
std::vector<Piece> piecesOf(const texture::Texture& image, std::uint64_t from, std::uint64_t budget) {
    std::vector<Piece> pieces;
    std::uint64_t start = 0;
    for (std::uint32_t mip = 0; mip < image.levels.size(); ++mip) {
        const texture::Level& kLevel = image.levels[mip];
        const Rows kRows = rowsOf(image, kLevel);
        const std::uint64_t kSlice = std::uint64_t{kRows.count} * kRows.bytes;
        const std::uint64_t kFace = kLevel.bytes.size() / image.faces;
        for (std::uint32_t face = 0; face < image.faces; ++face, start += kFace) {
            if (from >= start + kFace) {
                continue;
            }
            const std::uint64_t kInFace = face * kFace;
            const std::uint64_t kStaged = textureUploadBytes(kRows.bytes, std::uint64_t{kRows.count} * image.depth);
            if (from == start && kStaged <= budget) {
                pieces.push_back(Piece{.mip = mip,
                                       .face = face,
                                       .slices = image.depth,
                                       .rows = kRows.count,
                                       .offset = kInFace,
                                       .bytes = kFace,
                                       .staged = kStaged});
                from += kFace;
                budget -= kStaged;
                continue;
            }
            while (from < start + kFace) {
                const std::uint64_t kWithin = from - start;
                const auto kFirst = static_cast<std::uint32_t>(kWithin % kSlice / kRows.bytes);
                const auto kTaken = static_cast<std::uint32_t>(
                    std::min<std::uint64_t>(kRows.count - kFirst, rowsUploadedIn(budget, kRows.bytes)));
                if (kTaken == 0) {
                    return pieces;
                }
                const std::uint64_t kBytes = std::uint64_t{kTaken} * kRows.bytes;
                pieces.push_back(Piece{.mip = mip,
                                       .face = face,
                                       .slice = static_cast<std::uint32_t>(kWithin / kSlice),
                                       .firstRow = kFirst,
                                       .rows = kTaken,
                                       .offset = kInFace + kWithin,
                                       .bytes = kBytes,
                                       .staged = textureUploadBytes(kRows.bytes, kTaken)});
                from += kBytes;
                budget -= pieces.back().staged;
            }
        }
    }
    return pieces;
}

/// What a frame uploads of a texture.
struct Upload {
    std::uint64_t id = 0;
    Held* texture = nullptr;
    std::vector<Piece> pieces;
    std::uint64_t bytes = 0;
    /// The texture in the open frame, once imported.
    mrhiResourceId resource{};
};

} // namespace

struct DeviceTextures::State {
    Device* device = nullptr;
    mrhiDevice* native = nullptr;
    TextureLimits limits;
    TextureStatistics statistics;
    std::map<std::uint64_t, Held> held;
    /// The new revisions larger than a frame's share, each beside the one
    /// held, which is drawn until this one is whole and takes its place.
    std::map<std::uint64_t, Held> coming;
    /// What the frame being declared chose, the share of its uploads it was
    /// given, and what that held at first.
    std::map<std::uint64_t, Held*> chosen;
    std::map<std::uint64_t, mrhiResourceId> imported;
    /// Textures lent for the frame being declared, by identity.
    std::map<std::uint64_t, mrhiResourceId> lent;
    std::vector<Upload> uploads;
    UploadShare* share = nullptr;
    std::uint64_t given = 0;
    /// Refused for their format or for want of room: every one, so each is
    /// said once, and those not yet asked for.
    std::vector<RefusedTexture> refusedEver;
    std::vector<RefusedTexture> refusedNew;

    /// Notes `refused` to be said, once; whether it was not noted before.
    bool refuseOnce(const RefusedTexture& refused) {
        if (refusedEver.size() >= limits.maximumTextures || std::ranges::contains(refusedEver, refused)) {
            return false;
        }
        refusedEver.push_back(refused);
        refusedNew.push_back(refused);
        return true;
    }

    ~State() {
        if (native == nullptr) {
            return;
        }
        // Maul RHI retires what a frame still uses once the frame is done.
        for (const auto& kTextures : {&held, &coming}) {
            for (const auto& [id, texture] : *kTextures) {
                static_cast<void>(mrhiDestroyTexture(native, texture.texture));
            }
        }
    }

    /// `image`'s texture on the device, nothing of it written; none where
    /// the device refuses it.
    [[nodiscard]] std::optional<Held> made(const std::shared_ptr<const texture::Texture>& image) const {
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
        mrhiTextureId texture{};
        if (mrhiCreateTexture(native, &def, &texture) != mrhi_success) {
            return std::nullopt;
        }
        return Held{.source = image, .texture = texture};
    }

    /// Gives up the new revision coming for `id`, if one is.
    void drop(std::uint64_t id) noexcept {
        if (const auto kComing = coming.find(id); kComing != coming.end()) {
            static_cast<void>(mrhiDestroyTexture(native, kComing->second.texture));
            coming.erase(kComing);
        }
    }

    /// Something waits for a later frame's uploads.
    void defer() noexcept {
        ++statistics.uploadsDeferred;
        share->waits();
    }

    /// Has the frame upload what its share has room for of what is left of
    /// `texture`, or all of it where `always`. Whether that makes it whole.
    bool upload(std::uint64_t id, Held& texture, bool always = false) {
        if (texture.whole()) {
            return true;
        }
        const std::uint64_t kRoom = always ? std::numeric_limits<std::uint64_t>::max() : share->left();
        Upload made{.id = id, .texture = &texture, .pieces = piecesOf(*texture.source, texture.written, kRoom)};
        for (const Piece& kPiece : made.pieces) {
            made.bytes += kPiece.bytes;
            share->take(kPiece.staged);
        }
        const bool kWhole = texture.written + made.bytes == bytesOf(*texture.source);
        if (made.bytes > 0) {
            uploads.push_back(std::move(made));
        }
        if (!kWhole) {
            defer();
        }
        return kWhole;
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
    case texture::Format::R32Float:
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

void DeviceTextures::begin(UploadShare& share) noexcept {
    state_->chosen.clear();
    state_->imported.clear();
    state_->lent.clear();
    state_->uploads.clear();
    state_->share = &share;
    state_->given = share.left();
}

namespace {

/// `DeviceTextures::choose`, whatever is left of the share where `always`.
bool chosenOf(DeviceTextures::State& state,
              std::uint64_t id,
              const std::shared_ptr<const texture::Texture>& image,
              bool always) {
    if (state.chosen.contains(id)) {
        return true;
    }
    if (image == nullptr || image->levels.empty()) {
        return false;
    }
    // A format the device cannot sample is drawn as nothing, and said once.
    if (!state.device->adapter().has_value() || !samples(*state.device->adapter(), image->format)) {
        state.statistics.formatsRefused += state.refuseOnce({.id = id, .format = image->format}) ? 1 : 0;
        return false;
    }
    auto found = state.held.find(id);
    const bool kNewRevision =
        found != state.held.end() && found->second.source != image && sameShape(*found->second.source, *image);
    if (kNewRevision && found->second.whole() && stagedBytesOf(*image) > state.share->left()) {
        // Past what is left of the share: the one held is drawn a frame
        // longer. It was destroyed first, and nothing was drawn: an
        // editor's viewport, streamed a picture a frame, went black
        // whenever a changed glyph atlas took the frame's uploads first.
        Held& held = found->second;
        state.chosen.emplace(id, &held);
        auto coming = state.coming.find(id);
        if (coming == state.coming.end() && stagedBytesOf(*image) <= state.given) {
            state.defer();
            return true;
        }
        // Past the whole of it: uploaded beside the one held, over several
        // frames. A newer revision waits for it, so one that changes every
        // frame is shown too, if not each time.
        if (coming == state.coming.end()) {
            std::optional<Held> made = state.made(image);
            if (!made.has_value()) {
                return true;
            }
            coming = state.coming.emplace(id, *std::move(made)).first;
        }
        if (state.upload(id, coming->second)) {
            // Whole by the end of this frame, which draws the one before:
            // the frame after is still to come.
            ++state.statistics.uploadsDeferred;
        }
        return true;
    }
    // A new revision of the same shape: written into the texture held, as
    // a streamed picture is each frame, rather than a texture made and
    // destroyed for every one. The frames before that draw it read it
    // before the upload writes it, in the device's order. One the texture
    // held is still taking is written whole first.
    if (kNewRevision && (found->second.whole() || found->second.written == 0)) {
        found->second.source = image;
        found->second.written = 0;
        ++state.statistics.texturesRewritten;
    }
    if (found != state.held.end() && found->second.source != image && !kNewRevision) {
        // A reload's new revision of another shape: the old one is retired
        // once the frames that draw it are done.
        static_cast<void>(mrhiDestroyTexture(state.native, found->second.texture));
        state.held.erase(found);
        state.drop(id);
        ++state.statistics.texturesReplaced;
        found = state.held.end();
    }
    if (found == state.held.end()) {
        if (state.held.size() >= state.limits.maximumTextures) {
            static_cast<void>(state.refuseOnce({.id = id, .format = image->format, .noRoom = true}));
            return false;
        }
        std::optional<Held> made = state.made(image);
        if (!made.has_value()) {
            static_cast<void>(state.refuseOnce({.id = id, .format = image->format, .notMade = true}));
            return false;
        }
        found = state.held.emplace(id, *std::move(made)).first;
    }
    if (!state.upload(id, found->second, always)) {
        return false;
    }
    // A revision still coming is of an image given up since.
    state.drop(id);
    state.chosen.emplace(id, &found->second);
    return true;
}

} // namespace

bool DeviceTextures::choose(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) {
    return chosenOf(*state_, id, image, false);
}

bool DeviceTextures::chooseAlways(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) {
    return chosenOf(*state_, id, image, true);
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
    for (Upload& upload : state_->uploads) {
        const auto kChosen = state_->chosen.find(upload.id);
        if (kChosen != state_->chosen.end() && kChosen->second == upload.texture) {
            upload.resource = state_->imported.at(upload.id);
            continue;
        }
        // One uploaded in part is written and not drawn.
        if (const mrhiResult kImported = mrhiImportTexture(state_->native, upload.texture->texture, &upload.resource);
            kImported != mrhi_success) {
            return failed("a texture could not join the frame", kImported);
        }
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
    for (const Upload& kUpload : state_->uploads) {
        resources.push_back(requestKey(kUpload.resource.index1, kUpload.resource.generation));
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

std::shared_ptr<const texture::Texture> DeviceTextures::image(std::uint64_t id) const noexcept {
    const auto kFound = state_->chosen.find(id);
    return kFound != state_->chosen.end() ? kFound->second->source : nullptr;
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
    for (const Upload& kUpload : state_->uploads) {
        const texture::Texture& kSource = *kUpload.texture->source;
        const bool kBlocks = blocks(kSource.format);
        for (const Piece& kPiece : kUpload.pieces) {
            const texture::Level& kLevel = kSource.levels[kPiece.mip];
            const Rows kRows = rowsOf(kSource, kLevel);
            const mrhiTexelLayout kLayout{.offset = 0, .bytesPerRow = kRows.bytes, .rowsPerImage = kPiece.rows};
            // A compressed level's copy covers whole blocks.
            const std::uint32_t kTexels = kBlocks ? 4 : 1;
            const mrhiExtent3d kExtent{.width = kBlocks ? ((kLevel.width + 3) / 4) * 4 : kLevel.width,
                                       .height = kPiece.rows * kTexels,
                                       .depthOrLayers = kPiece.slices};
            // A cube's faces a layer each, a volume's slices its depth.
            const mrhiTextureCopy kPlace{.resource = kUpload.resource,
                                         .mip = kPiece.mip,
                                         .y = kPiece.firstRow * kTexels,
                                         .z = kPiece.face + kPiece.slice};
            if (const mrhiResult kWritten = mrhiPass_WriteTexture(state_->native,
                                                                  kPass,
                                                                  &kPlace,
                                                                  kLevel.bytes.data() + kPiece.offset,
                                                                  kPiece.bytes,
                                                                  &kLayout,
                                                                  &kExtent);
                kWritten != mrhi_success) {
                return failed("a texture's level could not be written", kWritten);
            }
        }
    }
    return {};
}

void DeviceTextures::ended(bool submitted) noexcept {
    State& state = *state_;
    if (submitted) {
        for (const Upload& kUpload : state.uploads) {
            kUpload.texture->written += kUpload.bytes;
            state.statistics.uploadBytes += kUpload.bytes;
            if (!kUpload.texture->whole()) {
                continue;
            }
            ++state.statistics.texturesUploaded;
            // A new revision whole: it takes the place of the one held.
            if (const auto kComing = state.coming.find(kUpload.id);
                kComing != state.coming.end() && &kComing->second == kUpload.texture) {
                Held& held = state.held.at(kUpload.id);
                static_cast<void>(mrhiDestroyTexture(state.native, held.texture));
                held = std::move(kComing->second);
                state.coming.erase(kComing);
                ++state.statistics.texturesReplaced;
            }
        }
    }
    state.uploads.clear();
}

const TextureStatistics& DeviceTextures::statistics() const noexcept {
    return state_->statistics;
}

} // namespace rawframe::render
