#include "view_buffers.h"

#include "casting.h"
#include "particles.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "tables.h"

#include <algorithm>
#include <maul-rhi/encoder.h>
#include <maul-rhi/resources.h>
#include <tuple>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

} // namespace

void ViewBuffers::take(const render_scene::SceneFrame& frame,
                       const std::map<std::uint64_t, const HeldMesh*>& usable,
                       std::uint32_t width,
                       std::uint32_t height,
                       std::uint64_t& modelsLeftOut,
                       std::span<const std::uint8_t> anew) {
    placed = placeDraws(frame, usable, modelsLeftOut, anew);
    block = blockOf(frame, width, height);
    lights = lightsOf(frame);
    // The clusters, where the lights or the decals are clustered.
    const bool kClustered = block.clusterDepth[1] > 0;
    ranges = kClustered ? frame.clusters.ranges : std::vector<std::uint32_t>{0, 0, 0, 0};
    indices = kClustered && !frame.clusters.indices.empty() ? frame.clusters.indices : std::vector<std::uint32_t>{0};
    materials = frame.materials.empty() ? std::vector{render_scene::noMaterial()} : frame.materials;
    // The air the wind's sources move lies behind them, where every stage
    // that places a vertex or shades a pixel reads already.
    static_assert(sizeof(render_scene::MaterialBlob) % sizeof(render_scene::AirRow) == 0);
    const std::size_t kRows = materials.size() * (sizeof(render_scene::MaterialBlob) / sizeof(render_scene::AirRow));
    moved.clear();
    for (std::size_t moment = 0; moment < frame.moved.size(); ++moment) {
        const std::vector<render_scene::AirRow>& kMoved = frame.moved.at(moment);
        block.occlusion.at(2 + moment) = kMoved.empty() ? 0.0F : static_cast<float>(kRows + moved.size());
        moved.insert(moved.end(), kMoved.begin(), kMoved.end());
    }
}

result::Status ViewBuffers::declare(mrhiDevice* native, std::vector<mrhiAccess>& writes) {
    instances = {};
    for (const auto& [kBytes, kMade] : {std::pair{placed.instances.size() * sizeof(float), &instances},
                                        std::pair{sizeof(FrameBlock), &blockResource},
                                        std::pair{sizeof(SkyBlock), &skyResource},
                                        std::pair{lights.size() * sizeof(LightBlock), &lightsResource},
                                        std::pair{ranges.size() * sizeof(std::uint32_t), &rangesResource},
                                        std::pair{indices.size() * sizeof(std::uint32_t), &indicesResource},
                                        std::pair{materialsBytes(), &materialsResource}}) {
        if (kBytes == 0) {
            continue;
        }
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = kBytes;
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native, &def, kMade); kOutcome != mrhi_success) {
            return failed("a view's placements and light could not be declared", kOutcome);
        }
        writes.push_back(wholeOf(*kMade, mrhi_accessCopyDestination));
    }
    return {};
}

result::Status ViewBuffers::write(mrhiDevice* native, mrhiPassId upload) const {
    for (const auto& [kInto, kFrom, kBytes] :
         {std::tuple{
              instances, static_cast<const void*>(placed.instances.data()), placed.instances.size() * sizeof(float)},
          std::tuple{blockResource, static_cast<const void*>(&block), sizeof(FrameBlock)},
          std::tuple{skyResource, static_cast<const void*>(&sky), sizeof(SkyBlock)},
          std::tuple{lightsResource, static_cast<const void*>(lights.data()), lights.size() * sizeof(LightBlock)},
          std::tuple{rangesResource, static_cast<const void*>(ranges.data()), ranges.size() * sizeof(std::uint32_t)},
          std::tuple{indicesResource, static_cast<const void*>(indices.data()), indices.size() * sizeof(std::uint32_t)},
          std::tuple{materialsResource,
                     static_cast<const void*>(materials.data()),
                     materials.size() * sizeof(render_scene::MaterialBlob)}}) {
        if (kInto.index1 == 0) {
            continue;
        }
        if (const mrhiResult kOutcome = mrhiPass_WriteBuffer(native, upload, kInto, 0, kFrom, kBytes);
            kOutcome != mrhi_success) {
            return failed("a view's placements and light could not be written", kOutcome);
        }
    }
    if (!moved.empty()) {
        if (const mrhiResult kOutcome = mrhiPass_WriteBuffer(native,
                                                             upload,
                                                             materialsResource,
                                                             materials.size() * sizeof(render_scene::MaterialBlob),
                                                             moved.data(),
                                                             moved.size() * sizeof(render_scene::AirRow));
            kOutcome != mrhi_success) {
            return failed("the moved air could not be written", kOutcome);
        }
    }
    return {};
}

void ViewBuffers::drawnBy(std::vector<mrhiAccess>& reads) const {
    if (instances.index1 != 0) {
        reads.push_back(wholeOf(instances, mrhi_accessVertex));
    }
    reads.push_back(wholeOf(materialsResource, mrhi_accessStorageRead));
}

void ViewBuffers::litBy(std::vector<mrhiAccess>& reads) const {
    reads.push_back(wholeOf(blockResource, mrhi_accessUniform));
    reads.push_back(wholeOf(skyResource, mrhi_accessUniform));
    for (const mrhiResourceId kLights : {lightsResource, rangesResource, indicesResource}) {
        reads.push_back(wholeOf(kLights, mrhi_accessStorageRead));
    }
}

bool ViewBuffers::part(const render_scene::SceneFrame& frame,
                       const std::map<std::uint64_t, const HeldMesh*>& usable,
                       const Pipelines& pipelines,
                       std::uint32_t samples,
                       bool decaled) {
    sides = {};
    if (samples > 1 || (frame.particles.emitters.empty() && frame.particles.ribbons.empty())) {
        return true;
    }
    if (!pipelines.depthsMade(placed.translucentRuns, decaled)) {
        // One that the device refuses never comes, and nothing waits for it.
        return pipelines.sided.refused;
    }
    sides = paneSidesOf(frame, usable, block.viewProjection);
    return true;
}

particles_gpu::Lamps ViewBuffers::particleLamps(const ShadowPasses& shadows) const noexcept {
    return {.map = keyOf(shadows.lightMap()),
            .squares = {keyOf(shadows.squares()), shadows.squareBytes()},
            .lamps = {keyOf(lightsResource), lights.size() * sizeof(LightBlock)},
            .ranges = {keyOf(rangesResource), ranges.size() * 4},
            .indices = {keyOf(indicesResource), indices.size() * 4}};
}

cover_gpu::Air ViewBuffers::air() const noexcept {
    return {.blowing = {.wind = block.wind,
                        .before = block.windBefore,
                        .drift = block.drift,
                        .from = {block.occlusion[2], block.occlusion[3], 0, 1}},
            .rows = render::requestKey(materialsResource.index1, materialsResource.generation),
            .bytes = materialsBytes()};
}

void ViewBuffers::bind(std::array<mrhiBinding, kTableSlots>& table) const noexcept {
    table[0] = bufferAt(0, blockResource, sizeof(FrameBlock));
    table[3] = bufferAt(3, lightsResource, lights.size() * sizeof(LightBlock));
    table[4] = bufferAt(4, rangesResource, ranges.size() * sizeof(std::uint32_t));
    table[5] = bufferAt(5, indicesResource, indices.size() * sizeof(std::uint32_t));
    table[9] = bufferAt(9, materialsResource, materialsBytes());
}

} // namespace rawframe::render_scene_gpu
