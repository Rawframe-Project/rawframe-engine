#include "clumps.h"

#include "tables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <utility>

namespace rawframe::render_scene_gpu {

cover_gpu::View
viewThrough(const std::array<float, 16>& matrix, const std::array<double, 3>& eye, std::size_t behind) noexcept {
    // A place is in view where its x and y are within its w either way, and
    // the row `behind` of it is not below nought.
    cover_gpu::View made{.eye = eye, .planes = {}, .planeCount = 0};
    const auto kAdd = [&](std::size_t from, std::size_t row, float sign) {
        std::array<float, 4> plane{};
        for (std::size_t each = 0; each < 4; ++each) {
            plane[each] = matrix[(each * 4) + from] + (sign * matrix[(each * 4) + row]);
        }
        const float kLength = std::hypot(plane[0], plane[1], plane[2]);
        if (kLength > 0) {
            for (float& each : plane) {
                each /= kLength;
            }
            made.planes[made.planeCount++] = plane;
        }
    };
    for (const std::size_t kRow : {std::size_t{0}, std::size_t{1}}) {
        kAdd(3, kRow, 1);
        kAdd(3, kRow, -1);
    }
    kAdd(behind, behind, 0);
    return made;
}

cover_gpu::View coverViewOf(const render_scene::SceneFrame& frame) noexcept {
    std::array<float, 16> matrix{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            for (std::size_t each = 0; each < 4; ++each) {
                matrix[(column * 4) + row] += frame.projection[(each * 4) + row] * frame.view[(column * 4) + each];
            }
        }
    }
    return viewThrough(matrix, frame.eye, 3);
}

result::Result<Clumps> Clumps::create(render::Device& device) {
    Clumps made;
    RAWFRAME_TRY_ASSIGN(made.covers_, cover_gpu::Covers::create(device));
    return made;
}

Clumps::Planned
Clumps::planned(const render_scene::SceneFrame& frame, std::uint32_t mostGrounds, std::uint32_t mostClumps) {
    Planned made;
    if (frame.covers.empty() || frame.grounds.empty()) {
        return made;
    }
    double reach = 0;
    for (const render_scene::SceneCover& kCover : frame.covers) {
        for (const cover::Ring& kRing : kCover.cover->rings) {
            reach = std::max(reach, kRing.to);
        }
    }
    // The grounds in reach, the nearest first: a World may show any number.
    std::vector<std::pair<double, const render_scene::SceneGround*>> near;
    for (const render_scene::SceneGround& kGround : frame.grounds) {
        if (kGround.ground == nullptr || kGround.weights[0] == 0) {
            continue;
        }
        const auto kOff = [&](std::size_t axis, std::uint32_t samples) {
            const double kFrom = kGround.position[axis] - frame.eye[axis];
            return std::max({kFrom, -(kFrom + ((samples - 1) * kGround.cell)), 0.0});
        };
        const double kAway = std::hypot(kOff(0, kGround.columns), kOff(2, kGround.rows));
        if (kAway <= reach) {
            near.emplace_back(kAway, &kGround);
        }
    }
    std::ranges::stable_sort(near, {}, &std::pair<double, const render_scene::SceneGround*>::first);
    if (near.size() > mostGrounds) {
        made.groundsLeftOut = near.size() - mostGrounds;
        near.resize(mostGrounds);
    }
    std::vector<cover_gpu::GroundAt> grounds;
    for (const auto& [kAway, kGround] : near) {
        made.grounds.push_back(kGround);
        grounds.push_back({.position = kGround->position, .terrain = &kGround->ground->terrain});
    }
    kept_.keep(grounds);
    held_.clear();
    for (const render_scene::SceneGround* const kGround : made.grounds) {
        held_.push_back(kGround->ground);
    }
    std::vector<cover_gpu::Shown> covers;
    // The materials' places, the covers' together: an identity has one.
    std::map<std::uint64_t, std::uint32_t> places;
    for (const render_scene::SceneCover& kCover : frame.covers) {
        covers.push_back({.cover = kCover.cover.get(), .lines = kCover.clears, .density = kCover.density});
        places.insert(kCover.materials.begin(), kCover.materials.end());
    }
    made.plan = cover_gpu::planned(
        covers,
        grounds,
        coverViewOf(frame),
        [&places](std::uint64_t material) {
            const auto kPlace = places.find(material);
            return kPlace == places.end() ? 0U : kPlace->second;
        },
        mostClumps,
        kept_);
    return made;
}

void Clumps::take(Planned planned) {
    plan_ = std::move(planned.plan);
    grounds_ = std::move(planned.grounds);
    groundsLeftOut_ = planned.groundsLeftOut;
    drawn_ = 0;
    usable_.assign(grounds_.size(), 0);
    for (const cover_gpu::Batch& kBatch : plan_.batches) {
        usable_[kBatch.ground] = 1;
    }
}

