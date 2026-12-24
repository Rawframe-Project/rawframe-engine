#include "meshes.h"

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/render/rf_steps.h"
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
mrhiResult rfBuffer(mrhiDevice* device, const mrhiBufferDef* def, mrhiBufferId* out) {
    const auto kBegan = std::chrono::steady_clock::now();
    const mrhiResult kMade = mrhiCreateBuffer(device, def, out);
    render::rfSteps.buffers +=
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - kBegan).count();
    ++render::rfSteps.buffersMade;
    return kMade;
}
} // namespace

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

/// Each stream's bytes, in their order; its paint's and a mesh with levels'
/// indices once they are packed.
std::array<std::span<const std::byte>, kStreams> bytesOf(const HeldMesh& mesh) noexcept {
    return {std::as_bytes(std::span{mesh.source->positions}),
            std::as_bytes(std::span{mesh.source->shading}),
            std::as_bytes(std::span{mesh.source->influences}),
            std::as_bytes(std::span{mesh.source->levels.empty() ? mesh.source->indices : mesh.indices}),
            std::as_bytes(std::span{mesh.paint})};
}

/// A mesh's indices and then each of its levels', as draws count them.
std::vector<std::uint32_t> indicesOf(const mesh::Mesh& mesh) {
    std::vector<std::uint32_t> made = mesh.indices;
    for (const mesh::Level& kLevel : mesh.levels) {
        made.insert(made.end(), kLevel.indices.begin(), kLevel.indices.end());
    }
    return made;
}

std::uint64_t indexCountOf(const mesh::Mesh& mesh) noexcept {
    std::uint64_t made = mesh.indices.size();
    for (const mesh::Level& kLevel : mesh.levels) {
        made += kLevel.indices.size();
    }
    return made;
}

/// How many bytes each takes on the device.
std::array<std::uint64_t, kStreams> sizesOf(const mesh::Mesh& mesh) noexcept {
    return {std::uint64_t{mesh.positions.size()} * kPositionBytes,
            std::uint64_t{mesh.shading.size()} * kShadingBytes,
            std::uint64_t{mesh.influences.size()} * sizeof(mesh::Influence),
            indexCountOf(mesh) * sizeof(std::uint32_t),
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

/// How many buffers `source` is held in.
std::size_t buffersOf(const mesh::Mesh& source) noexcept {
    return paintBytesOf(source) > 0 ? kMeshBuffers : kMeshBuffers - 1;
}

} // namespace

MeshStore::~MeshStore() {
    for (const auto& [id, made] : held_) {
        destroy(native_, made);
    }
    if (bare_.index1 != 0) {
        static_cast<void>(mrhiDestroyBuffer(native_, bare_));
    }
}

template <typename May, typename Enough>
void MeshStore::letGoUntil(May&& may, Enough&& enough, RendererStatistics& statistics) {
    render::letOldestGo(
        held_,
        frame_.now(),
        [&](std::uint64_t id, const HeldMesh& mesh) {
            return mesh.used != frame_.now() && may(id, mesh);
        },
        enough,
        [&](std::map<std::uint64_t, HeldMesh>::iterator oldest) {
            bytes_ -= wholeSizeOf(oldest->second);
            destroy(native_, oldest->second);
            held_.erase(oldest);
            ++statistics.meshesLetGo;
        });
}

HeldMesh* MeshStore::made(std::uint64_t id, std::shared_ptr<const mesh::Mesh> source) {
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
        if (rfBuffer(native_, &def, &made.buffers.at(at)) != mrhi_success) {
            made.buffers.at(at) = {};
            destroy(native_, made);
            return nullptr;
        }
    }
    bytes_ += wholeSizeOf(made);
    return &held_.emplace(id, std::move(made)).first->second;
}

bool MeshStore::joins(HeldMesh& mesh) noexcept {
    if (joinedIn_ != frame_.now()) {
        joinedIn_ = frame_.now();
        joined_ = 0;
    }
    if (mesh.joined == frame_.now()) {
        return true;
    }
    if (joined_ + countOf(mesh) > mostJoined_) {
        return false;
    }
    joined_ += countOf(mesh);
    mesh.joined = frame_.now();
    return true;
}

