#pragma once

#include "rawframe/schema/component.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/entity.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace rawframe::world::detail {

/// The rows whose writes are counted together: what one row's write wakes for
/// a reader that keeps what it saw, and not the whole column.
inline constexpr std::size_t kBlockRows = 64;

/// One component's values for every row of an archetype, in one aligned
/// allocation. Tags have no column.
struct Column {
    schema::ComponentRuntimeId component;
    std::size_t size = 0;
    std::size_t alignment = 1;
    schema::ComponentOperations operations;
    std::byte* data = nullptr;
    /// How many times all its values were handed out to be written, and how
    /// many times one of each block's rows was. Neither ever goes back, so two
    /// counts that have not moved since a reader last looked say nothing wrote
    /// the block.
    std::uint64_t written = 0;
    std::vector<std::uint64_t> writtenIn;

    [[nodiscard]] void* at(std::size_t row) const noexcept {
        return data + (row * size);
    }

    /// The row's value, handed out to be written.
    [[nodiscard]] void* write(std::size_t row) noexcept {
        ++writtenIn[row / kBlockRows];
        return at(row);
    }

    /// Moves a value in. Plain data described only by its layout, such as a
    /// Kest-declared component, has no operations and moves as bytes.
    void moveConstruct(void* destination, void* source) const noexcept {
        if (operations.moveConstruct != nullptr) {
            operations.moveConstruct(destination, source);
        } else {
            std::memcpy(destination, source, size);
        }
    }

    void destroy(void* value) const noexcept {
        if (operations.destroy != nullptr) {
            operations.destroy(value);
        }
    }
};

/// All entities with exactly one set of component types, stored as columns.
/// Rows are dense: removing one moves the last row into its place, so row order
/// changes only in response to structural operations, which are themselves
/// deterministic.
class Archetype {
public:
    Archetype(std::vector<schema::ComponentRuntimeId> components, const schema::SchemaRegistry& registry);
    Archetype(const Archetype&) = delete;
    Archetype& operator=(const Archetype&) = delete;
    ~Archetype();

    [[nodiscard]] std::span<const schema::ComponentRuntimeId> components() const noexcept {
        return components_;
    }
    [[nodiscard]] bool has(schema::ComponentRuntimeId component) const noexcept;
    /// The column holding `component`, or -1 for a tag or an absent component.
    [[nodiscard]] int columnIndex(schema::ComponentRuntimeId component) const noexcept;
    [[nodiscard]] Column& column(int index) noexcept {
        return columns_[static_cast<std::size_t>(index)];
    }
    [[nodiscard]] const Column& column(int index) const noexcept {
        return columns_[static_cast<std::size_t>(index)];
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return entities_.size();
    }
    [[nodiscard]] EntityHandle entity(std::size_t row) const noexcept {
        return entities_[row];
    }
    [[nodiscard]] std::span<const EntityHandle> entities() const noexcept {
        return entities_;
    }

    /// Appends a row for `entity` and returns its index. Every column's value at
    /// that row is uninitialized until the caller constructs it.
    std::size_t appendRow(EntityHandle entity);

    /// How many times a row of the block came or went: one that has not moved
    /// since a reader last looked says each of them is where it was.
    [[nodiscard]] std::uint64_t reshaped(std::size_t block) const noexcept {
        return reshapedIn_[block];
    }

    /// Bytes its columns and rows hold, at their capacity.
    [[nodiscard]] std::size_t heldBytes() const noexcept;

    /// Destroys the row's values and fills the hole with the last row. Returns
    /// the entity now at `row`, or the null handle if `row` was the last.
    EntityHandle removeRow(std::size_t row) noexcept;

    // Cached transitions: the archetype reached by adding or removing one
    // component. Indices into the World's archetype list.
    struct Edge {
        schema::ComponentRuntimeId component;
        std::uint32_t archetype;
    };
    std::vector<Edge> addEdges;
    std::vector<Edge> removeEdges;

private:
    void grow();

    std::vector<schema::ComponentRuntimeId> components_; // sorted
    std::vector<Column> columns_;                        // sorted by component
    std::vector<EntityHandle> entities_;
    std::size_t capacity_ = 0;
    std::vector<std::uint64_t> reshapedIn_;
};

} // namespace rawframe::world::detail