std::vector<std::uint64_t> Clumps::meshes() const {
    std::vector<std::uint64_t> made;
    for (const cover_gpu::Range& kRange : plan_.ranges) {
        if (kRange.room > 0 && !std::ranges::contains(made, kRange.mesh)) {
            made.push_back(kRange.mesh);
        }
    }
    return made;
}

std::vector<std::uint64_t> Clumps::textures() const {
    std::vector<std::uint64_t> made;
    for (std::size_t at = 0; at < grounds_.size(); ++at) {
        if (usable_[at] != 0) {
            made.push_back(grounds_[at]->height);
            std::ranges::copy_if(grounds_[at]->weights, std::back_inserter(made), [](std::uint64_t id) {
                return id != 0;
            });
        }
    }
    return made;
}

void Clumps::choose(render::DeviceTextures& textures, const TextureSource& given) {
    for (std::size_t at = 0; at < grounds_.size(); ++at) {
        if (usable_[at] == 0) {
            continue;
        }
        const render_scene::SceneGround& kGround = *grounds_[at];
        bool held = given && textures.choose(kGround.height, given(kGround.height));
        for (const std::uint64_t kWeights : kGround.weights) {
            held = held && (kWeights == 0 || textures.choose(kWeights, given(kWeights)));
        }
        usable_[at] = held ? 1 : 0;
    }
}

result::Status Clumps::declare(const render_scene::SceneFrame& frame,
                               const std::map<std::uint64_t, const HeldMesh*>& usable,
                               Placed& placed) {
    std::vector<cover_gpu::Indices> indices;
    for (const cover_gpu::Range& kRange : plan_.ranges) {
        const auto kMesh = usable.find(kRange.mesh);
        indices.push_back(kMesh == usable.end() ? cover_gpu::Indices{}
                                                : cover_gpu::Indices{.count = kMesh->second->indexCount,
                                                                     .first = kMesh->second->firstIndex(),
                                                                     .vertex = kMesh->second->firstVertex()});
    }
    RAWFRAME_TRY(covers_->declare(plan_, indices, usable_));
    if (!covers_->enabled()) {
        return {};
    }
    for (std::size_t at = 0; at < plan_.ranges.size(); ++at) {
        const cover_gpu::Range& kRange = plan_.ranges[at];
        if (kRange.room == 0 || indices[at].count == 0) {
            continue;
        }
        const auto kPlace = std::ranges::find_if(frame.covers, [&kRange](const render_scene::SceneCover& cover) {
            return cover.materials.contains(kRange.material);
        });
        const std::uint32_t kMaterial = kPlace == frame.covers.end() ? 0 : kPlace->materials.at(kRange.material);
        const Look kLook = plantLookOf(frame, kMaterial);
        (kLook.kind == Kind::Cut ? placed.maskedRuns : placed.runs)
            .push_back({.mesh = usable.at(kRange.mesh),
                        .firstIndex = indices[at].first,
                        .indexCount = indices[at].count,
                        .texture = kMaterial < frame.textures.size() ? frame.textures[kMaterial]
                                                                     : render_scene::SceneTextures{},
                        .program = kMaterial < frame.programs.size() ? frame.programs[kMaterial].get() : nullptr,
                        .side = kLook.side,
                        .instances = BufferFrom{.buffer = resourceOf(covers_->instances()),
                                                .offset = std::uint64_t{kRange.first} * cover_gpu::kInstanceBytes},
                        .arguments = BufferFrom{.buffer = resourceOf(covers_->arguments()),
                                                .offset = std::uint64_t{at} * cover_gpu::kArgumentBytes}});
        ++drawn_;
    }
    return {};
}

result::Status Clumps::addPasses(render::Frame& open,
                                 const render::DeviceTextures& textures,
                                 const cover_gpu::Air& air,
                                 std::vector<mrhiAccess>& reads) {
    if (!covers_->enabled()) {
        return {};
    }
    std::vector<cover_gpu::GroundTextures> grounds;
    for (std::size_t at = 0; at < grounds_.size(); ++at) {
        cover_gpu::GroundTextures& into = grounds.emplace_back();
        if (usable_[at] == 0) {
            continue;
        }
        into.height = textures.resource(grounds_[at]->height);
        for (std::size_t each = 0; each < into.weights.size(); ++each) {
            into.weights[each] = grounds_[at]->weights[each] == 0 ? 0 : textures.resource(grounds_[at]->weights[each]);
        }
    }
    RAWFRAME_TRY(covers_->addPasses(open, grounds, air));
    for (const auto& [kKey, kKind] :
         {std::pair{covers_->instances(), mrhi_accessVertex}, std::pair{covers_->arguments(), mrhi_accessIndirect}}) {
        reads.push_back(mrhiAccess{
            .resource = resourceOf(kKey),
            .kind = kKind,
            .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}});
    }
    return {};
}

result::Status Clumps::record() {
    return covers_->record();
}

} // namespace rawframe::render_scene_gpu