bool MeshStore::there(const HeldMesh& mesh) const noexcept {
    return (mesh.uploaded == frame_.now() ? mesh.coming : mesh.written) == wholeSizeOf(mesh);
}

namespace {

/// Grants `mesh` what `share` has room for of what is left of it, in whole
/// words: the rest in later frames, so a mesh larger than any frame's uploads is
/// drawn too. Each stream is a write of its own, begun at a boundary.
bool grant(HeldMesh& mesh, std::uint64_t frame, render::UploadShare& share) noexcept {
    const std::uint64_t kRest = wholeSizeOf(mesh) - mesh.written;
    const std::uint64_t kLeft = share.left();
    const std::uint64_t kEnds = std::uint64_t{kStreams} * render::bufferUploadBytes(1);
    const std::uint64_t kTaken = std::min(kRest, (kLeft - std::min(kLeft, kEnds)) / 4 * 4);
    if (kTaken == 0) {
        return false;
    }
    share.take(std::min(kLeft, kTaken + kEnds));
    mesh.granted = frame;
    mesh.until = mesh.written + kTaken;
    return true;
}

} // namespace

void MeshStore::settle(render::UploadShare& share, RendererStatistics& statistics) {
    if (std::exchange(settledIn_, frame_.now()) == frame_.now()) {
        return;
    }
    past_.clear();
    if (wantedIn_ != frame_.now()) {
        wanted_.clear();
        given_.clear();
    }
    const std::vector<render::Wanted> kRanked = render::ranked(std::move(wanted_), [this](std::uint64_t id) {
        const auto kFound = held_.find(id);
        return kFound != held_.end() && there(kFound->second);
    });
    wanted_.clear();
    // Who joins, and what of that is new; then room for all of it at once.
    std::vector<HeldMesh*> parts;
    std::vector<std::pair<std::uint64_t, std::shared_ptr<const mesh::Mesh>>> lacking;
    std::size_t buffers = 0;
    std::vector<std::pair<bool, std::size_t>> order;
    for (const render::Wanted& kEach : kRanked) {
        if (const auto kFound = held_.find(kEach.id); kFound != held_.end()) {
            HeldMesh& mesh = kFound->second;
            if (buffers + countOf(mesh) > mostJoined_) {
                past_.insert(kEach.id);
                continue;
            }
            buffers += countOf(mesh);
            static_cast<void>(joins(mesh));
            if (!there(mesh)) {
                order.emplace_back(true, parts.size());
                parts.push_back(&mesh);
            }
            continue;
        }
        std::shared_ptr<const mesh::Mesh> source;
        for (auto given = given_.begin(); given != given_.end() && source == nullptr; ++given) {
            source = **given ? (**given)(kEach.id) : nullptr;
        }
        if (!sound(source)) {
            continue;
        }
        if (const std::size_t kBuffers = buffersOf(*source);
            buffers + kBuffers <= mostJoined_ && lacking.size() < most_) {
            buffers += kBuffers;
            order.emplace_back(false, lacking.size());
            lacking.emplace_back(kEach.id, std::move(source));
        } else {
            past_.insert(kEach.id);
        }
    }
    given_.clear();
    letGoUntil(
        [](std::uint64_t, const HeldMesh&) {
            return true;
        },
        [&] {
            return lacking.size() <= places();
        },
        statistics);
    bool uploads = true;
    for (const auto& [kHeld, kAt] : order) {
        HeldMesh* mesh = kHeld ? parts[kAt] : nullptr;
        if (mesh == nullptr && places() > 0) {
            mesh = made(lacking[kAt].first, lacking[kAt].second);
            // The places of what went for it are free some frames later.
            if (mesh == nullptr && lacksBuffers()) {
                past_.insert(lacking[kAt].first);
            }
            if (mesh != nullptr) {
                mesh->used = frame_.now();
                static_cast<void>(joins(*mesh));
            }
        } else if (mesh == nullptr) {
            past_.insert(lacking[kAt].first);
        }
        if (mesh != nullptr) {
            uploads = uploads && grant(*mesh, frame_.now(), share) && mesh->until == wholeSizeOf(*mesh);
        }
    }
    if (!uploads) {
        share.waits();
    }
}

