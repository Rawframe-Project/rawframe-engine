#include "meshes.h"

#include "blocks.h"
#include "pipelines.h"
#include "tables.h"

#include <algorithm>
#include <array>
#include <limits>
#include <maul-rhi/encoder.h>
#include <numeric>
#include <span>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

/// The bytes that say a mesh has no color and no values.
constexpr std::array<std::uint32_t, 4> kBare{};

/// Where a storage binding may begin on every device.
constexpr std::uint64_t kStreamAlignment = 256;

/// Each stream's bytes, in their order; its paint's once it is packed.
std::array<std::span<const std::byte>, kStreams> bytesOf(const HeldMesh& mesh) noexcept {
    return {std::as_bytes(std::span{mesh.source->positions}),
            std::as_bytes(std::span{mesh.source->shading}),
            std::as_bytes(std::span{mesh.source->influences}),
            std::as_bytes(std::span{mesh.source->indices}),
            std::as_bytes(std::span{mesh.paint})};
}

/// How many bytes each takes on the device.
std::array<std::uint64_t, kStreams> sizesOf(const mesh::Mesh& mesh) noexcept {
    return {std::uint64_t{mesh.positions.size()} * kPositionBytes,
            std::uint64_t{mesh.shading.size()} * kShadingBytes,
            std::uint64_t{mesh.influences.size()} * sizeof(mesh::Influence),
            std::uint64_t{mesh.indices.size()} * sizeof(std::uint32_t),
            paintBytesOf(mesh)};
}

std::uint64_t wholeSizeOf(const HeldMesh& mesh) noexcept {
    return std::accumulate(mesh.sizes.begin(), mesh.sizes.end(), std::uint64_t{0});
}

/// What each buffer is read as where the mesh is drawn.
constexpr std::array<mrhiBufferUsage, kMeshBuffers> kUsages = {mrhi_bufferVertex, mrhi_bufferIndex, mrhi_bufferStorage};
constexpr std::array<mrhiAccessKind, kMeshBuffers> kReads = {
    mrhi_accessVertex, mrhi_accessIndex, mrhi_accessStorageRead};

/// A mesh's own vertices, as it is drawn unposed.
VerticesAt verticesOf(const FrameMesh& mesh) noexcept {
    return {.buffer = mesh.at(Stream::Positions).buffer,
            .positions = mesh.at(Stream::Positions).offset,
            .shading = mesh.at(Stream::Shading).offset};
}

void destroy(mrhiDevice* native, const HeldMesh& mesh) noexcept {
    // Maul RHI retires what a frame still uses once the frame is done.
    for (const mrhiBufferId kBuffer : mesh.buffers) {
        if (kBuffer.index1 != 0) {
            static_cast<void>(mrhiDestroyBuffer(native, kBuffer));
        }
    }
}

std::size_t countOf(const HeldMesh& mesh) noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(mesh.buffers, [](const mrhiBufferId& buffer) {
        return buffer.index1 != 0;
    }));
}

[[nodiscard]] bool sound(const std::shared_ptr<const mesh::Mesh>& source) noexcept {
    return source != nullptr && !source->positions.empty() && !source->indices.empty();
}

} // namespace

DeviceMeshes::DeviceMeshes(mrhiDevice* native, std::size_t most) noexcept : native_(native), most_(most) {
}

DeviceMeshes::~DeviceMeshes() {
    for (const auto& [id, made] : held_) {
        destroy(native_, made);
    }
    if (bare_.index1 != 0) {
        static_cast<void>(mrhiDestroyBuffer(native_, bare_));
    }
}

template <typename May, typename Enough>
void DeviceMeshes::letGoUntil(May&& may, Enough&& enough, RendererStatistics& statistics) {
    render::letOldestGo(
        held_,
        [&](std::uint64_t id, const HeldMesh& mesh) {
            return (mesh.used != frame_ || !mesh.wanted) && may(id, mesh);
        },
        enough,
        [&](std::map<std::uint64_t, HeldMesh>::iterator oldest) {
            const std::size_t kBuffers = countOf(oldest->second);
            buffersHeld_ -= kBuffers;
            buffersLeft_ += std::min(kBuffers, std::numeric_limits<std::size_t>::max() - buffersLeft_);
            destroy(native_, oldest->second);
            held_.erase(oldest);
            ++statistics.meshesLetGo;
        });
}

