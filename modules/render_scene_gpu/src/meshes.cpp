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

/// Each stream's bytes, in their order; its paint's and a mesh with coarser
/// pieces' indices once they are packed.
std::array<std::span<const std::byte>, kStreams> bytesOf(const HeldMesh& mesh) noexcept {
    return {std::as_bytes(std::span{mesh.source->positions}),
            std::as_bytes(std::span{mesh.source->shading}),
            std::as_bytes(std::span{mesh.source->influences}),
            std::as_bytes(std::span{mesh.source->coarser.empty() ? mesh.source->indices : mesh.indices}),
            std::as_bytes(std::span{mesh.paint})};
}

/// A mesh's indices and then its coarser ones, as draws count them.
std::vector<std::uint32_t> indicesOf(const mesh::Mesh& mesh) {
    std::vector<std::uint32_t> made;
    made.reserve(mesh.indices.size() + mesh.coarser.size());
    made.insert(made.end(), mesh.indices.begin(), mesh.indices.end());
    made.insert(made.end(), mesh.coarser.begin(), mesh.coarser.end());
    return made;
}

/// How many bytes each takes on the device.
std::array<std::uint64_t, kStreams> sizesOf(const mesh::Extent& mesh) noexcept {
    return {mesh.vertices * kPositionBytes,
            mesh.vertices * kShadingBytes,
            mesh.influences * sizeof(mesh::Influence),
            mesh.indices * sizeof(std::uint32_t),
            paintBytesOf(mesh)};
}

std::uint64_t wholeSizeOf(const HeldMesh& mesh) noexcept {
    return std::accumulate(mesh.sizes.begin(), mesh.sizes.end(), std::uint64_t{0});
}

/// What a block of each kind is read as where a mesh is drawn.
constexpr std::array<mrhiAccessKind, kKept> kReads = {mrhi_accessVertex, mrhi_accessIndex, mrhi_accessStorageRead};
constexpr std::array<mrhiAccessKind, kKept> kWrites = {
    mrhi_accessCopyDestination, mrhi_accessCopyDestination, mrhi_accessCopyDestination};

/// The units of each kind that hold `mesh`: the vertices' streams side by side,
/// the words' one after another, each from a unit's start.
std::array<std::uint64_t, kKept> unitsOf(const mesh::Extent& mesh) noexcept {
    const std::array<std::uint64_t, kStreams> kSizes = sizesOf(mesh);
    std::array<std::uint64_t, kKept> units{};
    units[static_cast<std::size_t>(Kept::Vertices)] = (mesh.vertices + kUnitElements - 1) / kUnitElements;
    for (std::size_t at = 0; at < kStreams; ++at) {
        const auto kAt = static_cast<std::size_t>(kKeptAs.at(at));
        if (kKeptAs.at(at) != Kept::Vertices) {
            units.at(kAt) += (kSizes.at(at) + kUnitBytes.at(kAt) - 1) / kUnitBytes.at(kAt);
        }
    }
    return units;
}

std::size_t countOf(const HeldMesh& mesh) noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(mesh.places, [](const MeshPlace& place) {
        return place.units != 0;
    }));
}

bool same(mrhiResourceId one, mrhiResourceId other) noexcept {
    return one.index1 == other.index1 && one.generation == other.generation;
}

[[nodiscard]] bool sound(const std::shared_ptr<const mesh::Mesh>& source) noexcept {
    return source != nullptr && !source->positions.empty() && !source->indices.empty();
}

} // namespace

std::optional<mesh::Extent> MeshSource::extent(std::uint64_t id) const {
    std::optional<mesh::Extent> extent;
    if (known_) {
        extent = known_(id);
    } else if (const std::shared_ptr<const mesh::Mesh> kMesh = given_ ? given_(id) : nullptr; kMesh != nullptr) {
        extent = mesh::extentOf(*kMesh);
    }
    return extent.has_value() && extent->vertices != 0 && extent->indices != 0 ? extent : std::nullopt;
}

MeshStore::~MeshStore() {
    if (bare_.index1 != 0) {
        static_cast<void>(mrhiDestroyBuffer(native_, bare_));
    }
}

void MeshStore::letGo(const HeldMesh& mesh) {
    for (const MeshPlace& kPlace : mesh.places) {
        blocks_.give(kPlace);
    }
}

