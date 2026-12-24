#pragma once

#include "rawframe/base/assert.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/archetype.h"
#include "rawframe/world/entity.h"
#include "rawframe/world/world.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::world {

/// How a ColumnQuery term uses its component, as the typed Query's terms do.
enum class Access : std::uint8_t {
    Read,
    Write,
    With,
    Without
};

struct ColumnTerm {
    schema::ComponentRuntimeId component;
    Access access = Access::Read;
};

/// One matching archetype's rows: its entities and, for each Read and Write
/// term in term order, the first byte of that component's column. Row `n` of
/// a column is at `columns[i] + n * size` for the component's size.
///
/// `archetype` names the archetype in its World. `version` is of a block of
/// `kBlockRows` rows, the first from row nought: it moves whenever a row of the
/// block came or went or a value in one of those columns there was handed out
/// to be written, by this chunk's Write terms too. A reader that saw the same
/// archetype, block and version before sees the same rows and values; where
/// they lie in memory may have changed.
struct ColumnChunk {
    static constexpr std::size_t kBlockRows = detail::kBlockRows;

    std::span<const EntityHandle> entities;
    std::span<std::byte* const> columns;
    std::size_t archetype = 0;

    [[nodiscard]] std::uint64_t version(std::size_t block) const noexcept {
        std::uint64_t version = rows->reshaped(block);
        for (const int kColumn : read) {
            const detail::Column& column = rows->column(kColumn);
            version += column.written + column.writtenIn[block];
        }
        return version;
    }

    /// What `version` counts from.
    const detail::Archetype* rows = nullptr;
    std::span<const int> read;
};

/// The Query of code that knows components only by runtime ID: a script, a
/// tool, a replication pass. Same matching and the same deterministic order as
/// Query, handed out an archetype at a time. A query serves one World.
class ColumnQuery {
public:
    /// Refuses (`invalid_argument`) a component not in the registry, a
    /// component named twice, and a Read or Write of a tag.
    [[nodiscard]] static result::Result<ColumnQuery> resolve(std::span<const ColumnTerm> terms,
                                                             const schema::SchemaRegistry& registry);

    /// Calls `function(const ColumnChunk&)` once per matching archetype that
    /// has rows, in archetype creation order.
    template <typename Function> void forEachChunk(World& world, Function&& function) {
        refresh(world);
        const auto kArchetypes = world.archetypes();
        for (const Match& match : matches_) {
            detail::Archetype& archetype = *kArchetypes[match.archetype];
            if (archetype.size() == 0) {
                continue;
            }
            for (std::size_t index = 0; index < match.columns.size(); ++index) {
                detail::Column& column = archetype.column(match.columns[index]);
                column.written += match.writes[index] ? 1 : 0;
                columns_[index] = column.data;
            }
            function(ColumnChunk{.entities = archetype.entities(),
                                 .columns = columns_,
                                 .archetype = match.archetype,
                                 .rows = &archetype,
                                 .read = match.columns});
        }
    }

    /// How many entities match now.
    [[nodiscard]] std::size_t count(World& world);

    [[nodiscard]] std::span<const ColumnTerm> terms() const noexcept {
        return terms_;
    }
    /// The components read and written, for a system's declaration.
    [[nodiscard]] std::vector<schema::ComponentRuntimeId> reads() const;
    [[nodiscard]] std::vector<schema::ComponentRuntimeId> writes() const;

private:
    struct Match {
        std::size_t archetype;
        std::vector<int> columns;
        /// Whether each column is a Write term's.
        std::vector<bool> writes;
    };

    void refresh(const World& world);

    std::vector<ColumnTerm> terms_;
    const World* world_ = nullptr;
    std::size_t seen_ = 0;
    std::vector<Match> matches_;
    std::vector<std::byte*> columns_;
};

} // namespace rawframe::world
