#pragma once

// Textures held on the device: each made once from the
// decoded texture a drawer names, and made again when a reload gives it a
// new one; its levels uploaded within the budget the drawer gives the
// frame, and what of a texture would pass it in later frames, the texture
// drawn once it is whole. The canvas's sprites and the scene's materials
// each hold theirs in one of these, a scene's views together in one. Ids of
// the open frame are named as `requestKey` names them.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/render/device.h"
#include "rawframe/render/uploads.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <vector>

namespace rawframe::render {

/// The limit points on what a drawer holds on the device: the textures a frame
/// draws from at the most, for all drawers that share them together, one
/// chosen past them not drawn; and those held beside them.
struct TextureLimits {
    std::size_t maximumTextures = 256;
    std::size_t beside = 0;
};

/// Whether `adapter` samples textures of `format`: BC7 where it takes block
/// compression, ASTC 4x4 and ETC2 RGBA8 where it takes theirs, the
/// uncompressed formats always.
[[nodiscard]] bool samples(const AdapterDescription& adapter, texture::Format format) noexcept;

/// A texture `choose` refused for a format the device does not sample, for
/// want of room among those held, or because the device could not make it,
/// as when its memory is full or a block-compressed one has no whole blocks:
/// the drawer's identity for it, its format, and which. Whoever draws it draws
/// white in its place.
struct RefusedTexture {
    std::uint64_t id = 0;
    texture::Format format = texture::Format::Rgba8;
    bool noRoom = false;
    bool notMade = false;
    friend bool operator==(const RefusedTexture&, const RefusedTexture&) noexcept = default;
};

/// Says each of `refused` that is not among those `said` yet, as `event`, by
/// its identity; the drawer's to call after each frame.
void sayRefused(diagnostics::Emitter& emitter,
                const diagnostics::EventIdentity& event,
                std::span<const RefusedTexture> refused,
                std::set<std::uint64_t>& said);

/// What uploads take of a frame: their writes, each a command, and the bytes
/// staged.
struct UploadTakes {
    std::uint64_t writes = 0;
    std::uint64_t staged = 0;
};

/// What a drawer's identity for a texture is decoded as; none while it is not
/// ready.
using TextureGiven = std::function<std::shared_ptr<const texture::Texture>(std::uint64_t id)>;

struct TextureStatistics {
    std::uint64_t texturesUploaded = 0;
    std::uint64_t uploadBytes = 0;
    /// Times a frame drew without all it asked for, which a later frame
    /// has: what no room was left for, or is only now whole.
    std::uint64_t uploadsDeferred = 0;
    /// Textures made again for a new revision of another shape.
    std::uint64_t texturesReplaced = 0;
    /// Textures written again in place for a new revision of the same
    /// shape: a reload's, or a streamed picture's.
    std::uint64_t texturesRewritten = 0;
    /// Textures refused for a format the device does not sample, each
    /// counted once.
    std::uint64_t formatsRefused = 0;
};

class DeviceTextures {
public:
    /// Holds textures on `device`, which must be ready and must outlive
    /// this.
    [[nodiscard]] static result::Result<std::unique_ptr<DeviceTextures>> create(Device& device,
                                                                                TextureLimits limits = {});

    /// Another drawer in the same frames, which holds its textures together with
    /// this one: what either has there is there for both. What each chooses is
    /// its own, and both name one texture alike.
    [[nodiscard]] std::unique_ptr<DeviceTextures> sharing() const;

    DeviceTextures(const DeviceTextures&) = delete;
    DeviceTextures& operator=(const DeviceTextures&) = delete;
    ~DeviceTextures();

