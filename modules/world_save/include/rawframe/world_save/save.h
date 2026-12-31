#pragma once

// Curated game saves, generation 1: a game declares a save
// document as the components it keeps of its persistent entities
// (world/persistent.h). Capture reads exactly that projection of a committed
// World into canonical bytes; reading checks every byte before anything
// happens and stages the result; applying stages it into a running World
// through one command buffer at a barrier, completely or not at all. Where
// the bytes are kept is a storage provider's business (store.h).
//
// A save written under an older declaration of the same document is
// migrated as it is read, by field name, with no game code: a
// field kept keeps its value, widened if its kind grew; a field added
// starts at nought; a field or component removed is dropped; a component
// added is one the save says nothing of. Any other change is refused.
//
// The container, little-endian throughout:
//
//   magic "RFSAVE\0\0", format u32 (2)
//   namespace: 16 bytes, the persistence namespace identities belong to
//   document: u16 length, its name's bytes
//   components: u32 count, then each: type id 16 bytes, layout mark u64,
//     size u32, field count u16, then each field: name (u8 length, bytes),
//     offset u32, kind u8
//   entities: u32 count, then each, in ascending identity: identity 16
//     bytes, a u64 of which components it has, each present component's
//     value with its entity fields zeroed, then for each of those entity
//     fields, in order, the identity it names (16 bytes, nought for none)
//   digest: SHA-256 of everything before it
//
// An identity is written high word first, each word little-endian.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/persistent.h"
#include "rawframe/world/world.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_save {

inline constexpr std::uint32_t kSaveFormat = 2;
/// The most components one document keeps, and fields one component has.
inline constexpr std::size_t kMaximumSavedComponents = 64;
inline constexpr std::size_t kMaximumSavedFields = 256;

/// What a field holds; the values are the container's.
enum class FieldKind : std::uint8_t {
    I8 = 1,
    I16 = 2,
    I32 = 3,
    I64 = 4,
    U8 = 5,
    U16 = 6,
    U32 = 7,
    U64 = 8,
    F32 = 9,
    F64 = 10,
    Bool = 11,
    /// An EntityHandle, saved as the persistent identity it names.
    Entity = 12,
};

struct SavedField {
    /// 1 to 255 bytes, unique within its component.
    std::string name;
    std::uint32_t offset = 0;
    FieldKind kind = FieldKind::U8;

    friend bool operator==(const SavedField&, const SavedField&) = default;
};

/// One component a document keeps: its layout's mark and its fields, which
/// a save written under another layout is migrated by. A component without
/// fields is saved and read whole, and cannot be migrated.
struct SavedComponent {
    schema::ComponentTypeId id;
    std::uint64_t mark = 0;
    std::vector<SavedField> fields;
};

struct SaveDeclaration {
    /// The document's name, at most 255 bytes.
    std::string document;
    std::vector<SavedComponent> components;
};

struct SaveLimits {
    std::size_t maximumEntities = std::size_t{1} << 16U;
    std::size_t maximumBytes = std::size_t{64} << 20U;
};

/// A field whose value named a live entity without a persistent identity as it
/// was saved. Both names are the registry's and the declaration's own.
struct UnnamedField {
    std::string_view component;
    std::string_view field;

    friend auto operator<=>(const UnnamedField&, const UnnamedField&) = default;
};

/// Captures `declaration`'s projection of `world`: every entity with a
/// persistent identity and at least one declared component. The World is
/// only read. A value naming an entity that is gone names none; so does one
/// naming a live entity without an identity, a player say, since a save that
/// were refused for it would leave the World unkept for as long as it lasts.
/// Such a field is added to `unnamed`, once. Refused: a declaration that does
/// not fit the registry, two entities holding one identity, and a capture over
/// the limits.
[[nodiscard]] result::Result<std::vector<std::byte>> capture(world::World& world,
                                                             const SaveDeclaration& declaration,
                                                             base::Bits128 space,
                                                             const SaveLimits& limits = {},
                                                             std::vector<UnnamedField>* unnamed = nullptr);

/// Captures `declaration`'s components of the one entity `entity`, saved
/// under the identity `as`, which it need not carry: a player's document,
/// kept under the player's identity. References name the World's persistent
/// entities, as in `capture`, and the entity itself by `as`.
[[nodiscard]] result::Result<std::vector<std::byte>> captureEntity(world::World& world,
                                                                   const SaveDeclaration& declaration,
                                                                   base::Bits128 space,
                                                                   world::EntityHandle entity,
                                                                   world::PersistentEntityId as,
                                                                   const SaveLimits& limits = {},
                                                                   std::vector<UnnamedField>* unnamed = nullptr);

/// A read save: every value checked, in the declaration's layout, waiting
/// to be applied.
struct StagedSave {
    struct Entity {
        world::PersistentEntityId id;
        /// Per declared component, its value if the entity has it.
        std::vector<std::optional<std::vector<std::byte>>> values;
        /// Per declared component, what each of its entity fields names.
        std::vector<std::vector<world::PersistentEntityId>> references;
    };
    std::vector<Entity> entities;
    /// Per declared component, whether the save was written by a declaration
    /// that had it, and so says which entities lack it.
    std::vector<bool> known;
    /// Whether it was written under another declaration and migrated.
    bool migrated = false;
};

/// Reads `bytes` as a save of `declaration` in `space` and stages it,
/// migrated if it was written under an older declaration of the document.
/// Nothing is trusted: the digest first, then the format (`too_new` for a
/// later one), the namespace and document, the declaration it was written
/// under (`mismatch` when it cannot be migrated), every bound, and the
/// order of entities.
[[nodiscard]] result::Result<StagedSave> read(std::span<const std::byte> bytes,
                                              const SaveDeclaration& declaration,
                                              const schema::SchemaRegistry& registry,
                                              base::Bits128 space,
                                              const SaveLimits& limits = {});

struct Applied {
    /// Entities the World held that took the saved values, and entities
    /// made for identities it did not hold.
    std::size_t updated = 0;
    std::size_t created = 0;
    /// References to what neither the save nor the World holds, which became
    /// none (`applyTo` alone).
    std::size_t forgotten = 0;
};

/// Applies `staged` to `world`, whose structure must be unlocked: an entity
/// holding a saved identity takes its saved values, and loses a declared
/// component the save says it lacks, but none that was declared since it was
/// written; an identity the World lacks gets a new entity. Everything is
/// checked before the World is touched: the declaration against the registry,
/// identities held twice, and every reference naming what the save or the
/// World holds. Then it applies as one command buffer.
[[nodiscard]] result::Result<Applied>
apply(const StagedSave& staged, const SaveDeclaration& declaration, world::World& world);

/// Applies a save of one entity, captured by `captureEntity` under `as`, to
/// the live `entity`, which takes its values as `apply` would have an entity
/// holding `as`. A reference to what this World does not hold, gone or left
/// in another World, becomes none and is counted: it keeps nobody from the
/// rest of their save. Refused (`mismatch`) for a save holding another entity
/// or more than one.
[[nodiscard]] result::Result<Applied> applyTo(const StagedSave& staged,
                                              const SaveDeclaration& declaration,
                                              world::World& world,
                                              world::EntityHandle entity,
                                              world::PersistentEntityId as);

} // namespace rawframe::world_save
