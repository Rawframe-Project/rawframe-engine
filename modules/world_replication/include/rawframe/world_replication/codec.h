#pragma once

// How a component's value crosses the wire: field by
// field, each at its declared width in network byte order, never as a native
// struct dump. A component's codec is fixed for the admitted replication
// table, so a value's wire size is known before it is read.

#include "rawframe/network/wire.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world/entity.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::world_replication {

/// What one field of a replicated value is. Floats cross as their IEEE-754
/// bits; a truth as one byte, nought or one; an entity (a
/// `world::EntityHandle` in memory) as the NetEntityId the receiving
/// connection knows it by, nought for one it does not know.
enum class WireKind : std::uint8_t {
    I8,
    I16,
    I32,
    I64,
    U8,
    U16,
    U32,
    U64,
    F32,
    F64,
    Bool,
    Entity
};

[[nodiscard]] constexpr std::size_t widthOf(WireKind kind) noexcept {
    switch (kind) {
    case WireKind::I8:
    case WireKind::U8:
    case WireKind::Bool:
        return 1;
    case WireKind::I16:
    case WireKind::U16:
        return 2;
    case WireKind::I32:
    case WireKind::U32:
    case WireKind::F32:
    case WireKind::Entity:
        return 4;
    case WireKind::I64:
    case WireKind::U64:
    case WireKind::F64:
        return 8;
    }
    return 0;
}

/// Bytes a field takes in memory.
[[nodiscard]] constexpr std::size_t memoryWidthOf(WireKind kind) noexcept {
    return kind == WireKind::Entity ? sizeof(world::EntityHandle) : widthOf(kind);
}

/// How one side of a connection names entities on the wire: the server by
/// the IDs of the mappings the connection has acknowledged, a client by the
/// entities mirroring them.
class EntityNames {
public:
    EntityNames() = default;
    EntityNames(const EntityNames&) = delete;
    EntityNames& operator=(const EntityNames&) = delete;
    virtual ~EntityNames() = default;

    /// Nought for an entity the connection does not know.
    [[nodiscard]] virtual std::uint32_t netOf(world::EntityHandle entity) const noexcept = 0;
    /// The null entity for an ID it does not know.
    [[nodiscard]] virtual world::EntityHandle entityOf(std::uint32_t net) const noexcept = 0;
};

struct WireField {
    std::size_t offset = 0;
    WireKind kind = WireKind::U8;
    /// An enum's case, by its number: how many the enum has. Nought for any
    /// other field.
    std::uint32_t cases = 0;
};

/// Whether every field of a value in memory holds what its kind can: a truth
/// is nought or one, a case is one its enum has, and a number is finite.
/// A server asks this of a value that a client sent before it keeps it.
/// Entities are not looked at. False for one a field lies outside of.
[[nodiscard]] bool wellFormed(std::span<const WireField> fields, std::span<const std::byte> value) noexcept;

/// The shape of a value that crosses as its bytes in memory, a command.
struct ValueForm {
    std::size_t size = 0;
    std::vector<WireField> fields;
};

/// One replicated component: its identity, its in-memory size, and every
/// field that crosses, in wire order.
struct ComponentCodec {
    schema::ComponentTypeId component;
    std::size_t size = 0;
    std::vector<WireField> fields;

    /// Bytes one value takes on the wire.
    [[nodiscard]] std::size_t wireSize() const noexcept;
    /// Whether every field lies inside the value.
    [[nodiscard]] bool valid() const noexcept;

    /// Whether a field names an entity, so its wire form depends on who
    /// receives it.
    [[nodiscard]] bool namesEntities() const noexcept;

    /// Writes the value at `value` (`size` bytes); entities by `names`, or
    /// as nought without.
    [[nodiscard]] result::Status
    encode(const std::byte* value, network::Writer& writer, const EntityNames* names = nullptr) const;
    /// Reads one value's fields into `into` (`size` bytes); bytes of the
    /// value that no field covers are left as they were. Entities by
    /// `names`, or as the null entity without.
    [[nodiscard]] result::Status
    decode(network::Reader& reader, std::byte* into, const EntityNames* names = nullptr) const;
    /// Whether `wire` is a whole value and `wellFormed`: what a server asks of
    /// an input before it keeps it.
    [[nodiscard]] bool takes(std::span<const std::byte> wire) const noexcept;
};

} // namespace rawframe::world_replication