namespace {

constexpr auto kAnyMay = [](std::uint64_t, const HeldMesh&) {
    return true;
};

/// How many buffers `source` is held in.
std::size_t buffersOf(const std::shared_ptr<const mesh::Mesh>& source) noexcept {
    return !sound(source) ? 0 : paintBytesOf(*source) > 0 ? kMeshBuffers : kMeshBuffers - 1;
}

} // namespace

void DeviceMeshes::keep(std::size_t beside, RendererStatistics& statistics) {
    if (beside == 0 && beside_ != 0) {
        letGoUntil(
            [](std::uint64_t, const HeldMesh& mesh) {
                return !mesh.wanted;
            },
            [] {
                return false;
            },
            statistics);
    }
    beside_ = beside;
    letGoUntil(
        kAnyMay,
        [this] {
            return held_.size() <= most_ + beside_;
        },
        statistics);
}

void DeviceMeshes::begin(render::UploadShare& share, std::size_t buffers) noexcept {
    chosen_.clear();
    uploads_.clear();
    ahead_.clear();
    imported_.clear();
    share_ = &share;
    meshesLeft_ = most_;
    buffersLeft_ = buffers;
    past_.clear();
    ++frame_;
}

void DeviceMeshes::expect(std::span<const std::uint64_t> ids, const MeshSource& given, RendererStatistics& statistics) {
    std::size_t meshes = 0;
    for (const std::uint64_t kId : ids) {
        if (const auto kFound = held_.find(kId); kFound != held_.end()) {
            kFound->second.used = frame_;
            kFound->second.wanted = true;
            ++meshes;
        }
    }
    std::size_t lacking = 0;
    std::size_t buffers = 0;
    for (const std::uint64_t kId : ids) {
        if (meshes + lacking >= most_) {
            break;
        }
        if (!held_.contains(kId)) {
            ++lacking;
            buffers += buffersOf(given ? given(kId) : nullptr);
        }
    }
    letGoUntil(
        kAnyMay,
        [&] {
            return lacking <= places() && buffers <= buffersLeft_;
        },
        statistics);
}

void DeviceMeshes::makeRoomAhead(std::size_t places,
                                 std::span<const std::uint64_t> named,
                                 RendererStatistics& statistics) {
    letGoUntil(
        [&](std::uint64_t id, const HeldMesh& mesh) {
            return mesh.used + render::kFramesAtRest < frame_ && !std::ranges::binary_search(named, id);
        },
        [&] {
            return places <= this->places();
        },
        statistics);
}

HeldMesh* DeviceMeshes::made(std::uint64_t id, std::shared_ptr<const mesh::Mesh> source) {
    if (buffersOf(source) > buffersLeft_) {
        return nullptr;
    }
    const std::array<std::uint64_t, kStreams> kSizes = sizesOf(*source);
    // A skinned mesh's vertices are read by skinning too.
    const bool kSkinned = !source->joints.empty();
    HeldMesh made{.source = std::move(source), .sizes = kSizes};
    std::array<std::uint64_t, kMeshBuffers> bytes{};
    for (std::size_t at = 0; at < kStreams; ++at) {
        std::uint64_t& end = bytes.at(kBufferOf.at(at));
        if (kSizes.at(at) != 0) {
            made.offsets.at(at) = (end + kStreamAlignment - 1) / kStreamAlignment * kStreamAlignment;
            end = made.offsets.at(at) + kSizes.at(at);
        }
    }
    for (std::size_t at = 0; at < kMeshBuffers; ++at) {
        if (bytes.at(at) == 0) {
            continue;
        }
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = bytes.at(at);
        def.usage = kUsages.at(at) | mrhi_bufferCopyDestination;
        if (kSkinned && kUsages.at(at) == mrhi_bufferVertex) {
            def.usage |= mrhi_bufferStorage;
        }
        if (mrhiCreateBuffer(native_, &def, &made.buffers.at(at)) != mrhi_success) {
            made.buffers.at(at) = {};
            destroy(native_, made);
            return nullptr;
        }
    }
    buffersHeld_ += countOf(made);
    buffersLeft_ -= buffersLeft_ == std::numeric_limits<std::size_t>::max() ? 0 : countOf(made);
    return &held_.emplace(id, std::move(made)).first->second;
}

