#include "skinning.h"

#include "blocks.h"
#include "tables.h"

#include <maul-rhi/encoder.h>

namespace rawframe::render_scene_gpu {

namespace {

/// Each model's block apart, as far as any device asks a uniform binding's
/// offset to be aligned.
constexpr std::uint32_t kBlockBytes = 256;
constexpr std::uint32_t kBlockWords = kBlockBytes / 4;
/// The vertices one workgroup skins, as the shader's entry says.
constexpr std::uint32_t kGroup = 64;

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

} // namespace

DeviceSkinning::DeviceSkinning(mrhiDevice* native) noexcept : native_(native) {
}

std::uint64_t skinnedBytesOf(const render_scene::SceneFrame& frame) noexcept {
    if (frame.palette.empty()) {
        return 0;
    }
    const auto kPosed = [](const std::vector<render_scene::SceneDraw>& draws) {
        return static_cast<std::uint64_t>(std::ranges::count_if(draws, [](const render_scene::SceneDraw& draw) {
            return draw.joints != 0;
        }));
    };
    // A model drawn may be posed twice, as the frame before had it too.
    const std::uint64_t kJobs =
        (2 * kPosed(frame.draws)) + kPosed(frame.shadows.casters) + kPosed(frame.lightShadows.casters);
    return render::bufferUploadBytes(frame.palette.size() * sizeof(render_scene::Matrix)) +
           render::bufferUploadBytes(kJobs * kBlockBytes) +
           render::bufferUploadBytes(kJobs * 4 * sizeof(std::uint32_t));
}

result::Status DeviceSkinning::declare(const render_scene::SceneFrame& frame,
                                       const std::map<std::uint64_t, const HeldMesh*>& usable,
                                       bool ready,
                                       std::vector<mrhiAccess>& writes) {
    jobs_.clear();
    meshed_.clear();
    table_.clear();
    found_.clear();
    palette_.clear();
    blocks_.clear();
    vertices_ = 0;
    if (!ready || frame.palette.empty()) {
        return {};
    }
    // Each palette a draw is posed with, and for the models drawn, not the
    // casters, the one it was posed with the frame before; by mesh.
    std::map<const HeldMesh*, std::vector<std::uint32_t>> byMesh;
    std::vector<const HeldMesh*> order;
    const auto kSkin = [&](const render_scene::SceneDraw& draw, std::uint32_t palette) {
        const auto kMesh = usable.find(draw.mesh);
        if (draw.joints == 0 || kMesh == usable.end() || kMesh->second->influences.index1 == 0 ||
            palette + std::uint64_t{draw.joints} > frame.palette.size() ||
            draw.joints != kMesh->second->source->skin.joints.size() || found_.contains({kMesh->second, palette})) {
            return;
        }
        found_.emplace(std::pair{kMesh->second, palette}, 0);
        auto [at, made] = byMesh.try_emplace(kMesh->second);
        if (made) {
            order.push_back(kMesh->second);
        }
        at->second.push_back(palette);
    };
    for (const render_scene::SceneDraw& draw : frame.draws) {
        kSkin(draw, draw.palette);
        kSkin(draw, draw.previousPalette);
    }
    for (const std::vector<render_scene::SceneDraw>* kList : {&frame.shadows.casters, &frame.lightShadows.casters}) {
        for (const render_scene::SceneDraw& draw : *kList) {
            kSkin(draw, draw.palette);
        }
    }
    // Each mesh's jobs one after another, so one dispatch skins them all.
    for (const HeldMesh* kMesh : order) {
        meshed_.push_back({.mesh = kMesh,
                           .firstJob = static_cast<std::uint32_t>(jobs_.size()),
                           .jobs = static_cast<std::uint32_t>(byMesh.at(kMesh).size())});
        for (const std::uint32_t kPalette : byMesh.at(kMesh)) {
            found_[{kMesh, kPalette}] = jobs_.size();
            jobs_.push_back({.mesh = kMesh, .palette = kPalette, .first = static_cast<std::uint32_t>(vertices_)});
            table_.insert(table_.end(), {kPalette, static_cast<std::uint32_t>(vertices_), 0, 0});
            vertices_ += kMesh->source->positions.size();
        }
    }
    if (jobs_.empty()) {
        return {};
    }
    palette_.reserve(frame.palette.size() * 16);
    for (const render_scene::Matrix& kMatrix : frame.palette) {
        palette_.insert(palette_.end(), kMatrix.begin(), kMatrix.end());
    }
    blocks_.assign(meshed_.size() * kBlockWords, 0);
    for (std::size_t at = 0; at < meshed_.size(); ++at) {
        blocks_[at * kBlockWords] = static_cast<std::uint32_t>(meshed_[at].mesh->source->positions.size());
        blocks_[(at * kBlockWords) + 1] = meshed_[at].firstJob;
    }
    for (const auto& [kBytes, kMade] : {std::pair{std::uint64_t{palette_.size()} * 4, &paletteResource_},
                                        std::pair{std::uint64_t{blocks_.size()} * 4, &blocksResource_},
                                        std::pair{std::uint64_t{table_.size()} * 4, &tableResource_},
                                        std::pair{vertices_ * kVertexBytes, &posedResource_}}) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = kBytes;
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, kMade); kOutcome != mrhi_success) {
            return failed("the skinned models could not be declared", kOutcome);
        }
    }
    writes.push_back(wholeOf(paletteResource_, mrhi_accessCopyDestination));
    writes.push_back(wholeOf(blocksResource_, mrhi_accessCopyDestination));
    writes.push_back(wholeOf(tableResource_, mrhi_accessCopyDestination));
    return {};
}

