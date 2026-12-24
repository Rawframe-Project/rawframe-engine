#include "changed_rows.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace rawframe::world_replication {

namespace {

/// Of a block never looked at. The World's versions count up from nought.
constexpr std::uint64_t kUnseen = ~std::uint64_t{0};

} // namespace

ChangedRows::Chunk& ChangedRows::chunkFor(const world::ColumnChunk& found, std::size_t& at) {
    // Both in archetype order. One passed over has no rows any more.
    while (at < chunks_.size() && chunks_[at].archetype < found.archetype) {
        ++at;
    }
    if (at == chunks_.size() || chunks_[at].archetype != found.archetype) {
        chunks_.insert(chunks_.begin() + static_cast<std::ptrdiff_t>(at), Chunk{.archetype = found.archetype});
    }
    Chunk& chunk = chunks_[at];
    chunk.seen = walks_;
    const std::size_t kRows = found.entities.size();
    if (chunk.rows.size() > kRows) {
        leave(std::span{chunk.rows}.subspan(kRows));
    }
    chunk.rows.resize(kRows);
    chunk.versions.resize((kRows + world::ColumnChunk::kBlockRows - 1) / world::ColumnChunk::kBlockRows, kUnseen);
    return chunk;
}

bool ChangedRows::take(const world::ColumnChunk& found, Chunk& chunk, std::size_t first, std::size_t end) {
    const std::size_t kBlock = first / world::ColumnChunk::kBlockRows;
    const std::uint64_t kVersion = found.version(kBlock);
    if (std::exchange(chunk.versions[kBlock], kVersion) == kVersion) {
        return false;
    }
    const std::span<world::EntityHandle> kThen = std::span{chunk.rows}.subspan(first, end - first);
    const std::span<const world::EntityHandle> kNow = found.entities.subspan(first, end - first);
    if (!std::ranges::equal(kThen, kNow)) {
        leave(kThen);
        std::ranges::copy(kNow, kThen.begin());
    }
    return true;
}

void ChangedRows::forgetEmptied() {
    std::erase_if(chunks_, [this](const Chunk& chunk) {
        if (chunk.seen == walks_) {
            return false;
        }
        leave(chunk.rows);
        return true;
    });
}

void ChangedRows::leave(std::span<const world::EntityHandle> rows) {
    std::ranges::copy_if(rows, std::back_inserter(left_), [](world::EntityHandle entity) {
        return !entity.isNull();
    });
}

std::size_t ChangedRows::heldBytes() const noexcept {
    std::size_t bytes = (chunks_.capacity() * sizeof(Chunk)) + (left_.capacity() * sizeof(world::EntityHandle));
    for (const Chunk& kChunk : chunks_) {
        bytes += (kChunk.versions.capacity() * sizeof(std::uint64_t)) +
                 (kChunk.rows.capacity() * sizeof(world::EntityHandle));
    }
    return bytes;
}

} // namespace rawframe::world_replication
