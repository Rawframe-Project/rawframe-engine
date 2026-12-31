#pragma once

#include "mesh_blocks.h"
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

/// What each lies among (`MeshBlocks`).
inline constexpr std::array<Kept, kStreams> kKeptAs = {
    Kept::Vertices, Kept::Vertices, Kept::Words, Kept::Indices, Kept::Words};

/// A stream's buffer in the open frame, and where in it the stream begins.
struct StreamAt {
    mrhiResourceId buffer{};
    std::uint64_t offset = 0;
};

/// A mesh held on the device: which it is, and how many of
/// its streams' bytes are there yet, one stream after another, and will be once
/// the open frame is submitted; drawn once all are.
struct HeldMesh {
    std::uint64_t id = 0;
    /// Until all of it is there.
    std::shared_ptr<const mesh::Mesh> source;
    /// Its parts, for as long as it is held.
    std::vector<mesh::Part> parts;
    std::uint32_t vertices = 0;
    /// Without the coarser pieces'.
    std::uint32_t indexCount = 0;
    std::uint32_t joints = 0;
    /// Its places in the blocks of each kind, none for what the mesh has not.
    std::array<MeshPlace, kKept> places{};
    /// Where each stream begins in its block, and its bytes.
    std::array<std::uint64_t, kStreams> offsets{};
    std::array<std::uint64_t, kStreams> sizes{};
    /// The indices of one with coarser pieces, its own and then theirs; and its
    /// color and values as the device takes them: both while they go there.
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> paint;
    std::uint64_t written = 0;
    std::uint64_t coming = 0;
    /// How many of them the frame `granted` in has the uploads for.
    std::uint64_t until = 0;
    /// The last frame that wanted it, or loaded it ahead; the last in which a
    /// view that rests had drawn it before; the last that had uploads for it,
    /// and the last that uploaded some of it.
    std::uint64_t used = 0;
    std::uint64_t kept = 0;
    std::uint64_t granted = 0;
    std::uint64_t uploaded = 0;

    [[nodiscard]] bool has(Stream stream) const noexcept {
        return sizes.at(static_cast<std::size_t>(stream)) != 0;
    }
    /// The first of its indices in their block.
    [[nodiscard]] std::uint32_t firstIndex() const noexcept {
        return static_cast<std::uint32_t>(places[static_cast<std::size_t>(Kept::Indices)].first * kUnitElements);
    }
    /// What a draw adds to them, its vertices bound from their block's start:
    /// nought for one with color or values, which is bound where it lies, since
    /// its shader finds these by the vertex's number in the mesh, and what a draw
    /// adds is counted in that number.
    [[nodiscard]] std::uint32_t firstVertex() const noexcept {
        return has(Stream::Paint)
                   ? 0
                   : static_cast<std::uint32_t>(places[static_cast<std::size_t>(Kept::Vertices)].first * kUnitElements);
    }
};

/// The bytes of a mesh one frame uploads, from one to before another.
struct MeshUpload {
    HeldMesh* mesh = nullptr;
    std::uint64_t from = 0;
    std::uint64_t to = 0;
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

/// What a pass's draws read last, which is not bound again for the next; and
/// what that one adds to each index.
struct BoundMesh {
    std::optional<VerticesAt> vertices;
    std::optional<StreamAt> before;
    std::optional<mrhiResourceId> indices;
    std::uint32_t firstVertex = 0;
};

/// The meshes held on the device, for all its views together: each made once
/// from the mesh the first draw naming it gives.
///
/// Every view plans what its next frame wants before the first one chooses.
/// Then the frame is settled for all of them at once: what is there joins it,
/// and what is lacking follows by its size in the picture, whichever view it is
/// in, up to what may join and what may be held. For what is new, the one
/// longest not used goes, never one that a view of this frame wants, and one
/// that a resting view drew last only after all others. So the order of the
/// views decides only which of them records an upload.
class MeshStore {
public:
    /// Holds `most` at the most, in `mostBlocks` blocks.
    MeshStore(mrhiDevice* native, std::size_t most, std::size_t mostBlocks) noexcept
        : native_(native), most_(most), blocks_(native, mostBlocks) {
    }
    MeshStore(const MeshStore&) = delete;
    MeshStore& operator=(const MeshStore&) = delete;
    ~MeshStore();

