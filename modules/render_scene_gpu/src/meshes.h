#pragma once

#include "rawframe/mesh/mesh.h"
#include "rawframe/render/textures.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/result/result.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What of a mesh lies on the device: its vertices' positions, the rest of
/// what every vertex has, a skinned one's influences, its indices, and the
/// color and values of one that has any.
enum class Stream : std::uint8_t {
    Positions,
    Shading,
    Influences,
    Indices,
    Paint
};
inline constexpr std::size_t kStreams = 5;

/// The buffers they lie in: the first three in one, since a frame declares
/// each buffer in every pass that reads it.
inline constexpr std::array<std::size_t, kStreams> kBufferOf = {0, 0, 0, 1, 2};
inline constexpr std::size_t kMeshBuffers = 3;

/// A stream's buffer in the open frame, and where in it the stream begins.
struct StreamAt {
    mrhiResourceId buffer{};
    std::uint64_t offset = 0;
};

/// A mesh held on the device: the mesh it was made from, and how many of
/// its streams' bytes are there yet, one stream after another; drawn once
/// all are.
struct HeldMesh {
    std::shared_ptr<const mesh::Mesh> source;
    /// None for what the mesh has not.
    std::array<mrhiBufferId, kMeshBuffers> buffers{};
    /// Where each stream begins in its buffer, and its bytes.
    std::array<std::uint64_t, kStreams> offsets{};
    std::array<std::uint64_t, kStreams> sizes{};
    /// Its color and values as the device takes them, while they go there.
    std::vector<std::uint32_t> paint;
    std::uint64_t written = 0;
    /// The last frame that drew it, or loaded it ahead, and the last that
    /// asked for it.
    std::uint64_t used = 0;
    std::uint64_t asked = 0;
    /// Whether a frame has asked for it, not only what is loaded ahead.
    bool wanted = false;

    [[nodiscard]] bool has(Stream stream) const noexcept {
        return sizes.at(static_cast<std::size_t>(stream)) != 0;
    }
};

/// The bytes of a mesh one frame uploads, from one to before another.
struct MeshUpload {
    HeldMesh* mesh = nullptr;
    std::uint64_t from = 0;
    std::uint64_t to = 0;
};

/// A chosen mesh's buffers in the open frame.
struct FrameMesh {
    std::array<mrhiResourceId, kMeshBuffers> buffers{};
    std::array<std::uint64_t, kStreams> offsets{};

    [[nodiscard]] StreamAt at(Stream stream) const noexcept {
        const auto kAt = static_cast<std::size_t>(stream);
        return {.buffer = buffers.at(kBufferOf.at(kAt)), .offset = offsets.at(kAt)};
    }
};

/// Where the scene's table and the shadow's hold a mesh's color and values.
inline constexpr std::uint32_t kPaintSlot = 29;

/// Vertices a draw reads in its mesh's place: a buffer of the frame's, and
/// where in it their positions and their shading begin.
struct VerticesAt {
    mrhiResourceId buffer{};
    std::uint64_t positions = 0;
    std::uint64_t shading = 0;
};

/// The meshes held on the device: each made once from the mesh the
/// first draw naming it gives, its streams uploaded within the
/// scene's share of a frame's; one that would pass it has what is left of it,
/// and the rest in later frames, and is drawn once it is whole. Where there
/// is no room for another, the one longest not used goes, never one this
/// frame draws.
class DeviceMeshes {
public:
    /// Draws `most` at the most a frame, and holds as many.
    DeviceMeshes(mrhiDevice* native, std::size_t most) noexcept;
    DeviceMeshes(const DeviceMeshes&) = delete;
    DeviceMeshes& operator=(const DeviceMeshes&) = delete;
    ~DeviceMeshes();

    /// Holds `beside` more than it draws from now on, letting go of those
    /// longest not used, but none of the frame before; before `begin`. For none
    /// beside, all that was only loaded ahead goes, whatever the count.
    void keep(std::size_t beside, RendererStatistics& statistics);
    /// Starts choosing what the frame being declared draws, uploading
    /// within `share`, which outlives the choosing, where `buffers` more may
    /// be held.
    void begin(render::UploadShare& share, std::size_t buffers) noexcept;
    /// The frame is to draw `ids`, each once: those held keep their places,
    /// and those longest not used go for the others, all at once.
    void expect(std::span<const std::uint64_t> ids, const MeshSource& given, RendererStatistics& statistics);
    /// The mesh `id` for the frame, made from what `given` gives if it is
    /// not held; none while the frame cannot draw it.
    const HeldMesh* choose(std::uint64_t id, const MeshSource& given, RendererStatistics& statistics);
    /// Uploads what `share` has room for of a mesh the frame does not draw, so
    /// it is there when one does, and takes only a place that is free. How many
    /// buffers join the frame for it.
    std::size_t prepare(std::uint64_t id, const MeshSource& given, render::UploadShare& share);
    /// Makes `places` free for `prepare`, if it can, of those that were not
    /// used for some seconds and are not among `named`, in order.
    void makeRoomAhead(std::size_t places, std::span<const std::uint64_t> named, RendererStatistics& statistics);
    /// How many places are free, and how many buffers those held have.
    [[nodiscard]] std::size_t places() const noexcept {
        return most_ + beside_ - std::min(most_ + beside_, held_.size());
    }
    [[nodiscard]] std::size_t buffers() const noexcept {
        return buffersHeld_;
    }
    /// Whether the mesh `id` is held whole.
    [[nodiscard]] bool holds(std::uint64_t id) const noexcept;
    /// How many the frame being declared draws.
    [[nodiscard]] std::size_t chosen() const noexcept {
        return chosen_.size();
    }
    /// The meshes the frame being declared draws past the room there is.
    [[nodiscard]] const std::set<std::uint64_t>& past() const noexcept {
        return past_;
    }
    /// Brings every chosen mesh into the open frame, and adds what the
    /// upload pass writes of them to `writes` and what drawing reads to
    /// `reads`.
    result::Status import(std::vector<mrhiAccess>& writes, std::vector<mrhiAccess>& reads);

