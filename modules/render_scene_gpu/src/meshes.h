#pragma once

#include "rawframe/mesh/packed.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A mesh held on the device: the mesh it was made from, and how many of
/// its bytes are there yet, its vertices, then its indices, then a skinned
/// one's influences; drawn once all are. A skinned one's vertices are read
/// by skinning as well as by drawing.
struct HeldMesh {
    std::shared_ptr<const mesh::PackedMesh> source;
    mrhiBufferId vertices{};
    mrhiBufferId indices{};
    mrhiBufferId influences{};
    std::uint64_t written = 0;
    /// The last frame that asked for it.
    std::uint64_t asked = 0;
};

/// The bytes of a mesh one frame uploads, from one to before another.
struct MeshUpload {
    HeldMesh* mesh = nullptr;
    std::uint64_t from = 0;
    std::uint64_t to = 0;
};

/// A chosen mesh's buffers in the open frame; no influences unskinned.
struct FrameMesh {
    mrhiResourceId vertices{};
    mrhiResourceId indices{};
    mrhiResourceId influences{};
};

/// Vertices a draw reads in its mesh's place: a buffer of the frame's, from
/// a byte on.
struct VerticesAt {
    mrhiResourceId buffer{};
    std::uint64_t offset = 0;
};

/// The meshes held on the device: each made once from the mesh the
/// first draw naming it gives, its vertices and indices uploaded within the
/// scene's share of a frame's; one that would pass it has what is left of it,
/// and the rest in later frames, and is drawn once it is whole. Where there
/// is no room for another, the one longest not asked for goes, never one
/// this frame asked for.
class DeviceMeshes {
public:
    DeviceMeshes(mrhiDevice* native, std::size_t maximum) noexcept;
    DeviceMeshes(const DeviceMeshes&) = delete;
    DeviceMeshes& operator=(const DeviceMeshes&) = delete;
    ~DeviceMeshes();

    /// The meshes the frame being declared asks for past the room there is.
    [[nodiscard]] const std::set<std::uint64_t>& past() const noexcept {
        return past_;
    }

    /// Starts choosing what the frame being declared draws, uploading
    /// within `share`, which outlives the choosing.
    void begin(render::UploadShare& share) noexcept;
    /// The mesh `id` for the frame, made from what `given` gives if it is
    /// not held; none while the frame cannot draw it.
    const HeldMesh* choose(std::uint64_t id, const MeshSource& given, RendererStatistics& statistics);
    /// Brings every chosen mesh into the open frame, and adds what the
    /// upload pass writes of them to `writes` and what drawing reads to
    /// `reads`.
    result::Status import(std::vector<mrhiAccess>& writes, std::vector<mrhiAccess>& reads);

    /// Writes those uploading, in the upload pass.
    result::Status write(mrhiPassId upload) const;
    /// A chosen mesh's buffers in the open frame, once imported.
    [[nodiscard]] const FrameMesh& frameMeshOf(const HeldMesh& mesh) const;
    /// Sets a chosen mesh's vertices and indices to draw from in `pass`;
    /// `posed`'s vertices in place of its own, where it is skinned.
    result::Status bind(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> posed = std::nullopt) const;
    /// Sets where a pass's draws of `mesh` read their vertices as they were
    /// the frame before, which the scene's models are drawn with:
    /// `before` where its model was posed then, its own otherwise.
    result::Status bindBefore(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> before) const;

    /// The frame ended: what it uploaded counts only if it was submitted.
    void ended(bool submitted, RendererStatistics& statistics) noexcept;

private:
    /// Room for one more, letting one go if it must; false where this frame
    /// asked for all that are held.
    bool makeRoom(RendererStatistics& statistics);
    /// Brings `mesh`'s buffers into the open frame.
    result::Result<FrameMesh> imported(const HeldMesh& mesh) const;

    mrhiDevice* native_ = nullptr;
    std::size_t maximum_ = 0;
    std::map<std::uint64_t, HeldMesh> held_;
    std::map<std::uint64_t, HeldMesh*> chosen_;
    std::vector<MeshUpload> uploads_;
    std::map<const HeldMesh*, FrameMesh> imported_;
    render::UploadShare* share_ = nullptr;
    std::uint64_t frame_ = 0;
    std::set<std::uint64_t> past_;
};

} // namespace rawframe::render_scene_gpu
