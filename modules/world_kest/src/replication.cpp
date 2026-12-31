#include "rawframe/world_kest/replication.h"

#include "rawframe/world_replication/errors.h"

#include <algorithm>
#include <optional>

namespace rawframe::world_kest {

namespace {

std::optional<world_replication::WireKind> wireKind(kest::FieldKind kind) noexcept {
    using world_replication::WireKind;
    switch (kind) {
    case kest::FieldKind::I8:
        return WireKind::I8;
    case kest::FieldKind::I16:
        return WireKind::I16;
    case kest::FieldKind::I32:
        return WireKind::I32;
    case kest::FieldKind::I64:
        return WireKind::I64;
    case kest::FieldKind::U8:
        return WireKind::U8;
    case kest::FieldKind::U16:
        return WireKind::U16;
    case kest::FieldKind::U32:
        return WireKind::U32;
    case kest::FieldKind::U64:
        return WireKind::U64;
    case kest::FieldKind::F32:
        return WireKind::F32;
    case kest::FieldKind::F64:
        return WireKind::F64;
    case kest::FieldKind::Bool:
        return WireKind::Bool;
    // Both sides run one build, so a tag crosses as its number, which the
    // codec checks names a case.
    case kest::FieldKind::Tag:
        return WireKind::I32;
    case kest::FieldKind::Payload:
    case kest::FieldKind::Held:
    case kest::FieldKind::Other:
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace

result::Result<world_replication::ValueForm> formOf(const kest::TypeLayout& layout) {
    world_replication::ValueForm form{.size = layout.size, .fields = {}};
    for (const kest::Field& field : layout.fields) {
        const auto kKind =
            field.kind == kest::FieldKind::Held ? world_replication::WireKind::Bool : wireKind(field.kind);
        if (!kKind) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::Unsupported,
                             world_replication::kReplicationDomain,
                             world_replication::code(world_replication::ReplicationError::FieldUnsupported),
                             "a value that a client sends has a field that cannot be checked: it may hold numbers, "
                             "truths, cases that carry nothing, and optionals of these")
                    .error()
                    .withContext("field", field.name)};
        }
        form.fields.push_back(world_replication::WireField{
            .offset = field.offset, .kind = *kKind, .cases = static_cast<std::uint32_t>(field.cases.size())});
    }
    return form;
}

result::Result<world_replication::ComponentCodec>
codecFor(schema::ComponentTypeId component, const kest::TypeLayout& layout, std::span<const std::string> entities) {
    world_replication::ComponentCodec codec{.component = component, .size = layout.size, .fields = {}};
    const auto kEntityPart = [&entities](const std::string& name, std::string_view part) {
        return std::ranges::any_of(entities, [&](const std::string& entity) {
            return name.size() == entity.size() + part.size() && name.starts_with(entity) && name.ends_with(part);
        });
    };
    for (const kest::Field& field : layout.fields) {
        // An entity crosses once, by its slot's place; its generation with it.
        if (kEntityPart(field.name, ".generation")) {
            continue;
        }
        if (kEntityPart(field.name, ".slot")) {
            codec.fields.push_back(
                world_replication::WireField{.offset = field.offset, .kind = world_replication::WireKind::Entity});
            continue;
        }
        const auto kKind = wireKind(field.kind);
        if (!kKind) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::Unsupported,
                             world_replication::kReplicationDomain,
                             world_replication::code(world_replication::ReplicationError::FieldUnsupported),
                             "a replicated Kest type has a field that is not a number or a truth")
                    .error()
                    .withContext("field", field.name)};
        }
        codec.fields.push_back(world_replication::WireField{
            .offset = field.offset, .kind = *kKind, .cases = static_cast<std::uint32_t>(field.cases.size())});
    }
    if (layout.fields.empty() && layout.size != 0) {
        return result::fail(result::ErrorClass::Unsupported,
                            world_replication::kReplicationDomain,
                            world_replication::code(world_replication::ReplicationError::FieldUnsupported),
                            "a replicated Kest type is read by its tag, not field by field");
    }
    return codec;
}

} // namespace rawframe::world_kest
