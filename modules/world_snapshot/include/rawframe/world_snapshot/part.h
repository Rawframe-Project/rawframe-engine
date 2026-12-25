#pragma once

// What a checkpoint keeps besides the World: the state of something that
// steps with it and that its components do not say, such as the contacts a
// physics library settles from one step to the next. Whoever has such state
// gives a StatePart; the checkpoint holds its bytes in a chunk of its own,
// and a restore gives them back once the World is whole again.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/layout.h"
#include "rawframe/world/world.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rawframe::world_snapshot {

/// Writes a part's bytes, little-endian, field by field. Entities are written
/// by their places in the checkpoint, since a restore gives them other
/// handles.
class PartWriter {
public:
    using Places = std::unordered_map<world::EntityHandle, std::uint64_t>;

    explicit PartWriter(const Places& places) noexcept : places_(&places) {
    }

    void u8(std::uint8_t value);
    void u32(std::uint32_t value);
    void u64(std::uint64_t value);
    void f32(float value);
    void bytes(std::span<const std::byte> value);
    /// `entity`, or none for one that is null or gone.
    void entity(world::EntityHandle entity);
    /// A component's fields as `layout` lists them.
    void value(const schema::ComponentLayout& layout, const void* value);
    /// Room for `count` bytes more, for what writes them itself.
    [[nodiscard]] std::span<std::byte> room(std::size_t count);

    [[nodiscard]] std::vector<std::byte>& data() noexcept {
        return bytes_;
    }

private:
    const Places* places_;
    std::vector<std::byte> bytes_;
};

/// Reads them back. A read past the end, or of an entity the checkpoint does
/// not have, fails and leaves its value alone, and so does every read after.
class PartReader {
public:
    PartReader(std::span<const std::byte> bytes, std::span<const world::EntityHandle> handles) noexcept
        : bytes_(bytes), handles_(handles) {
    }

    [[nodiscard]] bool u8(std::uint8_t& value) noexcept;
    [[nodiscard]] bool u32(std::uint32_t& value) noexcept;
    [[nodiscard]] bool u64(std::uint64_t& value) noexcept;
    [[nodiscard]] bool f32(float& value) noexcept;
    [[nodiscard]] bool take(std::size_t count, std::span<const std::byte>& value) noexcept;
    [[nodiscard]] bool entity(world::EntityHandle& entity) noexcept;
    [[nodiscard]] bool value(const schema::ComponentLayout& layout, void* value) noexcept;
    /// The next key of a map that was written in the order of its entities.
    /// One whose entity was gone keeps its turn, by a handle no entity has,
    /// just after `before`, so that it is let go when the others that are gone
    /// are; with nothing before it there is none such, and the key is null.
    [[nodiscard]] bool key(world::EntityHandle& entity, world::EntityHandle before) noexcept;

    [[nodiscard]] std::size_t remaining() const noexcept {
        return failed_ ? 0 : bytes_.size() - at_;
    }

private:
    [[nodiscard]] bool little(std::uint64_t& value, std::size_t width) noexcept;

    std::span<const std::byte> bytes_;
    std::span<const world::EntityHandle> handles_;
    std::size_t at_ = 0;
    bool failed_ = false;
};

class StatePart {
public:
    StatePart() = default;
    StatePart(const StatePart&) = delete;
    StatePart& operator=(const StatePart&) = delete;
    virtual ~StatePart() = default;

    /// What the part is known by in a checkpoint, for good, and in a log.
    [[nodiscard]] virtual base::Bits128 partIdentity() const noexcept = 0;
    [[nodiscard]] virtual std::string_view partName() const noexcept = 0;

    /// Writes the state as it is between two ticks of `world`; nothing where
    /// there is none yet. Changes nothing a later step could tell.
    [[nodiscard]] virtual result::Status capturePart(const world::World& world, PartWriter& into) const = 0;

    /// Takes the state back, `world` whole and nothing stepped since. False
    /// where the bytes are another library's, or of a World set up otherwise:
    /// the state is then left as it was and the World's components speak for
    /// themselves. Bytes that are neither are refused. They are untrusted.
    [[nodiscard]] virtual result::Result<bool> restorePart(const world::World& world, PartReader& from) = 0;
};

} // namespace rawframe::world_snapshot
