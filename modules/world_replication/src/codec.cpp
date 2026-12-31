#include "rawframe/world_replication/codec.h"

#include "rawframe/world_replication/errors.h"

#include <bit>
#include <cmath>
#include <cstring>

static_assert(std::endian::native == std::endian::little, "values are read from memory as little-endian");

namespace rawframe::world_replication {

namespace {

/// Whether the bits of a field, as a whole number, are ones its kind has. The
/// decoder asks no number to be finite: a World's own may be anything.
bool named(const WireField& field, std::uint64_t bits) noexcept {
    return (field.kind != WireKind::Bool || bits <= 1) && (field.cases == 0 || bits < field.cases);
}

} // namespace

bool wellFormed(std::span<const WireField> fields, std::span<const std::byte> value) noexcept {
    for (const WireField& field : fields) {
        const std::size_t kWidth = memoryWidthOf(field.kind);
        if (field.offset > value.size() || kWidth > value.size() - field.offset) {
            return false;
        }
        if (field.kind == WireKind::Entity) {
            continue;
        }
        std::uint64_t bits = 0;
        std::memcpy(&bits, value.data() + field.offset, kWidth);
        if (!named(field, bits)) {
            return false;
        }
        if ((field.kind == WireKind::F32 && !std::isfinite(std::bit_cast<float>(static_cast<std::uint32_t>(bits)))) ||
            (field.kind == WireKind::F64 && !std::isfinite(std::bit_cast<double>(bits)))) {
            return false;
        }
    }
    return true;
}

std::size_t ComponentCodec::wireSize() const noexcept {
    std::size_t total = 0;
    for (const WireField& field : fields) {
        total += widthOf(field.kind);
    }
    return total;
}

bool ComponentCodec::valid() const noexcept {
    for (const WireField& field : fields) {
        if (field.offset + memoryWidthOf(field.kind) > size) {
            return false;
        }
    }
    return component.valid();
}

bool ComponentCodec::namesEntities() const noexcept {
    for (const WireField& field : fields) {
        if (field.kind == WireKind::Entity) {
            return true;
        }
    }
    return false;
}

result::Status ComponentCodec::encode(const std::byte* value, network::Writer& writer, const EntityNames* names) const {
    for (const WireField& field : fields) {
        const std::size_t kWidth = widthOf(field.kind);
        // Native bytes into a whole number, then out most significant first.
        std::uint64_t bits = 0;
        if (field.kind == WireKind::Entity) {
            world::EntityHandle entity;
            std::memcpy(&entity, value + field.offset, sizeof entity);
            bits = names != nullptr && !entity.isNull() ? names->netOf(entity) : 0;
        } else {
            std::memcpy(&bits, value + field.offset, kWidth);
        }
        if (field.kind == WireKind::Bool) {
            bits = bits != 0 ? 1 : 0;
        }
        std::byte wire[8];
        for (std::size_t index = 0; index < kWidth; ++index) {
            wire[index] = static_cast<std::byte>((bits >> (8U * (kWidth - 1U - index))) & 0xFFU);
        }
        RAWFRAME_TRY(writer.bytes(std::span{wire, kWidth}));
    }
    return {};
}

result::Status ComponentCodec::decode(network::Reader& reader, std::byte* into, const EntityNames* names) const {
    for (const WireField& field : fields) {
        const std::size_t kWidth = widthOf(field.kind);
        RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kWire, reader.bytes(kWidth));
        std::uint64_t bits = 0;
        for (const std::byte kByte : kWire) {
            bits = (bits << 8U) | std::to_integer<std::uint8_t>(kByte);
        }
        if (!named(field, bits)) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                kReplicationDomain,
                                code(ReplicationError::Malformed),
                                "a truth crossed as something other than nought or one, or a case its enum has not");
        }
        if (field.kind == WireKind::Entity) {
            const world::EntityHandle kEntity = names != nullptr && bits != 0
                                                    ? names->entityOf(static_cast<std::uint32_t>(bits))
                                                    : world::EntityHandle{};
            std::memcpy(into + field.offset, &kEntity, sizeof kEntity);
            continue;
        }
        std::memcpy(into + field.offset, &bits, kWidth);
    }
    return {};
}

bool ComponentCodec::takes(std::span<const std::byte> wire) const {
    std::vector<std::byte> value(size);
    network::Reader reader{wire};
    return decode(reader, value.data()).has_value() && reader.remaining() == 0 && wellFormed(fields, value);
}

} // namespace rawframe::world_replication