bool MeshStore::lacksBuffers() noexcept {
    if (lackedLast_ + 1 < frame_.now()) {
        lackingSince_ = frame_.now();
    }
    lackedLast_ = frame_.now();
    return frame_.now() - lackingSince_ > render::kFramesUntilFree;
}

void DeviceMeshes::join() noexcept {
    if (!std::exchange(planned_, false)) {
        store_->frame_.join(frame_);
    }
}

void DeviceMeshes::plan(std::vector<render::Wanted> wanted, const MeshSource& given) {
    planned_ = false;
    join();
    planned_ = true;
    if (std::exchange(store_->wantedIn_, frame_) != frame_) {
        store_->wanted_.clear();
        store_->given_.clear();
    }
    wanted_ = render::ranked(std::move(wanted), [this](std::uint64_t id) {
        return holds(id);
    });
    pastMost_.clear();
    for (; wanted_.size() > most_; wanted_.pop_back()) {
        pastMost_.insert(wanted_.back().id);
    }
    for (const render::Wanted& kEach : wanted_) {
        if (const auto kFound = store_->held_.find(kEach.id); kFound != store_->held_.end()) {
            kFound->second.used = frame_;
        }
    }
    store_->wanted_.insert(store_->wanted_.end(), wanted_.begin(), wanted_.end());
    store_->given_.push_back(&given);
}

void DeviceMeshes::rest() noexcept {
    planned_ = false;
    join();
    planned_ = true;
    for (const render::Wanted& kEach : wanted_) {
        if (const auto kFound = store_->held_.find(kEach.id); kFound != store_->held_.end()) {
            kFound->second.kept = frame_;
        }
    }
}

void DeviceMeshes::keep(std::span<const std::uint64_t> ids) {
    wanted_.clear();
    for (const std::uint64_t kId : ids) {
        wanted_.push_back({.id = kId});
    }
    rest();
}

void DeviceMeshes::begin(render::UploadShare* share) noexcept {
    join();
    chosen_.clear();
    uploads_.clear();
    imported_.clear();
    past_.clear();
    writesBare_ = false;
    share_ = share;
}

void DeviceMeshes::makeRoomAhead(std::size_t places,
                                 std::span<const std::uint64_t> named,
                                 std::uint64_t rest,
                                 RendererStatistics& statistics) {
    store_->letGoUntil(
        [&](std::uint64_t id, const HeldMesh& mesh) {
            return mesh.used + rest < frame_ && mesh.kept != frame_ && !std::ranges::binary_search(named, id);
        },
        [&] {
            return places <= store_->places();
        },
        statistics);
}

void DeviceMeshes::upload(HeldMesh& mesh) {
    if (mesh.has(Stream::Paint) && mesh.paint.empty()) {
        mesh.paint = paintOf(*mesh.source);
    }
    if (!mesh.source->levels.empty() && mesh.indices.empty()) {
        mesh.indices = indicesOf(*mesh.source);
    }
    uploads_.push_back(MeshUpload{.mesh = &mesh, .from = mesh.written, .to = mesh.until});
    mesh.uploaded = frame_;
    mesh.coming = mesh.until;
}

const HeldMesh* DeviceMeshes::choose(std::uint64_t id, const MeshSource& given, RendererStatistics& statistics) {
    if (const auto kChosen = chosen_.find(id); kChosen != chosen_.end()) {
        return kChosen->second;
    }
    if (pastMost_.contains(id) || store_->past_.contains(id)) {
        past_.insert(id);
        return nullptr;
    }
    const auto kFound = store_->held_.find(id);
    HeldMesh* mesh = kFound != store_->held_.end() ? &kFound->second : nullptr;
    if (mesh == nullptr && !sound(given ? given(id) : nullptr)) {
        return nullptr;
    }
    // The first view that draws it uploads what the frame has uploads for, and
    // those after it draw what is whole by then.
    if (mesh != nullptr && mesh->granted == frame_ && mesh->uploaded != frame_) {
        upload(*mesh);
    }
    if (mesh == nullptr || mesh->joined != frame_ || !store_->there(*mesh)) {
        ++statistics.uploadsDeferred;
        return nullptr;
    }
    chosen_.emplace(id, mesh);
    return mesh;
}