result::Status DeviceSkinning::addPass(const DeviceMeshes& meshes, std::vector<mrhiAccess>& reads) {
    if (jobs_.empty()) {
        return {};
    }
    std::vector<mrhiAccess> accesses = {wholeOf(paletteResource_, mrhi_accessStorageRead),
                                        wholeOf(blocksResource_, mrhi_accessUniform),
                                        wholeOf(tableResource_, mrhi_accessStorageRead),
                                        wholeOf(posedResource_, mrhi_accessStorageWrite)};
    for (const Meshed& kMeshed : meshed_) {
        const FrameMesh& kMade = meshes.frameMeshOf(*kMeshed.mesh);
        accesses.push_back(wholeOf(kMade.vertices, mrhi_accessStorageRead));
        accesses.push_back(wholeOf(kMade.influences, mrhi_accessStorageRead));
    }
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = accesses.data();
    def.accessCount = static_cast<std::uint32_t>(accesses.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &pass_); kAdded != mrhi_success) {
        return failed("the skinning pass could not be added", kAdded);
    }
    reads.push_back(wholeOf(posedResource_, mrhi_accessVertex));
    return {};
}

result::Status DeviceSkinning::write(mrhiPassId upload) const {
    if (jobs_.empty()) {
        return {};
    }
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_WriteBuffer(native_, upload, paletteResource_, 0, palette_.data(), palette_.size() * 4)) !=
            mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(native_, upload, blocksResource_, 0, blocks_.data(), blocks_.size() * 4)) !=
            mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(native_, upload, tableResource_, 0, table_.data(), table_.size() * 4)) !=
            mrhi_success) {
        return failed("the skinned models could not be written", outcome);
    }
    return {};
}

result::Status DeviceSkinning::record(const Pipelines& pipelines, const DeviceMeshes& meshes) const {
    if (jobs_.empty()) {
        return {};
    }
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, pass_)) != mrhi_success ||
        (outcome = mrhiPass_SetComputePipeline(native_, pass_, pipelines.skin.compute)) != mrhi_success) {
        return failed("the skinning pass could not be recorded", outcome);
    }
    // A mesh bound once and dispatched once, a row of workgroups a palette.
    for (std::size_t at = 0; at < meshed_.size(); ++at) {
        const Meshed& kMeshed = meshed_[at];
        const FrameMesh& kMade = meshes.frameMeshOf(*kMeshed.mesh);
        const std::uint64_t kVertices = kMeshed.mesh->source->positions.size();
        mrhiBinding block = bufferAt(4, blocksResource_, kBlockBytes);
        block.offset = std::uint64_t{at} * kBlockBytes;
        const std::array<mrhiBinding, 6> kBindings = {bufferAt(0, kMade.vertices, kVertices * kVertexBytes),
                                                      bufferAt(1, kMade.influences, kVertices * kInfluenceWords * 4),
                                                      bufferAt(2, paletteResource_, palette_.size() * 4),
                                                      bufferAt(3, posedResource_, vertices_ * kVertexBytes),
                                                      block,
                                                      bufferAt(5, tableResource_, table_.size() * 4)};
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_SetBindings(native_, pass_, 0, kBindings.data(), kBindings.size())) != mrhi_success ||
            (outcome = mrhiPass_Dispatch(
                 native_, pass_, static_cast<std::uint32_t>((kVertices + kGroup - 1) / kGroup), kMeshed.jobs, 1)) !=
                mrhi_success) {
            return failed("the skinning pass could not be recorded", outcome);
        }
    }
    if (const mrhiResult kOutcome = mrhiPass_End(native_, pass_); kOutcome != mrhi_success) {
        return failed("the skinning pass could not be recorded", kOutcome);
    }
    return {};
}

std::optional<VerticesAt> DeviceSkinning::posedOf(const HeldMesh* mesh, std::uint32_t palette) const noexcept {
    const auto kFound = found_.find({mesh, palette});
    if (kFound == found_.end()) {
        return std::nullopt;
    }
    return VerticesAt{.buffer = posedResource_, .offset = std::uint64_t{jobs_[kFound->second].first} * kVertexBytes};
}

} // namespace rawframe::render_scene_gpu
