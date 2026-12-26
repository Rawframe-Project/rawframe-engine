#include "rawframe/render/textures.h"

#include "rawframe/render/errors.h"

#include <algorithm>
#include <cstdio>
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

/// Whether no device makes a texture of `image`: a block-compressed one that
/// ends within a block.
bool partOfBlock(const texture::Texture& image) noexcept {
    return blocks(image.format) && (image.levels[0].width % 4 != 0 || image.levels[0].height % 4 != 0);
}

/// Whether `device` may make a texture of `image`, if not now for want of room.
bool canMake(const Device& device, const texture::Texture& image) noexcept {
    return device.adapter().has_value() && samples(*device.adapter(), image.format) && !partOfBlock(image);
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

/// A texture held on the device: the decoded image it was made from, so a
/// reload's new one is seen, and how many of its bytes are there yet, its
/// levels in order, and will be once the open frame is submitted; drawn once
/// all are.
struct Held {
    std::shared_ptr<const texture::Texture> source;
    mrhiTextureId texture{};
    std::uint64_t written = 0;
    std::uint64_t coming = 0;
    /// The last frame that wanted it, or loaded it ahead; the last in which it
    /// had a place among those drawn from; the last in which a drawer chose to
    /// draw from it; and the last that uploaded some of it.
    std::uint64_t used = 0;
    std::uint64_t placed = 0;
    std::uint64_t drawn = 0;
    std::uint64_t uploaded = 0;
    /// The last frame in which a drawer that rests had drawn from it before; and
    /// the last that had uploads for it, and which.
    std::uint64_t kept = 0;
    std::uint64_t granted = 0;
    std::vector<Piece> pieces;

    [[nodiscard]] bool whole() const noexcept {
        return written == bytesOf(*source);
    }
    /// Whether all of it is there for what `frame`, the open one, records from
    /// now on.
    [[nodiscard]] bool there(std::uint64_t frame) const noexcept {
        return (uploaded == frame ? coming : written) == bytesOf(*source);
    }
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

/// The textures held, and those who share them.
struct DeviceTextures::Store {
    Device* device = nullptr;
    mrhiDevice* native = nullptr;
    /// The most that are held, and that a frame draws from.
    std::size_t most = 0;
    std::size_t mostDrawn = 0;
    StoreFrame frame;
    /// What the drawers of a frame want, which frame that is, and what gives
    /// what they lack; and the last frame settled.
    std::vector<Wanted> wanted;
    std::uint64_t wantedIn = 0;
    std::vector<const TextureGiven*> given;
    std::uint64_t settledIn = 0;
    /// Those of the frame settled last that got none of its uploads and are not
    /// on the device: each is made when it gets some, and keeps its place among
    /// those drawn from meanwhile.
    std::vector<std::uint64_t> waiting;
    std::map<std::uint64_t, Held> held;
    /// The new revisions larger than a frame's share, each beside the one
    /// held, which is drawn until this one is whole and takes its place.
    std::map<std::uint64_t, Held> coming;
    std::uint64_t bytes = 0;
    /// How many have a place in the open frame, and which frame that is.
    std::size_t placed = 0;
    std::uint64_t placedIn = 0;
    /// Since which frame one after another lacked a place on the device, and
    /// the last that did.
    std::uint64_t lackingSince = 0;
    std::uint64_t lackedLast = 0;

    ~Store() {
        // Maul RHI retires what a frame still uses once the frame is done.
        for (const auto& kTextures : {&held, &coming}) {
            for (const auto& [id, texture] : *kTextures) {
                static_cast<void>(mrhiDestroyTexture(native, texture.texture));
            }
        }
    }

    /// `image`'s texture on the device, nothing of it written; none where
    /// the device refuses it.
    [[nodiscard]] std::optional<Held> made(const std::shared_ptr<const texture::Texture>& image) {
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
        bytes += bytesOf(*image);
        return Held{.source = image, .texture = texture};
    }

    /// Takes `texture` off the device.
    void destroy(const Held& texture) noexcept {
        static_cast<void>(mrhiDestroyTexture(native, texture.texture));
        bytes -= bytesOf(*texture.source);
    }

    /// Keeps a place in the open frame for `id`, which waits for a later one.
    void waits(std::uint64_t id) {
        waiting.push_back(id);
        openPlaces();
        ++placed;
    }

    void openPlaces() noexcept {
        if (placedIn != frame.now()) {
            placedIn = frame.now();
            placed = 0;
        }
    }

    /// Whether `texture` has a place among those the open frame draws from,
    /// which it takes if there is one.
    bool places(Held& texture, bool always) noexcept {
        openPlaces();
        if (texture.placed == frame.now()) {
            return true;
        }
        if (!always && placed >= mostDrawn) {
            return false;
        }
        ++placed;
        texture.placed = frame.now();
        return true;
    }

    /// Notes that a texture the frame draws from finds no place on the device.
    /// Whether that has gone on for as long as one that is let go takes to be
    /// free.
    bool lacksPlace() noexcept {
        if (lackedLast + 1 < frame.now()) {
            lackingSince = frame.now();
        }
        lackedLast = frame.now();
        return frame.now() - lackingSince > kFramesUntilFree;
    }

    /// Lets those longest not used go until there is `enough`, none that this
    /// frame wants, of what `may` go. The device keeps one while a frame uses it.
    template <typename May, typename Enough> void letGoUntil(May&& may, Enough&& enough) {
        letOldestGo(
            held,
            frame.now(),
            [&](std::uint64_t id, const Held& texture) {
                return texture.used != frame.now() && may(id, texture);
            },
            enough,
            [this](std::map<std::uint64_t, Held>::iterator oldest) {
                destroy(oldest->second);
                drop(oldest->first);
                held.erase(oldest);
            });
    }

    /// Gives up the new revision coming for `id`, if one is.
    void drop(std::uint64_t id) noexcept {
        if (const auto kComing = coming.find(id); kComing != coming.end()) {
            destroy(kComing->second);
            coming.erase(kComing);
        }
    }
};

/// What one drawer has of them in a frame.
struct DeviceTextures::State {
    std::shared_ptr<Store> store;
    TextureLimits limits;
    TextureStatistics statistics;
    /// The store's frame it is in, and whether it has planned what comes next.
    std::uint64_t frame = 0;
    bool planned = false;
    /// What it is to draw from, or did last.
    std::vector<std::uint64_t> wanted;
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
    /// Those of the frame being declared, by identity, however many.
    std::set<std::uint64_t> refusedNow;

    /// Notes `refused` to be said, once; whether it was not noted before.
    bool refuseOnce(const RefusedTexture& refused) {
        refusedNow.insert(refused.id);
        if (refusedEver.size() >= limits.maximumTextures || std::ranges::contains(refusedEver, refused)) {
            return false;
        }
        refusedEver.push_back(refused);
        refusedNew.push_back(refused);
        return true;
    }

    /// Draws from `texture` in the frame.
    void draw(std::uint64_t id, Held& texture) {
        texture.drawn = frame;
        chosen.emplace(id, &texture);
    }

    /// Something waits for a later frame's uploads.
    void defer() noexcept {
        ++statistics.uploadsDeferred;
        share->waits();
    }

    /// Has the frame upload what `room` holds of what is left of `texture`,
    /// unless another drawer does already. How many writes that is.
    std::size_t uploadInto(std::uint64_t id, Held& texture, std::uint64_t room) {
        if (texture.uploaded == frame || texture.whole()) {
            return 0;
        }
        // What the frame was settled with is taken from its share already.
        const bool kGranted = texture.granted == frame;
        Upload made{.id = id,
                    .texture = &texture,
                    .pieces = kGranted ? std::exchange(texture.pieces, {})
                                       : piecesOf(*texture.source, texture.written, room)};
        for (const Piece& kPiece : made.pieces) {
            made.bytes += kPiece.bytes;
            if (!kGranted) {
                share->take(kPiece.staged);
            }
        }
        if (made.bytes == 0) {
            return 0;
        }
        texture.uploaded = frame;
        texture.coming = texture.written + made.bytes;
        uploads.push_back(std::move(made));
        return uploads.back().pieces.size();
    }

    /// Has the frame upload what its share has room for of what is left of
    /// `texture`, or all of it where `always`. Whether that makes it whole.
    bool upload(std::uint64_t id, Held& texture, bool always = false) {
        uploadInto(id, texture, always ? std::numeric_limits<std::uint64_t>::max() : share->left());
        if (!texture.there(frame)) {
            defer();
            return false;
        }
        return true;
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

DeviceTextures::~DeviceTextures() {
    // A frame dropped before it was settled still names what this one gave.
    if (state_ != nullptr && state_->store != nullptr) {
        state_->store->given.clear();
    }
}

result::Result<std::unique_ptr<DeviceTextures>> DeviceTextures::create(Device& device, TextureLimits limits) {
    if (device.native() == nullptr) {
        return refuse(result::ErrorClass::FailedPrecondition, RenderError::State, "textures need a ready device");
    }
    auto state = std::make_unique<State>();
    state->store = std::make_shared<Store>();
    state->store->device = &device;
    state->store->native = device.native();
    state->store->most = limits.maximumTextures + limits.beside;
    state->store->mostDrawn = limits.maximumTextures;
    state->limits = limits;
    return std::unique_ptr<DeviceTextures>{new DeviceTextures{std::move(state)}};
}

std::unique_ptr<DeviceTextures> DeviceTextures::sharing() const {
    auto state = std::make_unique<State>();
    state->store = state_->store;
    state->limits = state_->limits;
    return std::unique_ptr<DeviceTextures>{new DeviceTextures{std::move(state)}};
}

namespace {

constexpr auto kAnyMay = [](std::uint64_t, const Held&) {
    return true;
};

} // namespace

void DeviceTextures::plan(std::vector<Wanted> wanted, std::span<const std::uint64_t> kept, const TextureGiven& given) {
    Store& store = *state_->store;
    store.frame.join(state_->frame);
    state_->planned = true;
    if (std::exchange(store.wantedIn, state_->frame) != state_->frame) {
        store.wanted.clear();
        store.given.clear();
    }
    state_->wanted.assign(kept.begin(), kept.end());
    for (const Wanted& kEach : wanted) {
        state_->wanted.push_back(kEach.id);
    }
    for (const std::uint64_t kId : state_->wanted) {
        if (const auto kFound = store.held.find(kId); kFound != store.held.end()) {
            kFound->second.used = state_->frame;
        }
    }
    store.wanted.insert(store.wanted.end(), wanted.begin(), wanted.end());
    store.given.push_back(&given);
}

void DeviceTextures::rest() noexcept {
    Store& store = *state_->store;
    store.frame.join(state_->frame);
    state_->planned = true;
    for (const std::uint64_t kId : state_->wanted) {
        if (const auto kFound = store.held.find(kId); kFound != store.held.end()) {
            kFound->second.kept = state_->frame;
        }
    }
}

void DeviceTextures::keep(std::span<const std::uint64_t> ids) {
    state_->wanted.assign(ids.begin(), ids.end());
    rest();
}

void DeviceTextures::settle(UploadShare& share) {
    Store& store = *state_->store;
    const std::uint64_t kNow = store.frame.now();
    if (std::exchange(store.settledIn, kNow) == kNow) {
        return;
    }
    if (store.wantedIn != kNow) {
        store.wanted.clear();
        store.given.clear();
    }
    const std::vector<Wanted> kRanked = ranked(std::move(store.wanted), [&](std::uint64_t id) {
        const auto kFound = store.held.find(id);
        return kFound != store.held.end() && kFound->second.there(kNow);
    });
    store.wanted.clear();
    store.waiting.clear();
    // Who is drawn from, and what of that is new; then room for all of it at
    // once.
    std::vector<std::pair<std::uint64_t, std::shared_ptr<const texture::Texture>>> lacking;
    std::size_t fresh = 0;
    std::size_t drawn = 0;
    for (const Wanted& kEach : kRanked) {
        if (drawn >= store.mostDrawn) {
            break;
        }
        if (const auto kFound = store.held.find(kEach.id); kFound != store.held.end()) {
            ++drawn;
            static_cast<void>(store.places(kFound->second, false));
            if (!kFound->second.there(kNow)) {
                lacking.emplace_back(kEach.id, nullptr);
            }
            continue;
        }
        std::shared_ptr<const texture::Texture> image;
        for (auto given = store.given.begin(); given != store.given.end() && image == nullptr; ++given) {
            image = **given ? (**given)(kEach.id) : nullptr;
        }
        if (image != nullptr && !image->levels.empty() && canMake(*store.device, *image)) {
            ++drawn;
            ++fresh;
            lacking.emplace_back(kEach.id, std::move(image));
        }
    }
    store.given.clear();
    store.letGoUntil(kAnyMay, [&] {
        return fresh <= places();
    });
    for (const auto& [id, image] : lacking) {
        auto found = store.held.find(id);
        std::vector<Piece> pieces = image != nullptr
                                        ? piecesOf(*image, 0, share.left())
                                        : piecesOf(*found->second.source, found->second.written, share.left());
        if (image != nullptr) {
            if (pieces.empty()) {
                store.waits(id);
                continue;
            }
            std::optional<Held> made = places() > 0 ? store.made(image) : std::nullopt;
            if (!made.has_value()) {
                continue;
            }
            found = store.held.emplace(id, *std::move(made)).first;
            found->second.used = kNow;
            static_cast<void>(store.places(found->second, false));
        }
        found->second.granted = kNow;
        for (const Piece& kPiece : pieces) {
            share.take(kPiece.staged);
        }
        found->second.pieces = std::move(pieces);
    }
}

void DeviceTextures::begin(UploadShare& share) noexcept {
    if (!std::exchange(state_->planned, false)) {
        state_->store->frame.join(state_->frame);
    }
    state_->chosen.clear();
    state_->imported.clear();
    state_->lent.clear();
    state_->uploads.clear();
    state_->refusedNow.clear();
    state_->share = &share;
    state_->given = share.left();
}

void DeviceTextures::makeRoomAhead(std::size_t places, std::span<const std::uint64_t> named, std::uint64_t rest) {
    state_->store->letGoUntil(
        [&](std::uint64_t id, const Held& texture) {
            return texture.used + rest < state_->frame && texture.kept != state_->frame &&
                   !std::ranges::binary_search(named, id);
        },
        [&] {
            return places <= this->places();
        });
}

std::size_t DeviceTextures::places() const noexcept {
    return state_->store->most - std::min(state_->store->most, state_->store->held.size());
}

std::uint64_t DeviceTextures::bytes() const noexcept {
    return state_->store->bytes;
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
    DeviceTextures::Store& store = *state.store;
    if (image == nullptr || image->levels.empty()) {
        return false;
    }
    // A format the device cannot sample is drawn as nothing, and said once.
    if (!store.device->adapter().has_value() || !samples(*store.device->adapter(), image->format)) {
        state.statistics.formatsRefused += state.refuseOnce({.id = id, .format = image->format}) ? 1 : 0;
        return false;
    }
    if (partOfBlock(*image)) {
        static_cast<void>(state.refuseOnce({.id = id, .format = image->format, .notMade = true}));
        return false;
    }
    const auto kPast = [&] {
        static_cast<void>(state.refuseOnce({.id = id, .format = image->format, .noRoom = true}));
        return false;
    };
    auto found = store.held.find(id);
    if (found != store.held.end()) {
        // Before any of the ways out below: one that is chosen keeps its place
        // for the rest of the frame.
        found->second.used = state.frame;
    }
    const bool kNewRevision =
        found != store.held.end() && found->second.source != image && sameShape(*found->second.source, *image);
    if (kNewRevision && found->second.whole() && stagedBytesOf(*image) > state.share->left()) {
        // Past what is left of the share: the one held is drawn a frame
        // longer. It was destroyed first, and nothing was drawn: an
        // editor's viewport, streamed a picture a frame, went black
        // whenever a changed glyph atlas took the frame's uploads first.
        Held& held = found->second;
        if (!store.places(held, always)) {
            return kPast();
        }
        state.draw(id, held);
        auto coming = store.coming.find(id);
        if (coming == store.coming.end() && stagedBytesOf(*image) <= state.given) {
            state.defer();
            return true;
        }
        // Past the whole of it: uploaded beside the one held, over several
        // frames. A newer revision waits for it, so one that changes every
        // frame is shown too, if not each time.
        if (coming == store.coming.end()) {
            std::optional<Held> made = store.made(image);
            if (!made.has_value()) {
                return true;
            }
            coming = store.coming.emplace(id, *std::move(made)).first;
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
    std::uint64_t placed = 0;
    if (found != store.held.end() && found->second.source != image && !kNewRevision) {
        // One that a drawer of this frame draws from or writes stays for the
        // frame. That it is wanted, or has a place, does not hold it.
        if (found->second.drawn == state.frame || found->second.uploaded == state.frame) {
            state.defer();
            if (!found->second.there(state.frame)) {
                return false;
            }
            state.draw(id, found->second);
            return true;
        }
        // A reload's new revision of another shape: the old one is retired
        // once the frames that draw it are done, and its place is the new one's.
        placed = found->second.placed;
        store.destroy(found->second);
        store.held.erase(found);
        store.drop(id);
        ++state.statistics.texturesReplaced;
        found = store.held.end();
    }
    // One that gets none of this frame's uploads is made when it does: the
    // memory for all that a view lacks would hold a frame up.
    if (found == store.held.end() && placed == 0 && !always &&
        ((store.settledIn == state.frame && std::ranges::contains(store.waiting, id)) ||
         piecesOf(*image, 0, state.share->left()).empty())) {
        state.defer();
        return false;
    }
    if (found == store.held.end()) {
        store.letGoUntil(kAnyMay, [&] {
            return store.held.size() < store.most;
        });
        if (store.held.size() >= store.most) {
            return kPast();
        }
        std::optional<Held> made = store.made(image);
        if (!made.has_value()) {
            // The drawer may let go of others for it, whose places are free
            // some frames later.
            if (store.lacksPlace()) {
                static_cast<void>(state.refuseOnce({.id = id, .format = image->format, .notMade = true}));
            } else {
                state.defer();
            }
            return false;
        }
        found = store.held.emplace(id, *std::move(made)).first;
        found->second.placed = placed;
    }
    found->second.used = state.frame;
    if (!store.places(found->second, always)) {
        return kPast();
    }
    if (!state.upload(id, found->second, always)) {
        return false;
    }
    // A revision still coming is of an image given up since, unless a drawer
    // that chose before this one writes it in this frame.
    if (const auto kComing = store.coming.find(id);
        kComing != store.coming.end() && kComing->second.uploaded != state.frame) {
        store.drop(id);
    }
    state.draw(id, found->second);
    return true;
}

} // namespace

bool DeviceTextures::choose(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) {
    return chosenOf(*state_, id, image, false);
}

bool DeviceTextures::chooseAlways(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) {
    return chosenOf(*state_, id, image, true);
}

std::size_t DeviceTextures::prepare(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) {
    Store& store = *state_->store;
    if (image == nullptr || image->levels.empty() || !canMake(*store.device, *image)) {
        return 0;
    }
    auto found = store.held.find(id);
    if (found == store.held.end()) {
        std::optional<Held> made = places() > 0 ? store.made(image) : std::nullopt;
        if (!made.has_value()) {
            return 0;
        }
        found = store.held.emplace(id, *std::move(made)).first;
    }
    // One this frame uses has all it can of it, and one of another image is
    // `choose`'s to replace.
    if (found->second.source != image || found->second.used == state_->frame) {
        return 0;
    }
    const std::size_t kWrites = state_->uploadInto(id, found->second, state_->share->left());
    found->second.used = kWrites > 0 ? state_->frame : found->second.used;
    return kWrites;
}

bool DeviceTextures::couldHold(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) const {
    const Store& store = *state_->store;
    return !store.held.contains(id) && image != nullptr && !image->levels.empty() && canMake(*store.device, *image);
}

bool DeviceTextures::holds(std::uint64_t id) const noexcept {
    const auto kFound = state_->store->held.find(id);
    return kFound != state_->store->held.end() && kFound->second.there(state_->store->frame.now());
}

result::Status DeviceTextures::import() {
    for (const auto& [id, texture] : state_->chosen) {
        mrhiResourceId resource{};
        if (const mrhiResult kImported = mrhiImportTexture(state_->store->native, texture->texture, &resource);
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
        if (const mrhiResult kImported =
                mrhiImportTexture(state_->store->native, upload.texture->texture, &upload.resource);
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

bool DeviceTextures::refusedNow(std::uint64_t id) const noexcept {
    return state_->refusedNow.contains(id);
}

std::vector<RefusedTexture> DeviceTextures::refused() {
    return std::exchange(state_->refusedNew, {});
}

void sayRefused(diagnostics::Emitter& emitter,
                const diagnostics::EventIdentity& event,
                std::span<const RefusedTexture> refused,
                std::set<std::uint64_t>& said) {
    for (const RefusedTexture& kRefused : refused) {
        if (!said.insert(kRefused.id).second) {
            continue;
        }
        char id[17];
        std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(kRefused.id));
        emitter.log(
            diagnostics::Severity::Error,
            event,
            kRefused.noRoom ? "more textures are drawn than are held at once: this one is drawn as white"
            : kRefused.notMade
                ? "the graphics device could not make a texture, so it is drawn as white: its memory may be full, or "
                  "the texture is compressed in blocks and its sides are no multiples of four"
                : "a texture's format is one this device cannot sample, so it is drawn as white: cook it for this "
                  "target",
            {diagnostics::field("texture", std::string_view{id}),
             diagnostics::field("format", texture::nameOf(kRefused.format))});
    }
}

bool DeviceTextures::smooth(std::uint64_t id) const noexcept {
    const auto kFound = state_->chosen.find(id);
    if (kFound == state_->chosen.end()) {
        return false;
    }
    const texture::Texture& kSource = *kFound->second->source;
    return kSource.smooth || blocks(kSource.format);
}

namespace {

result::Status writeAll(mrhiDevice* native, const std::vector<Upload>& uploads, std::uint64_t pass) {
    const mrhiPassId kPass{.index1 = static_cast<std::uint32_t>(pass >> 32U),
                           .generation = static_cast<std::uint32_t>(pass)};
    for (const Upload& kUpload : uploads) {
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
            if (const mrhiResult kWritten = mrhiPass_WriteTexture(
                    native, kPass, &kPlace, kLevel.bytes.data() + kPiece.offset, kPiece.bytes, &kLayout, &kExtent);
                kWritten != mrhi_success) {
                return failed("a texture's level could not be written", kWritten);
            }
        }
    }
    return {};
}

} // namespace

result::Status DeviceTextures::write(std::uint64_t pass) {
    return writeAll(state_->store->native, state_->uploads, pass);
}

UploadTakes DeviceTextures::takes() const noexcept {
    UploadTakes takes;
    for (const Upload& kUpload : state_->uploads) {
        takes.writes += kUpload.pieces.size();
        for (const Piece& kPiece : kUpload.pieces) {
            takes.staged += kPiece.staged;
        }
    }
    return takes;
}

void DeviceTextures::ended(bool submitted) noexcept {
    State& state = *state_;
    Store& store = *state.store;
    store.frame.end();
    for (const Upload& kUpload : state.uploads) {
        kUpload.texture->uploaded = 0;
    }
    if (submitted) {
        for (const Upload& kUpload : state.uploads) {
            kUpload.texture->written += kUpload.bytes;
            state.statistics.uploadBytes += kUpload.bytes;
            if (!kUpload.texture->whole()) {
                continue;
            }
            ++state.statistics.texturesUploaded;
            // A new revision whole: it takes the place of the one held.
            if (const auto kComing = store.coming.find(kUpload.id);
                kComing != store.coming.end() && &kComing->second == kUpload.texture) {
                Held& held = store.held.at(kUpload.id);
                store.destroy(held);
                held = std::move(kComing->second);
                held.used = state.frame;
                store.coming.erase(kComing);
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
