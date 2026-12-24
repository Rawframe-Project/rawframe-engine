#pragma once

// The device's memory for meshes: a few large buffers, in which each mesh is
// given a place, so that a mesh that comes into view asks the system for none
// and meshes beside each other are drawn without another buffer being bound.

#include "blocks.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <maul-rhi/resources.h>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::render_scene_gpu {

/// Places handed out of so many units, each the smallest free run that holds it,
/// and joined with what is free beside it when it comes back.
class FreeRuns {
public:
    explicit FreeRuns(std::uint64_t units);

    /// Where `units`, at least one, begin; none where no run holds them.
    [[nodiscard]] std::optional<std::uint64_t> take(std::uint64_t units);
    /// Gives back what `take` gave.
    void give(std::uint64_t first, std::uint64_t units);

private:
    void add(std::uint64_t first, std::uint64_t units);

    /// Each run's units by where it begins, and the runs by their units.
    std::map<std::uint64_t, std::uint64_t> free_;
    std::set<std::pair<std::uint64_t, std::uint64_t>> bySize_;
};

/// What of meshes a block holds. Vertices lie in it as two arrays, all
/// positions and then the rest of all, so that one number places both; words are
/// what a storage binding reads: influences, and color and values.
enum class Kept : std::uint8_t {
    Vertices,
    Indices,
    Words
};
inline constexpr std::size_t kKept = 3;

/// The vertices or indices in a unit: a storage binding of either array may then
/// begin at every unit on every device.
inline constexpr std::uint64_t kUnitElements = 64;
/// The bytes of a unit of each kind.
inline constexpr std::array<std::uint64_t, kKept> kUnitBytes = {
    kUnitElements * (kPositionBytes + kShadingBytes), kUnitElements * sizeof(std::uint32_t), 256};

/// Units in one of the blocks; none in no block.
struct MeshPlace {
    std::uint32_t block = 0;
    std::uint64_t first = 0;
    std::uint64_t units = 0;
};

class MeshBlocks {
public:
    /// Holds `most` blocks at the most, which a frame's resources bound.
    MeshBlocks(mrhiDevice* native, std::size_t most) noexcept : native_(native), most_(most) {
    }
    MeshBlocks(const MeshBlocks&) = delete;
    MeshBlocks& operator=(const MeshBlocks&) = delete;
    ~MeshBlocks();

    /// Makes blocks for meshes of so many units of each kind, those there
    /// counted, and an eighth more, since a run's end is often too short for the
    /// next mesh: what a game holds, asked for before its first picture. One
    /// larger than any block gets its own. Past the most that is made ahead each
    /// kind has its share of it; fewer where the device has no more.
    void expect(std::span<const std::array<std::uint64_t, kKept>> meshes);
    /// A place for `units`, in a block made for it where none has room, each
    /// twice as large as the last; none where the device has no more.
    [[nodiscard]] std::optional<MeshPlace> take(Kept kept, std::uint64_t units);
    /// Gives back a place. Nothing waits for the frames that still draw from it:
    /// what is written there next comes after them on the device.
    void give(const MeshPlace& place);

    [[nodiscard]] mrhiBufferId buffer(std::uint32_t block) const noexcept {
        return blocks_[block]->buffer;
    }
    /// The blocks and those no longer there, by which `MeshPlace::block` counts.
    [[nodiscard]] std::size_t size() const noexcept {
        return blocks_.size();
    }
    /// Where the vertices of a place begin in their block's second array.
    [[nodiscard]] std::uint64_t shadingAt(const MeshPlace& place) const noexcept;
    /// The bytes of all blocks; how many were made for a mesh and not ahead, and
    /// the longest that one of those took.
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] std::uint64_t late() const noexcept {
        return late_;
    }
    [[nodiscard]] std::chrono::nanoseconds slowestLate() const noexcept {
        return slowestLate_;
    }

private:
    struct Block {
        Kept kept = Kept::Vertices;
        mrhiBufferId buffer{};
        std::uint64_t units = 0;
        FreeRuns runs;
        /// For one mesh larger than any block, with which it goes.
        bool alone = false;
    };

    /// Which block that is; none where the device has no room for it.
    std::optional<std::uint32_t> make(Kept kept, std::uint64_t units, bool alone);

    mrhiDevice* native_ = nullptr;
    std::size_t most_ = 0;
    std::vector<std::optional<Block>> blocks_;
    std::uint64_t bytes_ = 0;
    std::uint64_t late_ = 0;
    std::chrono::nanoseconds slowestLate_{};
};

} // namespace rawframe::render_scene_gpu
