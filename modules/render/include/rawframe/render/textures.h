#pragma once

// Textures held on the device: each made once from the
// decoded texture a drawer names, and made again when a reload gives it a
// new one; its levels uploaded within the budget the drawer gives the
// frame, and what of a texture would pass it in later frames, the texture
// drawn once it is whole. The canvas's sprites and the scene's materials
// each hold theirs in one of these. Ids of the open frame are named as
// `requestKey` names them.

#include "rawframe/render/device.h"
#include "rawframe/render/uploads.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::render {

/// The limit point on what a drawer holds on the device: the
/// textures held at once; one chosen past them is not drawn.
struct TextureLimits {
    std::size_t maximumTextures = 256;
};

/// Whether `adapter` samples textures of `format`: BC7 where it takes block
/// compression, ASTC 4x4 and ETC2 RGBA8 where it takes theirs, the
/// uncompressed formats always.
[[nodiscard]] bool samples(const AdapterDescription& adapter, texture::Format format) noexcept;

/// A texture `choose` refused for a format the device does not sample, for
/// want of room among those held, or because the device could not make it,
/// as when its memory is full: the drawer's identity for it, its format,
/// and which.
struct RefusedTexture {
    std::uint64_t id = 0;
    texture::Format format = texture::Format::Rgba8;
    bool noRoom = false;
    bool notMade = false;
    friend bool operator==(const RefusedTexture&, const RefusedTexture&) noexcept = default;
};

/// What uploads take of a frame: their writes, each a command, and the bytes
/// staged.
struct UploadTakes {
    std::uint64_t writes = 0;
    std::uint64_t staged = 0;
};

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

    DeviceTextures(const DeviceTextures&) = delete;
    DeviceTextures& operator=(const DeviceTextures&) = delete;
    ~DeviceTextures();

    /// Starts choosing what the frame being declared draws from, uploading
    /// within `share`, the drawer's of the frame's uploads, which outlives
    /// the choosing. A texture past what is left of it is uploaded over
    /// several frames, row by row; one past the whole of it that replaces a
    /// texture of its shape is made beside that one, which is drawn until
    /// the new one is whole.
    /// The frame draws from `TextureLimits::maximumTextures` at the most.
    void begin(UploadShare& share) noexcept;
    /// Holds `most` at the most from now on, `TextureLimits::maximumTextures`
    /// before, letting go of those longest not used; before `begin`.
    void keep(std::size_t most);
    /// Lets go of all that `prepare` made and no frame has asked for; before
    /// `begin`.
    void dropAhead();
    /// The frame is to draw from `ids`, each once: those held keep their
    /// places, and those longest not used go for the others, all at once.
    /// Without it one goes for each that finds no place.
    void expect(std::span<const std::uint64_t> ids);
    /// Chooses the texture the drawer names `id`, decoded as `image`: made
    /// on the device if it is not held, or held from another image. Whether
    /// the frame can draw from it: not for no image, a format the device
    /// does not take, one past the textures held, or one deferred.
    bool choose(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image);
    /// The same for one of a few bytes that every frame samples, uploaded
    /// whatever is left of the share.
    bool chooseAlways(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image);
    /// Uploads what `share` has room for of a texture the frame does not draw
    /// from, so it is there when one does: nothing is chosen, refused or said,
    /// and it takes only a place that is free. How many writes the frame has
    /// for it.
    std::size_t prepare(std::uint64_t id, const std::shared_ptr<const texture::Texture>& image, UploadShare& share);
    /// Makes `places` free for `prepare`, if it can, of those that were not
    /// used for some seconds and are not among `named`, in order.
    void makeRoomAhead(std::size_t places, std::span<const std::uint64_t> named);
    /// How many places are free, and how many textures are held.
    [[nodiscard]] std::size_t places() const noexcept;
    [[nodiscard]] std::size_t count() const noexcept;
    /// What `prepare` began, in a pass of its own: brought into the open frame,
    /// what writing it takes, the writing, and the frame's end.
    [[nodiscard]] result::Result<std::vector<std::uint64_t>> importAhead();
    [[nodiscard]] UploadTakes aheadTakes() const noexcept;
    [[nodiscard]] result::Status writeAhead(std::uint64_t pass);
    void endedAhead(bool submitted) noexcept;
    /// Whether the texture `id` is held whole.
    [[nodiscard]] bool holds(std::uint64_t id) const noexcept;
    /// The textures `choose` refused since this was last asked, for a
    /// format the device does not sample or for want of room, each once:
    /// drawn as nothing, never as garbage, for the drawer to say which.
    [[nodiscard]] std::vector<RefusedTexture> refused();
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
    /// The chosen texture `id`'s id in the open frame, and whether its
    /// levels are block-compressed; 0 and false for one not chosen.
    [[nodiscard]] std::uint64_t resource(std::uint64_t id) const noexcept;
    [[nodiscard]] bool compressed(std::uint64_t id) const noexcept;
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

    struct State;

private:
    explicit DeviceTextures(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::render