std::size_t DeviceMeshes::prepare(std::uint64_t id, const MeshSource& given) {
    const auto kFound = store_->held_.find(id);
    HeldMesh* mesh = kFound != store_->held_.end() ? &kFound->second : nullptr;
    if (mesh == nullptr) {
        std::shared_ptr<const mesh::Mesh> source = given ? given(id) : nullptr;
        if (!sound(source) || store_->places() == 0 || (mesh = store_->made(id, std::move(source))) == nullptr) {
            return 0;
        }
    }
    // One the frame uploads already has all it can of it.
    if (store_->there(*mesh) || mesh->granted == frame_ || !store_->joins(*mesh)) {
        return 0;
    }
    mesh->used = frame_;
    if (!grant(*mesh, frame_, *share_)) {
        return 0;
    }
    upload(*mesh);
    return countOf(*mesh);
}

bool DeviceMeshes::couldHold(std::uint64_t id, const MeshSource& given) const {
    return !store_->held_.contains(id) && given && sound(given(id));
}

bool DeviceMeshes::holds(std::uint64_t id) const noexcept {
    const auto kFound = store_->held_.find(id);
    return kFound != store_->held_.end() && store_->there(kFound->second);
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
        if (store_->bare_.index1 == 0) {
            mrhiBufferDef def = mrhiDefaultBufferDef();
            def.size = sizeof(kBare);
            def.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
            if (const mrhiResult kMade = rfBuffer(native_, &def, &store_->bare_); kMade != mrhi_success) {
                return failed("what unpainted meshes are drawn with could not be made", kMade);
            }
        }
        if (const mrhiResult kImported = mrhiImportBuffer(native_, store_->bare_, &bareResource_);
            kImported != mrhi_success) {
            return failed("a mesh could not join the frame", kImported);
        }
        // The first view of a frame that has none yet writes it for the others.
        if (!store_->bareWritten_ && store_->bareIn_ != frame_) {
            store_->bareIn_ = frame_;
            writesBare_ = true;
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
    if (writesBare_) {
        if (const mrhiResult kOutcome =
                mrhiPass_WriteBuffer(native_, upload, bareResource_, 0, kBare.data(), sizeof(kBare));
            kOutcome != mrhi_success) {
            return failed("a mesh could not be written", kOutcome);
        }
    }
    for (const MeshUpload& kUpload : uploads_) {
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

render::UploadTakes DeviceMeshes::takes() const noexcept {
    render::UploadTakes takes;
    for (const MeshUpload& kUpload : uploads_) {
        takes.writes += kStreams;
        takes.staged += kUpload.to - kUpload.from + (kStreams * render::bufferUploadBytes(1));
    }
    return takes;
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

void DeviceMeshes::ended(bool submitted, RendererStatistics& statistics) noexcept {
    store_->frame_.end();
    for (const MeshUpload& kUpload : uploads_) {
        kUpload.mesh->uploaded = 0;
    }
    if (submitted) {
        store_->bareWritten_ = store_->bareWritten_ || writesBare_;
        for (const MeshUpload& kUpload : uploads_) {
            kUpload.mesh->written = kUpload.to;
            statistics.uploadBytes += kUpload.to - kUpload.from;
            if (kUpload.to == wholeSizeOf(*kUpload.mesh)) {
                kUpload.mesh->paint = {};
                kUpload.mesh->indices = {};
                ++statistics.meshesUploaded;
            }
        }
    }
    writesBare_ = false;
    uploads_.clear();
}

} // namespace rawframe::render_scene_gpu