    [[nodiscard]] std::size_t places() const noexcept {
        return most_ - std::min(most_, held_.size());
    }
    /// Settles the planned frame, once, and gives what it lacks its uploads from
    /// `share`.
    void settle(render::UploadShare& share, RendererStatistics& statistics);
    /// The frame it is in, counted from its first.
    [[nodiscard]] std::uint64_t frame() const noexcept {
        return frame_.now();
    }
    /// The bytes of those held.
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return bytes_;
    }
    /// Makes room for all of `meshes` together, before the first of them is
    /// drawn (`MeshBlocks::expect`).
    void expect(std::span<const mesh::Extent> meshes);
    /// `SceneRenderer::takeSent`.
    [[nodiscard]] std::vector<std::uint64_t> takeSent() noexcept {
        return std::exchange(sent_, {});
    }
    [[nodiscard]] const MeshBlocks& blocks() const noexcept {
        return blocks_;
    }

private:
    friend class DeviceMeshes;

    /// Lets those longest not used go until there is `enough`, none that this
    /// frame wants, of what `may` go.
    template <typename May, typename Enough>
    void letGoUntil(May&& may, Enough&& enough, RendererStatistics& statistics);
    /// `source` held, nothing of it written; none where the device has no room
    /// for it.
    HeldMesh* made(std::uint64_t id, std::shared_ptr<const mesh::Mesh> source);
    /// Whether all of `mesh` is on the device for what the open frame records
    /// from now on.
    [[nodiscard]] bool there(const HeldMesh& mesh) const noexcept;
    void letGo(const HeldMesh& mesh);
    /// Notes that a mesh found no room on the device. Whether that has gone
    /// on for as long as what is let go takes to be free.
    bool lacksRoom() noexcept;

    mrhiDevice* native_ = nullptr;
    std::size_t most_ = 0;
    MeshBlocks blocks_;
    render::StoreFrame frame_;
    /// What the views of a frame want, which frame that is, and what gives what
    /// they lack; the last frame settled, and those it had no room for.
    std::vector<render::Wanted> wanted_;
    std::uint64_t wantedIn_ = 0;
    std::vector<const MeshSource*> given_;
    std::uint64_t settledIn_ = 0;
    std::set<std::uint64_t> past_;
    std::map<std::uint64_t, HeldMesh> held_;
    std::uint64_t bytes_ = 0;
    /// Whole there since last asked.
    std::vector<std::uint64_t> sent_;
    /// Since which frame one after another lacked room on the device, and
    /// the last that did.
    std::uint64_t lackingSince_ = 0;
    std::uint64_t lackedLast_ = 0;
    /// What a mesh with no color and no values is drawn with: a buffer that
    /// says so, written with the first mesh, and the frame that writes it.
    mrhiBufferId bare_{};
    bool bareWritten_ = false;
    std::uint64_t bareIn_ = 0;
};

/// What one view draws of the store's meshes in a frame, or what is loaded ahead
/// of all. The streams of what lacks are uploaded within the scene's share of a
/// frame's; one that would pass it has what is left of it, and the rest in later
/// frames, and is drawn once it is whole, by every view declared after its last
/// bytes.
class DeviceMeshes {
public:
    /// Draws `most` at the most a frame.
    DeviceMeshes(mrhiDevice* native, std::shared_ptr<MeshStore> store, std::size_t most) noexcept
        : native_(native), store_(std::move(store)), most_(most) {
    }
    DeviceMeshes(const DeviceMeshes&) = delete;
    DeviceMeshes& operator=(const DeviceMeshes&) = delete;
    /// A frame dropped before it was settled still names what this one gave.
    ~DeviceMeshes() {
        store_->given_.clear();
    }

