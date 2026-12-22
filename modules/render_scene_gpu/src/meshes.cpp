#include "meshes.h"

#include "blocks.h"
#include "pipelines.h"

#include <algorithm>
#include <maul-rhi/encoder.h>
#include <span>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

void destroy(mrhiDevice* native, const HeldMesh& mesh) noexcept {
    // Maul RHI retires what a frame still uses once the frame is done.
    static_cast<void>(mrhiDestroyBuffer(native, mesh.vertices));
    static_cast<void>(mrhiDestroyBuffer(native, mesh.indices));
    if (mesh.influences.index1 != 0) {
        static_cast<void>(mrhiDestroyBuffer(native, mesh.influences));
    }
}

} // namespace

DeviceMeshes::DeviceMeshes(mrhiDevice* native, std::size_t maximum) noexcept : native_(native), maximum_(maximum) {
}

DeviceMeshes::~DeviceMeshes() {
    for (const auto& [id, made] : held_) {
        destroy(native_, made);
    }
}

void DeviceMeshes::begin(render::UploadShare& share) noexcept {
    chosen_.clear();
    uploads_.clear();
    imported_.clear();
    share_ = &share;
    past_.clear();
    ++frame_;
}

bool DeviceMeshes::makeRoom(RendererStatistics& statistics) {
    if (held_.size() < maximum_) {
        return true;
    }
    const auto kOldest = std::ranges::min_element(held_, {}, [](const auto& each) {
        return each.second.asked;
    });
    if (kOldest == held_.end() || kOldest->second.asked == frame_) {
        return false;
    }
    destroy(native_, kOldest->second);
    held_.erase(kOldest);
    ++statistics.meshesLetGo;
    return true;
}

const HeldMesh* DeviceMeshes::choose(std::uint64_t id, const MeshSource& given, RendererStatistics& statistics) {
    if (const auto kChosen = chosen_.find(id); kChosen != chosen_.end()) {
        return kChosen->second;
    }
    auto found = held_.find(id);
    if (found == held_.end()) {
        std::shared_ptr<const mesh::PackedMesh> source = given ? given(id) : nullptr;
        if (source == nullptr || source->vertices.empty() || source->indices.empty()) {
            return nullptr;
        }
        if (!makeRoom(statistics)) {
            past_.insert(id);
            return nullptr;
        }
        // A skinned mesh's vertices are read by skinning too.
        const bool kSkinned = !source->influences.empty();
        mrhiBufferDef vertexDef = mrhiDefaultBufferDef();
        vertexDef.size = std::uint64_t{source->vertices.size()} * 4;
        vertexDef.usage = mrhi_bufferVertex | mrhi_bufferCopyDestination;
        if (kSkinned) {
            vertexDef.usage |= mrhi_bufferStorage;
        }
        mrhiBufferDef indexDef = mrhiDefaultBufferDef();
        indexDef.size = std::uint64_t{source->indices.size()} * 4;
        indexDef.usage = mrhi_bufferIndex | mrhi_bufferCopyDestination;
        HeldMesh made{.source = std::move(source)};
        if (mrhiCreateBuffer(native_, &vertexDef, &made.vertices) != mrhi_success) {
            return nullptr;
        }
        if (mrhiCreateBuffer(native_, &indexDef, &made.indices) != mrhi_success) {
            static_cast<void>(mrhiDestroyBuffer(native_, made.vertices));
            return nullptr;
        }
        if (kSkinned) {
            mrhiBufferDef influenceDef = mrhiDefaultBufferDef();
            influenceDef.size = std::uint64_t{made.source->influences.size()} * 4;
            influenceDef.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
            if (mrhiCreateBuffer(native_, &influenceDef, &made.influences) != mrhi_success) {
                static_cast<void>(mrhiDestroyBuffer(native_, made.vertices));
                static_cast<void>(mrhiDestroyBuffer(native_, made.indices));
                return nullptr;
            }
        }
        found = held_.emplace(id, std::move(made)).first;
    }
    HeldMesh& mesh = found->second;
    mesh.asked = frame_;
    if (const std::uint64_t kBytes = mesh.source->bytes(); mesh.written < kBytes) {
        // What the share has room for, in whole words: the rest in later
        // frames, so a mesh larger than any frame's uploads is drawn too.
        // Its buffers are up to three writes, each begun at a boundary.
        constexpr std::uint64_t kWrites = 3;
        const std::uint64_t kRest = kBytes - mesh.written;
        const std::uint64_t kLeft = share_->left();
        const std::uint64_t kEnds = kWrites * render::bufferUploadBytes(1);
        const std::uint64_t kTaken = std::min(kRest, (kLeft - std::min(kLeft, kEnds)) / 4 * 4);
        if (kTaken > 0) {
            share_->take(std::min(kLeft, kTaken + kEnds));
            uploads_.push_back(MeshUpload{.mesh = &mesh, .from = mesh.written, .to = mesh.written + kTaken});
        }
        if (kTaken < kBytes - mesh.written) {
            ++statistics.uploadsDeferred;
            share_->waits();
            return nullptr;
        }
    }
    chosen_.emplace(id, &mesh);
    return &mesh;
}