std::uint64_t DeviceMeshes::upload(HeldMesh& mesh, render::UploadShare& share, std::vector<MeshUpload>& uploads) {
    // What the share has room for, in whole words: the rest in later
    // frames, so a mesh larger than any frame's uploads is drawn too.
    // Each stream is a write of its own, begun at a boundary.
    const std::uint64_t kRest = wholeSizeOf(mesh) - mesh.written;
    const std::uint64_t kLeft = share.left();
    const std::uint64_t kEnds = std::uint64_t{kStreams} * render::bufferUploadBytes(1);
    const std::uint64_t kTaken = std::min(kRest, (kLeft - std::min(kLeft, kEnds)) / 4 * 4);
    if (kTaken > 0) {
        if (mesh.has(Stream::Paint) && mesh.paint.empty()) {
            mesh.paint = paintOf(*mesh.source);
        }
        share.take(std::min(kLeft, kTaken + kEnds));
        uploads.push_back(MeshUpload{.mesh = &mesh, .from = mesh.written, .to = mesh.written + kTaken});
    }
    return kTaken;
}

const HeldMesh* DeviceMeshes::choose(std::uint64_t id, const MeshSource& given, RendererStatistics& statistics) {
    if (const auto kChosen = chosen_.find(id); kChosen != chosen_.end()) {
        return kChosen->second;
    }
    const auto kFound = held_.find(id);
    HeldMesh* mesh = kFound != held_.end() ? &kFound->second : nullptr;
    // One this frame has begun to upload is asked for again by another draw.
    if (mesh != nullptr && mesh->asked == frame_) {
        share_->waits();
        return nullptr;
    }
    if (meshesLeft_ == 0) {
        past_.insert(id);
        return nullptr;
    }
    if (mesh == nullptr) {
        std::shared_ptr<const mesh::Mesh> source = given ? given(id) : nullptr;
        if (!sound(source)) {
            return nullptr;
        }
        if (places() == 0) {
            past_.insert(id);
            return nullptr;
        }
        mesh = made(id, std::move(source));
        if (mesh == nullptr) {
            // The places of what went for it are free some frames later.
            if (lackedLast_ + 1 < frame_) {
                lackingSince_ = frame_;
            }
            lackedLast_ = frame_;
            if (frame_ - lackingSince_ > render::kFramesUntilFree) {
                past_.insert(id);
            } else {
                ++statistics.uploadsDeferred;
            }
            return nullptr;
        }
    }
    --meshesLeft_;
    mesh->wanted = true;
    mesh->asked = frame_;
    mesh->used = frame_;
    if (const std::uint64_t kRest = wholeSizeOf(*mesh) - mesh->written;
        kRest > 0 && upload(*mesh, *share_, uploads_) < kRest) {
        ++statistics.uploadsDeferred;
        share_->waits();
        return nullptr;
    }
    chosen_.emplace(id, mesh);
    return mesh;
}

std::size_t DeviceMeshes::prepare(std::uint64_t id, const MeshSource& given, render::UploadShare& share) {
    const auto kFound = held_.find(id);
    HeldMesh* mesh = kFound != held_.end() ? &kFound->second : nullptr;
    if (mesh == nullptr) {
        std::shared_ptr<const mesh::Mesh> source = given ? given(id) : nullptr;
        if (!sound(source) || places() == 0 || (mesh = made(id, std::move(source))) == nullptr) {
            return 0;
        }
    }
    // One the frame uploads already has all it can of it.
    if (mesh->written == wholeSizeOf(*mesh) || mesh->asked == frame_) {
        return 0;
    }
    mesh->asked = frame_;
    mesh->used = frame_;
    return upload(*mesh, share, ahead_) > 0 ? countOf(*mesh) : 0;
}

bool DeviceMeshes::holds(std::uint64_t id) const noexcept {
    const auto kFound = held_.find(id);
    return kFound != held_.end() && kFound->second.written == wholeSizeOf(kFound->second);
}