void MeshStore::expect(std::span<const mesh::Extent> meshes) {
    std::vector<std::array<std::uint64_t, kKept>> units;
    units.reserve(meshes.size());
    for (const mesh::Extent& kMesh : meshes) {
        units.push_back(unitsOf(kMesh));
    }
    blocks_.expect(units);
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
            letGo(oldest->second);
            held_.erase(oldest);
            ++statistics.meshesLetGo;
        });
}

HeldMesh* MeshStore::made(std::uint64_t id, std::shared_ptr<const mesh::Mesh> source) {
    const mesh::Extent kExtent = mesh::extentOf(*source);
    const std::array<std::uint64_t, kKept> kUnits = unitsOf(kExtent);
    HeldMesh made{.id = id,
                  .vertices = static_cast<std::uint32_t>(kExtent.vertices),
                  .indexCount = static_cast<std::uint32_t>(source->indices.size()),
                  .joints = static_cast<std::uint32_t>(source->joints.size()),
                  .sizes = sizesOf(kExtent)};
    made.parts = source->parts;
    made.source = std::move(source);
    for (std::size_t at = 0; at < kKept; ++at) {
        if (kUnits.at(at) == 0) {
            continue;
        }
        const std::optional<MeshPlace> kPlace = blocks_.take(static_cast<Kept>(at), kUnits.at(at));
        if (!kPlace.has_value()) {
            letGo(made);
            return nullptr;
        }
        made.places.at(at) = *kPlace;
    }
    const MeshPlace& kVertices = made.places[static_cast<std::size_t>(Kept::Vertices)];
    const MeshPlace& kIndices = made.places[static_cast<std::size_t>(Kept::Indices)];
    const std::uint64_t kUnit = kUnitBytes[static_cast<std::size_t>(Kept::Words)];
    const std::uint64_t kWords = made.places[static_cast<std::size_t>(Kept::Words)].first * kUnit;
    const std::uint64_t kInfluences = made.sizes[static_cast<std::size_t>(Stream::Influences)];
    // Each where a storage binding of it may begin.
    made.offsets = {kVertices.first * kUnitElements * kPositionBytes,
                    blocks_.shadingAt(kVertices),
                    kWords,
                    kIndices.first * kUnitElements * sizeof(std::uint32_t),
                    kWords + ((kInfluences + kUnit - 1) / kUnit * kUnit)};
    bytes_ += wholeSizeOf(made);
    return &held_.emplace(id, std::move(made)).first->second;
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
    std::vector<std::pair<bool, std::size_t>> order;
    for (const render::Wanted& kEach : kRanked) {
        if (const auto kFound = held_.find(kEach.id); kFound != held_.end()) {
            HeldMesh& mesh = kFound->second;
            if (!there(mesh)) {
                order.emplace_back(true, parts.size());
                parts.push_back(&mesh);
            }
            continue;
        }
        // Neither a mesh there is no place for nor one that is no mesh is asked
        // for: a source may have to read it again.
        if (std::ranges::none_of(given_, [&kEach](const MeshSource* each) {
                return *each && each->extent(kEach.id).has_value();
            })) {
            continue;
        }
        if (lacking.size() >= most_) {
            past_.insert(kEach.id);
            continue;
        }
        std::shared_ptr<const mesh::Mesh> source;
        for (auto given = given_.begin(); given != given_.end() && source == nullptr; ++given) {
            source = **given ? (**given)(kEach.id) : nullptr;
        }
        if (sound(source)) {
            order.emplace_back(false, lacking.size());
            lacking.emplace_back(kEach.id, std::move(source));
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
        // One that gets none of this frame's uploads is made when it does:
        // the buffers of all that a view lacks would hold a frame up.
        if (mesh == nullptr && !uploads) {
            continue;
        }
        if (mesh == nullptr && places() > 0) {
            mesh = made(lacking[kAt].first, lacking[kAt].second);
            // The places of what went for it are free some frames later.
            if (mesh == nullptr && lacksRoom()) {
                past_.insert(lacking[kAt].first);
            }
            if (mesh != nullptr) {
                mesh->used = frame_.now();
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

bool MeshStore::lacksRoom() noexcept {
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
    joined_.clear();
    past_.clear();
    awaited_ = 0;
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
    if (!mesh.source->coarser.empty() && mesh.indices.empty()) {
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
    // Asked for even where there is an extent: `given` notes what it gave, by which
    // a frame is told apart from the one its mesh comes in.
    if (mesh == nullptr && !sound(given ? given(id) : nullptr) && !given.extent(id).has_value()) {
        return nullptr;
    }
    // The first view that draws it uploads what the frame has uploads for, and
    // those after it draw what is whole by then.
    if (mesh != nullptr && mesh->granted == frame_ && mesh->uploaded != frame_) {
        upload(*mesh);
    }
    if (mesh == nullptr || !store_->there(*mesh)) {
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
        // Asked for only where it has a place: a source may have to read it again,
        // and would hold it for nothing.
        if (store_->places() <= awaited_ || !couldHold(id, given)) {
            return 0;
        }
        std::shared_ptr<const mesh::Mesh> source = given(id);
        if (!sound(source)) {
            ++awaited_;
            return 0;
        }
        if ((mesh = store_->made(id, std::move(source))) == nullptr) {
            return 0;
        }
    }
    // One the frame uploads already has all it can of it.
    if (store_->there(*mesh) || mesh->granted == frame_) {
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
    return !store_->held_.contains(id) && given && given.extent(id).has_value();
}

bool DeviceMeshes::holds(std::uint64_t id) const noexcept {
    const auto kFound = store_->held_.find(id);
    return kFound != store_->held_.end() && store_->there(kFound->second);
}

result::Status DeviceMeshes::join(const HeldMesh& mesh,
                                  const std::array<mrhiAccessKind, kKept>& kinds,
                                  std::set<std::uint32_t>& noted,
                                  std::vector<mrhiAccess>& accesses) {
    joined_.resize(store_->blocks_.size());
    for (std::size_t at = 0; at < kKept; ++at) {
        const MeshPlace& kPlace = mesh.places.at(at);
        if (kPlace.units == 0 || !noted.insert(kPlace.block).second) {
            continue;
        }
        mrhiResourceId& block = joined_[kPlace.block];
        if (block.index1 == 0) {
            if (const mrhiResult kImported = mrhiImportBuffer(native_, store_->blocks_.buffer(kPlace.block), &block);
                kImported != mrhi_success) {
                return failed("a mesh could not join the frame", kImported);
            }
        }
        accesses.push_back(wholeOf(block, kinds.at(at)));
    }
    return {};
}

result::Status DeviceMeshes::import(std::vector<mrhiAccess>& writes, std::vector<mrhiAccess>& reads) {
    bareResource_ = {};
    if (!chosen_.empty()) {
        if (store_->bare_.index1 == 0) {
            mrhiBufferDef def = mrhiDefaultBufferDef();
            def.size = sizeof(kBare);
            def.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
            if (const mrhiResult kMade = mrhiCreateBuffer(native_, &def, &store_->bare_); kMade != mrhi_success) {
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
    std::set<std::uint32_t> read;
    for (const auto& [id, mesh] : chosen_) {
        RAWFRAME_TRY(join(*mesh, kReads, read, reads));
    }
    // One uploaded in part is written and not drawn.
    std::set<std::uint32_t> written;
    for (const MeshUpload& kUpload : uploads_) {
        RAWFRAME_TRY(join(*kUpload.mesh, kWrites, written, writes));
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
                const StreamAt kInto = streamOf(*kUpload.mesh, static_cast<Stream>(at));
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

StreamAt DeviceMeshes::streamOf(const HeldMesh& mesh, Stream stream) const {
    const auto kAt = static_cast<std::size_t>(stream);
    return {.buffer = joined_[mesh.places.at(static_cast<std::size_t>(kKeptAs.at(kAt))).block],
            .offset = mesh.offsets.at(kAt)};
}

VerticesAt DeviceMeshes::verticesOf(const HeldMesh& mesh, bool fromStart) const {
    const StreamAt kPositions = streamOf(mesh, Stream::Positions);
    const std::uint64_t kFirst =
        fromStart ? mesh.places[static_cast<std::size_t>(Kept::Vertices)].first * kUnitElements : 0;
    return {.buffer = kPositions.buffer,
            .positions = kPositions.offset - (kFirst * kPositionBytes),
            .shading = streamOf(mesh, Stream::Shading).offset - (kFirst * kShadingBytes)};
}

result::Status
DeviceMeshes::bindAt(mrhiPassId pass, const HeldMesh& mesh, const VerticesAt& vertices, BoundMesh& bound) const {
    // Bound to the buffer's end: the draw reads only its own, and lavapipe
    // leaks a vertex buffer bound at an offset with a size.
    if (!bound.vertices.has_value() || !same(bound.vertices->buffer, vertices.buffer) ||
        bound.vertices->positions != vertices.positions || bound.vertices->shading != vertices.shading) {
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_SetVertexBuffer(
                 native_, pass, 0, vertices.buffer, vertices.positions, MRHI_WHOLE_SIZE)) != mrhi_success ||
            (outcome = mrhiPass_SetVertexBuffer(
                 native_, pass, 2, vertices.buffer, vertices.shading, MRHI_WHOLE_SIZE)) != mrhi_success) {
            return failed("a mesh could not be set to draw from", outcome);
        }
        bound.vertices = vertices;
    }
    if (const mrhiResourceId kIndices = streamOf(mesh, Stream::Indices).buffer;
        !bound.indices.has_value() || !same(*bound.indices, kIndices)) {
        if (const mrhiResult kOutcome =
                mrhiPass_SetIndexBuffer(native_, pass, kIndices, mrhi_indexUint32, 0, MRHI_WHOLE_SIZE);
            kOutcome != mrhi_success) {
            return failed("a mesh could not be set to draw from", kOutcome);
        }
        bound.indices = kIndices;
    }
    return {};
}

result::Status
DeviceMeshes::bind(mrhiPassId pass, const HeldMesh& mesh, std::optional<VerticesAt> posed, BoundMesh& bound) const {
    bound.firstVertex = posed.has_value() ? 0 : mesh.firstVertex();
    return bindAt(pass, mesh, posed.value_or(verticesOf(mesh, bound.firstVertex != 0)), bound);
}

result::Status DeviceMeshes::bindMoving(mrhiPassId pass,
                                        const HeldMesh& mesh,
                                        std::optional<VerticesAt> posed,
                                        std::optional<VerticesAt> before,
                                        BoundMesh& bound) const {
    // One number is added for both, so a posed one's are bound where they lie.
    bound.firstVertex = posed.has_value() || before.has_value() ? 0 : mesh.firstVertex();
    const VerticesAt kOwn = verticesOf(mesh, bound.firstVertex != 0);
    RAWFRAME_TRY(bindAt(pass, mesh, posed.value_or(kOwn), bound));
    const VerticesAt kThen = before.value_or(kOwn);
    if (bound.before.has_value() && same(bound.before->buffer, kThen.buffer) &&
        bound.before->offset == kThen.positions) {
        return {};
    }
    if (const mrhiResult kOutcome =
            mrhiPass_SetVertexBuffer(native_, pass, 3, kThen.buffer, kThen.positions, MRHI_WHOLE_SIZE);
        kOutcome != mrhi_success) {
        return failed("a mesh could not be set to draw from", kOutcome);
    }
    bound.before = StreamAt{.buffer = kThen.buffer, .offset = kThen.positions};
    return {};
}

bool DeviceMeshes::bindPaint(const HeldMesh& mesh, mrhiBinding& binding) const {
    const bool kPainted = mesh.has(Stream::Paint);
    const StreamAt kPaint = kPainted ? streamOf(mesh, Stream::Paint) : StreamAt{.buffer = bareResource_};
    if (same(kPaint.buffer, binding.resource) && kPaint.offset == binding.offset) {
        return false;
    }
    binding = bufferAt(
        kPaintSlot, kPaint.buffer, kPainted ? mesh.sizes.at(static_cast<std::size_t>(Stream::Paint)) : sizeof(kBare));
    binding.offset = kPaint.offset;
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
                kUpload.mesh->source.reset();
                store_->sent_.push_back(kUpload.mesh->id);
                ++statistics.meshesUploaded;
            }
        }
    }
    writesBare_ = false;
    uploads_.clear();
}

} // namespace rawframe::render_scene_gpu
