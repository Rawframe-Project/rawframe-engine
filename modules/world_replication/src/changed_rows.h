#pragma once

// Which rows of a component changed since they were last looked at: what a
// reader that keeps what it made of them has to look at again. The World
// counts the writes of a block of rows, whoever wrote, so a block nothing
// wrote costs one comparison.

#include "rawframe/world/column_query.h"
#include "rawframe/world/entity.h"
#include "rawframe/world/world.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::world_replication {

class ChangedRows {
public:
    /// The rows `query` matches; its Read terms' values are those that count.
    explicit ChangedRows(world::ColumnQuery query) : query_(std::move(query)) {
    }

    /// Calls `function(chunk, first, end, changed)` for each block of rows, in
    /// the query's order: `changed` where a value in it was written or a row of
    /// it came or went since the walk before.
    template <typename Function> void walk(world::World& world, Function&& function) {
        ++walks_;
        left_.clear();
        std::size_t at = 0;
        query_.forEachChunk(world, [&](const world::ColumnChunk& found) {
            Chunk& chunk = chunkFor(found, at);
            for (std::size_t first = 0; first < found.entities.size(); first += world::ColumnChunk::kBlockRows) {
                const std::size_t kEnd = std::min(first + world::ColumnChunk::kBlockRows, found.entities.size());
                function(found, first, kEnd, take(found, chunk, first, kEnd));
            }
        });
        forgetEmptied();
    }

    /// Everything counts as changed in the next walk.
    void forget() noexcept {
        chunks_.clear();
    }

    /// The entities that were in rows the last walk found others in. One of
    /// them may be in another row, which that walk called changed, or match no
    /// more.
    [[nodiscard]] std::span<const world::EntityHandle> left() const noexcept {
        return left_;
    }

    [[nodiscard]] std::size_t heldBytes() const noexcept;

private:
    /// An archetype's rows as the last walk found them, and the version of
    /// each block.
    struct Chunk {
        std::size_t archetype = 0;
        std::vector<std::uint64_t> versions;
        std::vector<world::EntityHandle> rows;
        std::uint64_t seen = 0;
    };

    /// What is known of `found`, sized to it; `at` goes along `chunks_`.
    Chunk& chunkFor(const world::ColumnChunk& found, std::size_t& at);
    /// Whether the block changed, now known as it is.
    bool take(const world::ColumnChunk& found, Chunk& chunk, std::size_t first, std::size_t end);
    void forgetEmptied();
    void leave(std::span<const world::EntityHandle> rows);

    world::ColumnQuery query_;
    std::vector<Chunk> chunks_;
    std::vector<world::EntityHandle> left_;
    std::uint64_t walks_ = 0;
};

} // namespace rawframe::world_replication