result::Result<FrameMesh> DeviceMeshes::imported(const HeldMesh& mesh) const {
    FrameMesh made;
    for (const auto& [kBuffer, resource] : {std::pair{mesh.vertices, &made.vertices},
                                            std::pair{mesh.indices, &made.indices},
                                            std::pair{mesh.influences, &made.influences}}) {
        if (kBuffer.index1 == 0) {
            continue;
        }
        if (const mrhiResult kImported = mrhiImportBuffer(native_, kBuffer, resource); kImported != mrhi_success) {
            return failed("a mesh could not join the frame", kImported);
        }
    }
    return made;
}

result::Status DeviceMeshes::import(std::vector<mrhiAccess>& writes, std::vector<mrhiAccess>& reads) {
    for (const auto& [id, mesh] : chosen_) {
        RAWFRAME_TRY_ASSIGN(const FrameMesh kMade, imported(*mesh));
        imported_.emplace(mesh, kMade);
        reads.push_back(wholeOf(kMade.vertices, mrhi_accessVertex));
        reads.push_back(wholeOf(kMade.indices, mrhi_accessIndex));
    }
    for (const MeshUpload& kUpload : uploads_) {
        // One uploaded in part is written and not drawn.
        if (!imported_.contains(kUpload.mesh)) {
            RAWFRAME_TRY_ASSIGN(const FrameMesh kMade, imported(*kUpload.mesh));
            imported_.emplace(kUpload.mesh, kMade);
        }
        const FrameMesh& kMade = imported_.at(kUpload.mesh);
        writes.push_back(wholeOf(kMade.vertices, mrhi_accessCopyDestination));
        writes.push_back(wholeOf(kMade.indices, mrhi_accessCopyDestination));
        if (kMade.influences.index1 != 0) {
            writes.push_back(wholeOf(kMade.influences, mrhi_accessCopyDestination));
        }
    }
    return {};
}

result::Status DeviceMeshes::write(mrhiPassId upload) const {
    for (const MeshUpload& kUpload : uploads_) {
        const FrameMesh& kMade = imported_.at(kUpload.mesh);
        const mesh::PackedMesh& kPacked = *kUpload.mesh->source;
        // The mesh's bytes one buffer after another, each written what of
        // it lies between the upload's ends.
        std::uint64_t start = 0;
        for (const auto& [kBuffer, kBytes] :
             {std::pair{kMade.vertices, std::as_bytes(std::span{kPacked.vertices})},
              std::pair{kMade.indices, std::as_bytes(std::span{kPacked.indices})},
              std::pair{kMade.influences, std::as_bytes(std::span{kPacked.influences})}}) {
            const std::uint64_t kFrom = std::max(kUpload.from, start);
            const std::uint64_t kTo = std::min(kUpload.to, start + kBytes.size());
            if (kFrom < kTo) {
                const std::span<const std::byte> kPart = kBytes.subspan(kFrom - start, kTo - kFrom);
                if (const mrhiResult kOutcome =
                        mrhiPass_WriteBuffer(native_, upload, kBuffer, kFrom - start, kPart.data(), kPart.size());
                    kOutcome != mrhi_success) {
                    return failed("a mesh could not be written", kOutcome);
                }
            }
            start += kBytes.size();
        }
    }
    return {};
}

const FrameMesh& DeviceMeshes::frameMeshOf(const HeldMesh& mesh) const {
    return imported_.at(&mesh);
}

result::Status DeviceMeshes::bind(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> posed) const {
    // Posed vertices are bound from their offset to the buffer's end: the
    // draw reads only its own, and lavapipe leaks a vertex buffer bound at
    // an offset with a size.
    const FrameMesh& kMade = imported_.at(&mesh);
    const mrhiResourceId kVertices = posed.has_value() ? posed->buffer : kMade.vertices;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_SetVertexBuffer(
             native_, pass, 0, kVertices, posed.has_value() ? posed->offset : 0, MRHI_WHOLE_SIZE)) != mrhi_success ||
        (outcome = mrhiPass_SetIndexBuffer(native_, pass, kMade.indices, mrhi_indexUint32, 0, MRHI_WHOLE_SIZE)) !=
            mrhi_success) {
        return failed("a mesh could not be set to draw from", outcome);
    }
    return {};
}

result::Status DeviceMeshes::bindBefore(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> before) const {
    const FrameMesh& kMade = imported_.at(&mesh);
    if (const mrhiResult kOutcome = mrhiPass_SetVertexBuffer(native_,
                                                             pass,
                                                             2,
                                                             before.has_value() ? before->buffer : kMade.vertices,
                                                             before.has_value() ? before->offset : 0,
                                                             MRHI_WHOLE_SIZE);
        kOutcome != mrhi_success) {
        return failed("a mesh could not be set to draw from", kOutcome);
    }
    return {};
}

void DeviceMeshes::ended(bool submitted, RendererStatistics& statistics) noexcept {
    if (submitted) {
        for (const MeshUpload& kUpload : uploads_) {
            kUpload.mesh->written = kUpload.to;
            statistics.uploadBytes += kUpload.to - kUpload.from;
            if (kUpload.to == kUpload.mesh->source->bytes()) {
                ++statistics.meshesUploaded;
            }
        }
    }
    uploads_.clear();
}

} // namespace rawframe::render_scene_gpu