    /// The next frame is to draw `wanted`, made from what `given` gives, which
    /// outlives the frame: the largest of them, where they are more than one
    /// draws. Every view says so before the first one chooses.
    void plan(std::vector<render::Wanted> wanted, const MeshSource& given);
    /// The view draws nothing in the next frame: what it drew last is let go
    /// after all else.
    void rest() noexcept;
    /// As `rest`, with `ids` as what it drew last.
    void keep(std::span<const std::uint64_t> ids);
    /// Starts choosing what the frame being declared draws, which is settled, or
    /// preparing with what `share` has, which outlives that.
    void begin(render::UploadShare* share = nullptr) noexcept;
    /// The mesh `id` for the frame, made from what `given` gives if it is
    /// not held; none while the frame cannot draw it.
    const HeldMesh* choose(std::uint64_t id, const MeshSource& given, RendererStatistics& statistics);
    /// Uploads what the share has room for of a mesh that no view of the frame
    /// draws, so it is there when one does, and takes only a place that is free.
    /// How many blocks may join the frame for it.
    std::size_t prepare(std::uint64_t id, const MeshSource& given);
    /// Makes `places` free for `prepare`, if it can, of those that were not
    /// used for more than `rest` frames, that no resting view drew and that are
    /// not among `named`, in order.
    void makeRoomAhead(std::size_t places,
                       std::span<const std::uint64_t> named,
                       std::uint64_t rest,
                       RendererStatistics& statistics);
    [[nodiscard]] const MeshStore& store() const noexcept {
        return *store_;
    }
    /// Whether the mesh `id` is not held, and what `given` gives could be.
    [[nodiscard]] bool couldHold(std::uint64_t id, const MeshSource& given) const;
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
    /// How many writes that is, and what they take of the frame's uploads.
    [[nodiscard]] render::UploadTakes takes() const noexcept;
    /// Where a stream of a chosen mesh lies in the open frame, once imported.
    [[nodiscard]] StreamAt streamOf(const HeldMesh& mesh, Stream stream) const;
    /// Sets a chosen mesh's vertices and indices to draw from in `pass`, where
    /// `bound` are others; `posed`'s vertices in place of its own, where it is
    /// skinned.
    result::Status bind(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> posed, BoundMesh& bound) const;
    /// As `bind`, and its vertices as they were the frame before, which the
    /// scene's models are drawn with: `before` where its model was posed then,
    /// its own otherwise.
    result::Status bindMoving(mrhiPassId pass,
                              const HeldMesh& mesh,
                              std::optional<VerticesAt> posed,
                              std::optional<VerticesAt> before,
                              BoundMesh& bound) const;

    /// Puts what the vertex stage reads `mesh`'s color and values from into
    /// `binding`, one buffer that says there are none for every mesh with
    /// neither; whether that is another than was there.
    bool bindPaint(const HeldMesh& mesh, mrhiBinding& binding) const;

    /// The frame ended: what it uploaded counts only if it was submitted.
    void ended(bool submitted, RendererStatistics& statistics) noexcept;

private:
    /// Joins the store's frame, once for a frame of its own.
    void join() noexcept;
    /// Has the frame upload `mesh` up to where it has the uploads for.
    void upload(HeldMesh& mesh);
    /// Brings the blocks `mesh` lies in into the open frame, those that were not
    /// there, and notes each once in `accesses` as what `kinds` says.
    result::Status join(const HeldMesh& mesh,
                        const std::array<mrhiAccessKind, kKept>& kinds,
                        std::set<std::uint32_t>& noted,
                        std::vector<mrhiAccess>& accesses);
    /// A mesh's own vertices, unposed: where they lie, or from their block's
    /// start.
    [[nodiscard]] VerticesAt verticesOf(const HeldMesh& mesh, bool fromStart) const;
    result::Status bindAt(mrhiPassId pass, const HeldMesh& mesh, const VerticesAt& vertices, BoundMesh& bound) const;

    mrhiDevice* native_ = nullptr;
    std::shared_ptr<MeshStore> store_;
    /// The most a frame draws.
    std::size_t most_ = 0;
    /// The store's frame it is in, and whether it has planned what comes next;
    /// what it planned last, and what of that is past what a frame draws.
    std::uint64_t frame_ = 0;
    bool planned_ = false;
    std::vector<render::Wanted> wanted_;
    std::set<std::uint64_t> pastMost_;
    std::map<std::uint64_t, HeldMesh*> chosen_;
    std::vector<MeshUpload> uploads_;
    /// The blocks in the open frame, by their number; none for the others.
    std::vector<mrhiResourceId> joined_;
    mrhiResourceId bareResource_{};
    bool writesBare_ = false;
    render::UploadShare* share_ = nullptr;
    std::set<std::uint64_t> past_;
    /// Those `prepare` waits for in this frame, each with a place kept for it.
    std::size_t awaited_ = 0;
};

} // namespace rawframe::render_scene_gpu