    /// The next frame is to draw from `wanted`, decoded as `given` gives them,
    /// which outlives the frame, and keeps `kept` besides. Those who share say so
    /// before the first of them chooses; one alone need not.
    void plan(std::vector<Wanted> wanted, std::span<const std::uint64_t> kept, const TextureGiven& given);
    /// It draws from none in the next frame: what it drew from last is let go
    /// after all else.
    void rest() noexcept;
    /// As `rest`, with `ids` as what it drew from last.
    void keep(std::span<const std::uint64_t> ids);
    /// Settles the planned frame, once for all who share, and gives what it
    /// lacks its uploads from `share`: the largest first, whoever wants it.
    void settle(UploadShare& share);
    /// Starts choosing what the frame being declared draws from, uploading
    /// within `share`, the drawer's of the frame's uploads, which outlives
    /// the choosing. A texture past what is left of it is uploaded over
    /// several frames, row by row; one past the whole of it that replaces a
    /// texture of its shape is made beside that one, which is drawn until
    /// the new one is whole.
    /// The frame draws from `TextureLimits::maximumTextures` at the most.
    void begin(UploadShare& share) noexcept;
    /// Chooses the texture the drawer names `id`, decoded as `image`: made
    /// on the device if it is not held, or held from another image. Whether
    /// the frame can draw from it: not for no image, a format the device
    /// does not take, one past the textures held, or one deferred.
    bool choose(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image);
    /// The same for one of a few bytes that every frame samples, uploaded
    /// whatever is left of the share.
    bool chooseAlways(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image);
    /// Uploads what the share has room for of a texture that no drawer of the
    /// frame draws from, so it is there when one does: nothing is chosen,
    /// refused or said, and it takes only a place that is free. How many writes
    /// the frame has for it.
    std::size_t prepare(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image);
    /// Makes `places` free for `prepare`, if it can, of those that were not
    /// used for more than `rest` frames, that no resting drawer drew from and
    /// that are not among `named`, in order.
    void makeRoomAhead(std::size_t places, std::span<const std::uint64_t> named, std::uint64_t rest = kFramesAtRest);
    /// How many places are free, and the bytes of the textures held.
    [[nodiscard]] std::size_t places() const noexcept;
    [[nodiscard]] std::uint64_t bytes() const noexcept;
    /// What this frame's uploads take of it, once chosen.
    [[nodiscard]] UploadTakes takes() const noexcept;
    /// Whether the texture `id` is not held, and `image` could be: not one in a
    /// format or of sides that this device never makes.
    [[nodiscard]] bool couldHold(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image) const;
    /// Whether the texture `id` is held whole.
    [[nodiscard]] bool holds(std::uint64_t id) const noexcept;
    /// The textures `choose` refused since this was last asked, for a
    /// format the device does not sample or for want of room, each once:
    /// for the drawer to say which (`sayRefused`).
    [[nodiscard]] std::vector<RefusedTexture> refused();
    /// Whether `choose` refused the texture `id` in the open frame: it is drawn
    /// white, and nothing more of it is waited for.
    [[nodiscard]] bool refusedNow(std::uint64_t id) const noexcept;
    /// Brings every chosen texture into the open frame.
    [[nodiscard]] result::Status import();
    /// Lends the drawer a texture another recorder made in the open frame,
    /// `resource` (a render texture), by the identity the drawer names
    /// it by: chosen and sampled as any held texture is, never uploaded,
    /// until the next `begin`.
    void lend(std::uint64_t id, std::uint64_t resource);

    /// The chosen textures' ids in the open frame, for the passes that
    /// sample them to declare.
    [[nodiscard]] std::vector<std::uint64_t> chosen() const;
    /// Those of them whose levels this frame writes, for the pass `write`
    /// records into to declare as copy destinations.
    [[nodiscard]] std::vector<std::uint64_t> uploading() const;
    /// The chosen texture `id`'s id in the open frame, and whether it is
    /// filtered where nothing else says how it is sampled: one that its author
    /// did not keep exact (`texture::Texture::smooth`). 0 and false for one not
    /// chosen.
    [[nodiscard]] std::uint64_t resource(std::uint64_t id) const noexcept;
    [[nodiscard]] bool smooth(std::uint64_t id) const noexcept;
    /// What the chosen texture `id` is drawn from in the open frame: the
    /// image it was chosen with, or the one before while that one is still
    /// on its way; none for one not chosen.
    [[nodiscard]] std::shared_ptr<const texture::Texture> image(std::uint64_t id) const noexcept;
    /// Whether the chosen texture `id` is a cube, bound as one.
    [[nodiscard]] bool cube(std::uint64_t id) const noexcept;
    /// Whether the chosen texture `id` is a volume, bound as one.
    [[nodiscard]] bool volume(std::uint64_t id) const noexcept;

    /// Writes the levels of those uploading, in the open pass `pass`.
    [[nodiscard]] result::Status write(std::uint64_t pass);
    /// The frame ended: what it uploaded is held uploaded only if it was
    /// submitted.
    void ended(bool submitted) noexcept;

    [[nodiscard]] const TextureStatistics& statistics() const noexcept;

    struct Store;
    struct State;

private:
    explicit DeviceTextures(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::render