result::Result<FrameMesh> DeviceMeshes::imported(const HeldMesh& mesh) const {
    FrameMesh made{.offsets = mesh.offsets};
    for (std::size_t at = 0; at < kMeshBuffers; ++at) {
        if (mesh.buffers.at(at).index1 == 0) {
            continue;
        }
        if (const mrhiResult kImported = mrhiImportBuffer(native_, mesh.buffers.at(at), &made.buffers.at(at));
            kImported != mrhi_success) {
            return failed("a mesh could not join the frame", kImported);
        }
    }
    return made;
}

result::Status DeviceMeshes::import(std::vector<mrhiAccess>& writes, std::vector<mrhiAccess>& reads) {
    bareResource_ = {};
    if (!chosen_.empty()) {
        if (bare_.index1 == 0) {
            mrhiBufferDef def = mrhiDefaultBufferDef();
            def.size = sizeof(kBare);
            def.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
            if (const mrhiResult kMade = mrhiCreateBuffer(native_, &def, &bare_); kMade != mrhi_success) {
                return failed("what unpainted meshes are drawn with could not be made", kMade);
            }
        }
        if (const mrhiResult kImported = mrhiImportBuffer(native_, bare_, &bareResource_); kImported != mrhi_success) {
            return failed("a mesh could not join the frame", kImported);
        }
        if (!bareWritten_) {
            writes.push_back(wholeOf(bareResource_, mrhi_accessCopyDestination));
        }
        reads.push_back(wholeOf(bareResource_, mrhi_accessStorageRead));
    }
    for (const auto& [id, mesh] : chosen_) {
        RAWFRAME_TRY_ASSIGN(const FrameMesh kMade, imported(*mesh));
        imported_.emplace(mesh, kMade);
        for (std::size_t at = 0; at < kMeshBuffers; ++at) {
            if (kMade.buffers.at(at).index1 != 0) {
                reads.push_back(wholeOf(kMade.buffers.at(at), kReads.at(at)));
            }
        }
    }
    for (const MeshUpload& kUpload : uploads_) {
        // One uploaded in part is written and not drawn.
        if (!imported_.contains(kUpload.mesh)) {
            RAWFRAME_TRY_ASSIGN(const FrameMesh kMade, imported(*kUpload.mesh));
            imported_.emplace(kUpload.mesh, kMade);
        }
        const FrameMesh& kMade = imported_.at(kUpload.mesh);
        for (const mrhiResourceId kBuffer : kMade.buffers) {
            if (kBuffer.index1 != 0) {
                writes.push_back(wholeOf(kBuffer, mrhi_accessCopyDestination));
            }
        }
    }
    return {};
}

result::Status DeviceMeshes::write(mrhiPassId upload) const {
    if (bareResource_.index1 != 0 && !bareWritten_) {
        if (const mrhiResult kOutcome =
                mrhiPass_WriteBuffer(native_, upload, bareResource_, 0, kBare.data(), sizeof(kBare));
            kOutcome != mrhi_success) {
            return failed("a mesh could not be written", kOutcome);
        }
    }
    return writeAll(upload, uploads_);
}

result::Status DeviceMeshes::writeAll(mrhiPassId upload, const std::vector<MeshUpload>& uploads) const {
    for (const MeshUpload& kUpload : uploads) {
        const FrameMesh& kMade = imported_.at(kUpload.mesh);
        // The mesh's bytes one stream after another, each written what of
        // it lies between the upload's ends.
        const std::array<std::span<const std::byte>, kStreams> kStreamed = bytesOf(*kUpload.mesh);
        std::uint64_t start = 0;
        for (std::size_t at = 0; at < kStreams; ++at) {
            const std::span<const std::byte> kBytes = kStreamed.at(at);
            const std::uint64_t kFrom = std::max(kUpload.from, start);
            const std::uint64_t kTo = std::min(kUpload.to, start + kBytes.size());
            if (kFrom < kTo) {
                const std::span<const std::byte> kPart = kBytes.subspan(kFrom - start, kTo - kFrom);
                const StreamAt kInto = kMade.at(static_cast<Stream>(at));
                if (const mrhiResult kOutcome = mrhiPass_WriteBuffer(
                        native_, upload, kInto.buffer, kInto.offset + (kFrom - start), kPart.data(), kPart.size());
                    kOutcome != mrhi_success) {
                    return failed("a mesh could not be written", kOutcome);
                }
            }
            start += kBytes.size();
        }
    }
    return {};
}

