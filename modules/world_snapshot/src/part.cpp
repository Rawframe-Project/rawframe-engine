#include "rawframe/world_snapshot/part.h"

#include <bit>
#include <cstring>

namespace rawframe::world_snapshot {

namespace {

using schema::FieldType;

/// An entity in a component is two fields to a script, its slot and its
/// generation, one after the other.
constexpr std::string_view kSlot = ".slot";

constexpr std::size_t widthOf(FieldType type) noexcept {
    switch (type) {
    case FieldType::I8:
    case FieldType::U8:
    case FieldType::Bool:
        return 1;
    case FieldType::U32:
    case FieldType::F32:
        return 4;
    case FieldType::U64:
    case FieldType::F64:
        break;
    }
    return 8;
}

void append(std::vector<std::byte>& into, std::uint64_t value, std::size_t width) {
    for (std::size_t index = 0; index < width; ++index) {
        into.push_back(static_cast<std::byte>((value >> (8U * index)) & 0xFFU));
    }
}

/// A field's bits, and back, by its width and not by the machine's order.
std::uint64_t bitsAt(const std::byte* at, std::size_t width) noexcept {
    std::uint8_t one = 0;
    std::uint32_t four = 0;
    std::uint64_t eight = 0;
    switch (width) {
    case 1:
        std::memcpy(&one, at, width);
        return one;
    case 4:
        std::memcpy(&four, at, width);
        return four;
    default:
        std::memcpy(&eight, at, sizeof eight);
        return eight;
    }
}

void putAt(std::byte* at, std::uint64_t bits, std::size_t width) noexcept {
    const auto kOne = static_cast<std::uint8_t>(bits);
    const auto kFour = static_cast<std::uint32_t>(bits);
    switch (width) {
    case 1:
        std::memcpy(at, &kOne, width);
        return;
    case 4:
        std::memcpy(at, &kFour, width);
        return;
    default:
        std::memcpy(at, &bits, sizeof bits);
        return;
    }
}

} // namespace

void PartWriter::u8(std::uint8_t value) {
    append(bytes_, value, 1);
}

void PartWriter::u32(std::uint32_t value) {
    append(bytes_, value, 4);
}

void PartWriter::u64(std::uint64_t value) {
    append(bytes_, value, 8);
}

void PartWriter::f32(float value) {
    u32(std::bit_cast<std::uint32_t>(value));
}

void PartWriter::bytes(std::span<const std::byte> value) {
    bytes_.insert(bytes_.end(), value.begin(), value.end());
}

void PartWriter::entity(world::EntityHandle entity) {
    const auto kPlace = entity.isNull() ? places_->end() : places_->find(entity);
    u64(kPlace != places_->end() ? kPlace->second : 0);
}

void PartWriter::value(const schema::ComponentLayout& layout, const void* value) {
    const auto* const kFrom = static_cast<const std::byte*>(value);
    for (std::size_t index = 0; index < layout.fields.size(); ++index) {
        const schema::ComponentField& kField = layout.fields[index];
        if (kField.name.ends_with(kSlot)) {
            world::EntityHandle held;
            std::memcpy(&held, kFrom + kField.offset, sizeof held);
            entity(held);
            ++index;
            continue;
        }
        const std::size_t kWidth = widthOf(kField.type);
        append(bytes_, bitsAt(kFrom + kField.offset, kWidth), kWidth);
    }
}

std::span<std::byte> PartWriter::room(std::size_t count) {
    const std::size_t kAt = bytes_.size();
    bytes_.resize(kAt + count);
    return std::span{bytes_}.subspan(kAt);
}

bool PartReader::take(std::size_t count, std::span<const std::byte>& value) noexcept {
    if (failed_ || count > bytes_.size() - at_) {
        failed_ = true;
        return false;
    }
    value = bytes_.subspan(at_, count);
    at_ += count;
    return true;
}

bool PartReader::little(std::uint64_t& value, std::size_t width) noexcept {
    std::span<const std::byte> taken;
    if (!take(width, taken)) {
        return false;
    }
    value = 0;
    for (std::size_t index = 0; index < width; ++index) {
        value |= std::to_integer<std::uint64_t>(taken[index]) << (8U * index);
    }
    return true;
}

bool PartReader::u8(std::uint8_t& value) noexcept {
    std::uint64_t wide = value;
    const bool kRead = little(wide, 1);
    value = static_cast<std::uint8_t>(wide);
    return kRead;
}

bool PartReader::u32(std::uint32_t& value) noexcept {
    std::uint64_t wide = value;
    const bool kRead = little(wide, 4);
    value = static_cast<std::uint32_t>(wide);
    return kRead;
}

bool PartReader::u64(std::uint64_t& value) noexcept {
    return little(value, 8);
}

bool PartReader::f32(float& value) noexcept {
    auto bits = std::bit_cast<std::uint32_t>(value);
    const bool kRead = u32(bits);
    value = std::bit_cast<float>(bits);
    return kRead;
}

bool PartReader::entity(world::EntityHandle& entity) noexcept {
    std::uint64_t place = 0;
    if (!u64(place) || place > handles_.size()) {
        failed_ = true;
        return false;
    }
    entity = place == 0 ? world::EntityHandle{} : handles_[static_cast<std::size_t>(place - 1)];
    return true;
}

bool PartReader::value(const schema::ComponentLayout& layout, void* value) noexcept {
    auto* const kInto = static_cast<std::byte*>(value);
    for (std::size_t index = 0; index < layout.fields.size(); ++index) {
        const schema::ComponentField& kField = layout.fields[index];
        if (kField.name.ends_with(kSlot)) {
            world::EntityHandle held;
            if (!entity(held)) {
                return false;
            }
            std::memcpy(kInto + kField.offset, &held, sizeof held);
            ++index;
            continue;
        }
        const std::size_t kWidth = widthOf(kField.type);
        std::uint64_t bits = 0;
        if (!little(bits, kWidth) || (kField.type == FieldType::Bool && bits > 1)) {
            failed_ = true;
            return false;
        }
        putAt(kInto + kField.offset, bits, kWidth);
    }
    return true;
}

bool PartReader::key(world::EntityHandle& entity, world::EntityHandle before) noexcept {
    world::EntityHandle read;
    if (!this->entity(read)) {
        return false;
    }
    constexpr std::uint32_t kGone = 1U << 30U;
    if (read.isNull() && !before.isNull()) {
        // Far past any generation the slot will see before the next step.
        read = {.slot = before.slot,
                .generation = before.generation < kGone ? before.generation + kGone : before.generation + 1};
    } else if (!read.isNull() && !(before < read)) {
        failed_ = true;
        return false;
    }
    entity = read;
    return true;
}

} // namespace rawframe::world_snapshot