    /// Writes those uploading, in the upload pass.
    result::Status write(mrhiPassId upload) const;
    /// The same for what `prepare` began, in a pass of its own: what it writes,
    /// how many writes that is and what they take of the frame's uploads; and
    /// the writing, or that there was no room for it after all.
    result::Status importAhead(std::vector<mrhiAccess>& writes);
    [[nodiscard]] render::UploadTakes aheadTakes() const noexcept;
    result::Status writeAhead(mrhiPassId upload) const;
    void endedAhead(bool submitted, RendererStatistics& statistics) noexcept;
    /// A chosen mesh's buffers in the open frame, once imported.
    [[nodiscard]] const FrameMesh& frameMeshOf(const HeldMesh& mesh) const;
    /// Sets a chosen mesh's vertices and indices to draw from in `pass`;
    /// `posed`'s vertices in place of its own, where it is skinned.
    result::Status bind(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> posed = std::nullopt) const;
    /// Sets where a pass's draws of `mesh` read their vertices as they were
    /// the frame before, which the scene's models are drawn with:
    /// `before` where its model was posed then, its own otherwise.
    result::Status bindBefore(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> before) const;

    /// Puts what the vertex stage reads `mesh`'s color and values from into
    /// `binding`, one buffer that says there are none for every mesh with
    /// neither; whether that is another than was there.
    bool bindPaint(const HeldMesh& mesh, mrhiBinding& binding) const;

    /// The frame ended: what it uploaded counts only if it was submitted.
    void ended(bool submitted, RendererStatistics& statistics) noexcept;

private:
    /// Lets those longest not used go until there is `enough`, none that this
    /// frame draws, of what `may` go.
    template <typename May, typename Enough>
    void letGoUntil(May&& may, Enough&& enough, RendererStatistics& statistics);
    /// `source` held, nothing of it written; none where the device has no
    /// buffers for it.
    HeldMesh* made(std::uint64_t id, std::shared_ptr<const mesh::Mesh> source);
    /// Has the frame upload what `share` has room for of what is left of
    /// `mesh`, among `uploads`. How many bytes that is.
    std::uint64_t upload(HeldMesh& mesh, render::UploadShare& share, std::vector<MeshUpload>& uploads);
    result::Status writeAll(mrhiPassId upload, const std::vector<MeshUpload>& uploads) const;
    static void written(const std::vector<MeshUpload>& uploads, RendererStatistics& statistics) noexcept;
    /// Brings `mesh`'s buffers into the open frame.
    result::Result<FrameMesh> imported(const HeldMesh& mesh) const;

    mrhiDevice* native_ = nullptr;
    /// The most a frame draws, and that are held beside them.
    std::size_t most_ = 0;
    std::size_t beside_ = 0;
    /// Since which frame one after another lacked a buffer on the device, and
    /// the last that did.
    std::uint64_t lackingSince_ = 0;
    std::uint64_t lackedLast_ = 0;
    std::map<std::uint64_t, HeldMesh> held_;
    std::size_t buffersHeld_ = 0;
    std::map<std::uint64_t, HeldMesh*> chosen_;
    std::vector<MeshUpload> uploads_;
    std::vector<MeshUpload> ahead_;
    std::map<const HeldMesh*, FrameMesh> imported_;
    /// What a mesh with no color and no values is drawn with: a buffer that
    /// says so, written with the first mesh.
    mrhiBufferId bare_{};
    mrhiResourceId bareResource_{};
    bool bareWritten_ = false;
    render::UploadShare* share_ = nullptr;
    std::uint64_t frame_ = 0;
    std::set<std::uint64_t> past_;
    /// How many meshes the frame may draw still, and how many buffers may be
    /// made still.
    std::size_t meshesLeft_ = 0;
    std::size_t buffersLeft_ = 0;
};

} // namespace rawframe::render_scene_gpu