result::Status DeviceMeshes::importAhead(std::vector<mrhiAccess>& writes) {
    for (const MeshUpload& kUpload : ahead_) {
        RAWFRAME_TRY_ASSIGN(const FrameMesh kMade, imported(*kUpload.mesh));
        imported_.insert_or_assign(kUpload.mesh, kMade);
        for (const mrhiResourceId kBuffer : kMade.buffers) {
            if (kBuffer.index1 != 0) {
                writes.push_back(wholeOf(kBuffer, mrhi_accessCopyDestination));
            }
        }
    }
    return {};
}

render::UploadTakes DeviceMeshes::aheadTakes() const noexcept {
    render::UploadTakes takes;
    for (const MeshUpload& kUpload : ahead_) {
        takes.writes += kStreams;
        takes.staged += kUpload.to - kUpload.from + (kStreams * render::bufferUploadBytes(1));
    }
    return takes;
}

result::Status DeviceMeshes::writeAhead(mrhiPassId upload) const {
    return writeAll(upload, ahead_);
}

const FrameMesh& DeviceMeshes::frameMeshOf(const HeldMesh& mesh) const {
    return imported_.at(&mesh);
}

result::Status DeviceMeshes::bind(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> posed) const {
    // Posed vertices are bound from their offset to the buffer's end: the
    // draw reads only its own, and lavapipe leaks a vertex buffer bound at
    // an offset with a size.
    const FrameMesh& kMade = imported_.at(&mesh);
    const VerticesAt kFrom = posed.value_or(verticesOf(kMade));
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_SetVertexBuffer(native_, pass, 0, kFrom.buffer, kFrom.positions, MRHI_WHOLE_SIZE)) !=
            mrhi_success ||
        (outcome = mrhiPass_SetVertexBuffer(native_, pass, 2, kFrom.buffer, kFrom.shading, MRHI_WHOLE_SIZE)) !=
            mrhi_success ||
        (outcome = mrhiPass_SetIndexBuffer(
             native_, pass, kMade.at(Stream::Indices).buffer, mrhi_indexUint32, 0, MRHI_WHOLE_SIZE)) != mrhi_success) {
        return failed("a mesh could not be set to draw from", outcome);
    }
    return {};
}

result::Status DeviceMeshes::bindBefore(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> before) const {
    const VerticesAt kFrom = before.value_or(verticesOf(imported_.at(&mesh)));
    if (const mrhiResult kOutcome =
            mrhiPass_SetVertexBuffer(native_, pass, 3, kFrom.buffer, kFrom.positions, MRHI_WHOLE_SIZE);
        kOutcome != mrhi_success) {
        return failed("a mesh could not be set to draw from", kOutcome);
    }
    return {};
}

bool DeviceMeshes::bindPaint(const HeldMesh& mesh, mrhiBinding& binding) const {
    const bool kPainted = mesh.has(Stream::Paint);
    const mrhiResourceId kPaint = kPainted ? imported_.at(&mesh).at(Stream::Paint).buffer : bareResource_;
    if (kPaint.index1 == binding.resource.index1 && kPaint.generation == binding.resource.generation) {
        return false;
    }
    binding =
        bufferAt(kPaintSlot, kPaint, kPainted ? mesh.sizes.at(static_cast<std::size_t>(Stream::Paint)) : sizeof(kBare));
    return true;
}

void DeviceMeshes::written(const std::vector<MeshUpload>& uploads, RendererStatistics& statistics) noexcept {
    for (const MeshUpload& kUpload : uploads) {
        kUpload.mesh->written = kUpload.to;
        statistics.uploadBytes += kUpload.to - kUpload.from;
        if (kUpload.to == wholeSizeOf(*kUpload.mesh)) {
            kUpload.mesh->paint = {};
            ++statistics.meshesUploaded;
        }
    }
}

void DeviceMeshes::ended(bool submitted, RendererStatistics& statistics) noexcept {
    if (submitted) {
        bareWritten_ = bareWritten_ || bareResource_.index1 != 0;
        written(uploads_, statistics);
    }
    uploads_.clear();
}

void DeviceMeshes::endedAhead(bool submitted, RendererStatistics& statistics) noexcept {
    if (submitted) {
        written(ahead_, statistics);
    }
    ahead_.clear();
}

} // namespace rawframe::render_scene_gpu
