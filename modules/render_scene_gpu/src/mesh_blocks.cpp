#include "rawframe/render/rf_steps.h"
#include "mesh_blocks.h"

#include <algorithm>
#include <iterator>

namespace rawframe::render_scene_gpu {

namespace {
mrhiResult rfBuffer(mrhiDevice* device, const mrhiBufferDef* def, mrhiBufferId* out) {
    const auto kBegan = std::chrono::steady_clock::now();
    const mrhiResult kMade = mrhiCreateBuffer(device, def, out);
    render::rfSteps.buffers += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - kBegan).count();
    ++render::rfSteps.buffersMade;
    return kMade;
}
} // namespace

namespace {

/// A block's bytes at the least and at the most: a small game's meshes take
/// little, and a large one's few blocks, each well within what a buffer and a
/// storage binding may be on every device.
constexpr std::uint64_t kLeastBlock = 1ULL << 20U;
constexpr std::uint64_t kMostBlock = 64ULL << 20U;
/// What is made ahead at the most, whatever a game holds: a card also has the
/// textures to hold, and other programs.
constexpr std::uint64_t kMostAhead = 1ULL << 30U;

std::uint64_t unitBytesOf(Kept kept) noexcept {
    return kUnitBytes.at(static_cast<std::size_t>(kept));
}

} // namespace

FreeRuns::FreeRuns(std::uint64_t units) {
    add(0, units);
}

void FreeRuns::add(std::uint64_t first, std::uint64_t units) {
    if (units > 0) {
        free_.emplace(first, units);
        bySize_.emplace(units, first);
    }
}

std::optional<std::uint64_t> FreeRuns::take(std::uint64_t units) {
    const auto kFound = bySize_.lower_bound({units, 0});
    if (kFound == bySize_.end()) {
        return std::nullopt;
    }
    const auto [kUnits, kFirst] = *kFound;
    bySize_.erase(kFound);
    free_.erase(kFirst);
    add(kFirst + units, kUnits - units);
    return kFirst;
}

void FreeRuns::give(std::uint64_t first, std::uint64_t units) {
    const auto kDrop = [this](std::map<std::uint64_t, std::uint64_t>::iterator run) {
        bySize_.erase({run->second, run->first});
        free_.erase(run);
    };
    if (const auto kNext = free_.find(first + units); kNext != free_.end()) {
        units += kNext->second;
        kDrop(kNext);
    }
    if (const auto kAfter = free_.lower_bound(first); kAfter != free_.begin()) {
        if (const auto kBefore = std::prev(kAfter); kBefore->first + kBefore->second == first) {
            first = kBefore->first;
            units += kBefore->second;
            kDrop(kBefore);
        }
    }
    add(first, units);
}

MeshBlocks::~MeshBlocks() {
    for (const std::optional<Block>& kBlock : blocks_) {
        if (kBlock.has_value()) {
            static_cast<void>(mrhiDestroyBuffer(native_, kBlock->buffer));
        }
    }
}

std::optional<std::uint32_t> MeshBlocks::make(Kept kept, std::uint64_t units, bool alone) {
    const auto kFree = std::ranges::find_if(blocks_, [](const std::optional<Block>& block) {
        return !block.has_value();
    });
    if (kFree == blocks_.end() && blocks_.size() >= most_) {
        return std::nullopt;
    }
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = units * unitBytesOf(kept);
    // A skinned mesh's vertices are read by skinning too.
    def.usage = mrhi_bufferCopyDestination;
    def.usage |= kept == Kept::Indices ? mrhi_bufferIndex : mrhi_bufferStorage;
    if (kept == Kept::Vertices) {
        def.usage |= mrhi_bufferVertex;
    }
    Block made{.kept = kept, .units = units, .runs = FreeRuns{units}, .alone = alone};
    if (rfBuffer(native_, &def, &made.buffer) != mrhi_success) {
        return std::nullopt;
    }
    bytes_ += def.size;
    const auto kAt = static_cast<std::uint32_t>(kFree - blocks_.begin());
    if (kFree == blocks_.end()) {
        blocks_.emplace_back(std::move(made));
    } else {
        *kFree = std::move(made);
    }
    return kAt;
}

void MeshBlocks::expect(const std::array<std::uint64_t, kKept>& units) {
    for (std::size_t at = 0; at < kKept; ++at) {
        const auto kThis = static_cast<Kept>(at);
        std::uint64_t left = units.at(at) + (units.at(at) / 8);
        for (const std::optional<Block>& kBlock : blocks_) {
            if (kBlock.has_value() && kBlock->kept == kThis && !kBlock->alone) {
                left -= std::min(left, kBlock->units);
            }
        }
        while (left > 0 && bytes_ < kMostAhead) {
            const std::uint64_t kUnits =
                std::clamp(left, kLeastBlock / unitBytesOf(kThis), kMostBlock / unitBytesOf(kThis));
            if (!make(kThis, kUnits, false).has_value()) {
                return;
            }
            left -= std::min(left, kUnits);
        }
    }
}

std::optional<MeshPlace> MeshBlocks::take(Kept kept, std::uint64_t units) {
    // The first with room, so that what is let go empties the last ones.
    std::uint64_t largest = 0;
    for (std::uint32_t at = 0; at < blocks_.size(); ++at) {
        std::optional<Block>& block = blocks_[at];
        if (!block.has_value() || block->kept != kept || block->alone) {
            continue;
        }
        largest = std::max(largest, block->units);
        if (const std::optional<std::uint64_t> kFirst = block->runs.take(units); kFirst.has_value()) {
            return MeshPlace{.block = at, .first = *kFirst, .units = units};
        }
    }
    const std::uint64_t kMost = kMostBlock / unitBytesOf(kept);
    const bool kAlone = units > kMost;
    const std::uint64_t kUnits =
        kAlone ? units : std::max(units, std::clamp(largest * 2, kLeastBlock / unitBytesOf(kept), kMost));
    const auto kBegan = std::chrono::steady_clock::now();
    const std::optional<std::uint32_t> kMade = make(kept, kUnits, kAlone);
    if (!kMade.has_value()) {
        return std::nullopt;
    }
    ++late_;
    slowestLate_ = std::max(
        slowestLate_, std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - kBegan));
    return MeshPlace{.block = *kMade, .first = blocks_[*kMade]->runs.take(units).value_or(0), .units = units};
}

void MeshBlocks::give(const MeshPlace& place) {
    if (place.units == 0) {
        return;
    }
    std::optional<Block>& block = blocks_[place.block];
    if (block->alone) {
        // Maul RHI retires what a frame still uses once the frame is done.
        static_cast<void>(mrhiDestroyBuffer(native_, block->buffer));
        bytes_ -= block->units * unitBytesOf(block->kept);
        block.reset();
        return;
    }
    block->runs.give(place.first, place.units);
}

std::uint64_t MeshBlocks::shadingAt(const MeshPlace& place) const noexcept {
    return kUnitElements * ((blocks_[place.block]->units * kPositionBytes) + (place.first * kShadingBytes));
}

} // namespace rawframe::render_scene_gpu
