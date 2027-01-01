#include "rawframe/authoring_session/game.h"

#include "rawframe/authoring/request.h"
#include "rawframe/base/files.h"
#include "rawframe/base/sha256.h"
#include "rawframe/content/named_path.h"
#include "rawframe/content/sidecar.h"
#include "rawframe/document/source_text.h"
#include "rawframe/kest/program.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/layouts.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace rawframe::authoring_session {

namespace {

using document::Value;

/// The importer a scene's sidecar names.
constexpr std::string_view kSceneImporter = "rawframe.scene";

std::optional<authoring::FieldKind> kindOf(rawframe::kest::FieldKind kind) {
    using K = rawframe::kest::FieldKind;
    switch (kind) {
    case K::I8:
    case K::I16:
    case K::I32:
    case K::I64:
        return authoring::FieldKind::Signed;
    case K::U8:
    case K::U16:
    case K::U32:
    case K::U64:
        return authoring::FieldKind::Unsigned;
    case K::F32:
    case K::F64:
        return authoring::FieldKind::Real;
    case K::Bool:
        return authoring::FieldKind::Truth;
    case K::Tag:
        return authoring::FieldKind::Case;
    // A case's data is the game's to set, not a scene's.
    case K::Payload:
    case K::Held:
    case K::Other:
        return std::nullopt;
    }
    return std::nullopt;
}

/// The game's components as authoring knows them. A type the program never
/// lays out is not one a scene can hold, and is left out.

/// Whether the file listed at `path` under the game's directory `root` is
/// the game's own, and no link out of it.
bool own(const std::filesystem::path& root, const std::filesystem::path& path) {
    return rawframe::content::fileWithin(root, path.lexically_relative(root).generic_string()).has_value();
}

std::filesystem::path sidecarOf(const std::filesystem::path& source) {
    return source.string() + std::string{rawframe::content::kSidecarSuffix};
}

} // namespace

std::optional<std::string> readFile(const std::filesystem::path& path) {
    std::optional<std::string> file = base::readWholeFile(path, std::size_t{1} << 30U);
    if (file.has_value()) {
        rawframe::document::endLinesWithLineFeeds(*file);
    }
    return file;
}

std::string digestOf(std::string_view text) {
    const rawframe::base::Sha256Digest kDigest = rawframe::base::sha256(text);
    std::string made = "sha256:";
    for (const std::byte each : kDigest) {
        const auto kByte = std::to_integer<unsigned>(each);
        made += "0123456789abcdef"[kByte >> 4U];
        made += "0123456789abcdef"[kByte & 0xFU];
    }
    return made;
}

result::Result<authoring::ComponentCatalog> catalogOf(const rawframe::world_kest::GameFiles& files) {
    const rawframe::world_kest::GameDescription& game = files.description();
    RAWFRAME_TRY_ASSIGN(const auto kProgram, files.compile(game.program));
    RAWFRAME_TRY(rawframe::world_kest::boundedTypes(game, *kProgram));
    authoring::ComponentCatalog catalog;
    for (const rawframe::world_kest::GameComponent& component : game.components) {
        const auto kLayout = rawframe::world_kest::componentLayout(game, *kProgram, component);
        if (!kLayout.has_value()) {
            continue;
        }
        authoring::ComponentSchema schema{
            .id = component.id,
            .name = component.name,
            .mark = kLayout->mark,
            .fields = {},
            .uiNode = rawframe::world_kest::ofEngineType(component, "rawframe.ui.Node"),
            .splinePath = rawframe::world_kest::ofEngineType(component, "rawframe.spline.Spline"),
            .splinePoint = rawframe::world_kest::ofEngineType(component, "rawframe.spline.Point"),
            .presented = std::ranges::any_of(game.presentation,
                                             [&component](const rawframe::world_kest::GamePresentation& line) {
                                                 return std::ranges::contains(line.components, component.name);
                                             }),
            .type = component.kestType};
        std::vector<std::string> references;
        for (const rawframe::world_kest::GameEntityField& field : game.entityFields) {
            if (field.component == component.name) {
                references.push_back(field.field);
                schema.fields.push_back(
                    authoring::FieldSchema{.name = field.field, .kind = authoring::FieldKind::Reference});
            }
        }
        for (const rawframe::kest::Field& field : kLayout->fields) {
            const bool kPartOfReference = std::ranges::any_of(references, [&field](const std::string& reference) {
                return field.name.starts_with(reference + ".");
            });
            const std::optional<authoring::FieldKind> kKind = kindOf(field.kind);
            if (!kPartOfReference && kKind.has_value()) {
                schema.fields.push_back(authoring::FieldSchema{
                    .name = field.name,
                    .kind = *kKind,
                    .cases = *kKind == authoring::FieldKind::Case ? field.cases : std::vector<std::string>{}});
            }
        }
        // What the engine and the game say of its fields, each to a
        // number field it has: a color is an unsigned whole number, and
        // labels name whole numbers.
        for (rawframe::world_kest::GameFieldHint& hint : rawframe::world_kest::fieldHintsOf(game, component)) {
            const auto kField = std::ranges::find(schema.fields, hint.field, &authoring::FieldSchema::name);
            const bool kNumber = kField != schema.fields.end() && (kField->kind == authoring::FieldKind::Signed ||
                                                                   kField->kind == authoring::FieldKind::Unsigned ||
                                                                   kField->kind == authoring::FieldKind::Real);
            const bool kWhole = kNumber && kField->kind != authoring::FieldKind::Real;
            if (!kNumber || ((hint.color || !hint.asset.empty()) && kField->kind != authoring::FieldKind::Unsigned) ||
                (!hint.labels.empty() && !kWhole)) {
                return std::unexpected{
                    result::fail(result::ErrorClass::InvalidArgument,
                                 authoring::kAuthoringDomain,
                                 code(authoring::AuthoringError::ValidationFailed),
                                 "a field line names a number field of its component: a color or an asset an "
                                 "unsigned one, labels a whole one")
                        .error()
                        .withContext("component", component.name)
                        .withContext("field", hint.field)};
            }
            kField->least = hint.least;
            kField->most = hint.most;
            kField->unit = std::move(hint.unit);
            kField->color = hint.color;
            kField->labels = std::move(hint.labels);
            kField->asset = std::move(hint.asset);
        }
        RAWFRAME_TRY(catalog.add(std::move(schema)));
    }
    return catalog;
}

Value slotValue(const result::Result<authoring::Committed>& outcome) {
    Value made = Value::object();
    if (outcome.has_value()) {
        made.add("deltas", Value::integer(static_cast<std::int64_t>(outcome->deltas)));
    } else {
        made.add("error", authoring::errorRecord(outcome.error()));
    }
    return made;
}

/// The identity a scene's sidecar gives it, if it has one that reads.
std::optional<rawframe::base::Bits128> sidecarIdentity(const std::filesystem::path& source) {
    const auto kText = readFile(source.string() + std::string{rawframe::content::kSidecarSuffix});
    if (!kText.has_value()) {
        return std::nullopt;
    }
    const auto kSidecar = rawframe::content::readSidecar(*kText);
    if (!kSidecar.has_value() || kSidecar->importer != kSceneImporter) {
        return std::nullopt;
    }
    return kSidecar->id.value;
}

/// Every scene under the game description's directory, by the identity its
/// sidecar gives it.
std::vector<std::pair<rawframe::base::Bits128, std::filesystem::path>> scenesBeside(const std::filesystem::path& game) {
    std::vector<std::pair<rawframe::base::Bits128, std::filesystem::path>> made;
    std::error_code error;
    for (auto entry = std::filesystem::recursive_directory_iterator{game.parent_path(), error};
         !error && entry != std::filesystem::recursive_directory_iterator{};
         entry.increment(error)) {
        std::error_code unknown;
        if (entry->is_regular_file(unknown) && entry->path().extension() == ".scene" &&
            own(game.parent_path(), entry->path()) && own(game.parent_path(), sidecarOf(entry->path()))) {
            const auto kIdentity = sidecarIdentity(entry->path());
            if (kIdentity.has_value()) {
                made.emplace_back(*kIdentity, entry->path());
            }
        }
    }
    return made;
}

std::vector<std::filesystem::path> filesBeside(const std::filesystem::path& game, std::string_view extension) {
    std::vector<std::filesystem::path> made;
    std::error_code error;
    for (auto entry = std::filesystem::recursive_directory_iterator{game.parent_path(), error};
         !error && entry != std::filesystem::recursive_directory_iterator{};
         entry.increment(error)) {
        std::error_code unknown;
        if (entry->is_regular_file(unknown) && entry->path().extension() == extension &&
            own(game.parent_path(), entry->path())) {
            made.push_back(entry->path());
        }
    }
    std::ranges::sort(made);
    return made;
}

document::Value assetsOf(const world_kest::GameDescription& game) {
    document::Value made = document::Value::array();
    const auto kAdd = [&made](std::string_view kind, std::uint64_t id, std::string name) {
        std::array<char, 16> digits{};
        for (std::size_t at = 0; at < digits.size(); ++at) {
            digits[at] = "0123456789abcdef"[(id >> (60 - 4 * at)) & 0xFU];
        }
        Value each = document::Value::object();
        each.add("kind", document::Value::string(std::string{kind}));
        each.add("id", document::Value::string(std::string{digits.data(), digits.size()}));
        each.add("name", document::Value::string(std::move(name)));
        made.push(std::move(each));
    };
    for (const auto& each : game.textures) {
        kAdd("texture", each.id, each.path);
    }
    for (const auto& each : game.meshes) {
        kAdd("mesh", each.id, each.path);
    }
    for (const auto& each : game.tilemaps) {
        kAdd("tilemap", each.id, each.path);
    }
    for (const auto& each : game.sequences) {
        kAdd("sequence", each.id, each.path);
    }
    for (const auto& each : game.covers) {
        kAdd("cover", each.id, each.path);
    }
    for (const auto& each : game.stands) {
        kAdd("stand", each.id, each.path);
    }
    for (const auto& each : game.volumes) {
        kAdd("volume", each.id, each.path);
    }
    for (const auto& each : game.analyses) {
        kAdd("analysis", each.id, each.path);
    }
    for (const auto& each : game.materials) {
        kAdd("material", each.id, each.path);
    }
    if (game.audio.has_value()) {
        for (const auto& each : game.audio->sounds) {
            kAdd("sound", each.id, each.path);
        }
    }
    for (const auto& each : game.fonts) {
        kAdd("font", each.id, each.path);
    }
    for (const auto& each : game.prefabs) {
        kAdd("prefab", each.id, each.path);
    }
    for (const auto& each : game.labels) {
        kAdd("label", each.id, each.table + "/" + each.key);
    }
    return made;
}

std::vector<SourceListed> sourcesBeside(const std::filesystem::path& game) {
    std::vector<SourceListed> made;
    const std::filesystem::path kRoot = game.parent_path();
    std::error_code error;
    for (auto entry = std::filesystem::recursive_directory_iterator{kRoot, error};
         !error && entry != std::filesystem::recursive_directory_iterator{};
         entry.increment(error)) {
        std::error_code unknown;
        if (!entry->is_regular_file(unknown) || entry->path().extension() == rawframe::content::kSidecarSuffix) {
            continue;
        }
        // Its settings are written into its sidecar, so neither is a link
        // out of the game.
        if (!own(kRoot, entry->path()) || !own(kRoot, sidecarOf(entry->path()))) {
            continue;
        }
        const auto kText = readFile(sidecarOf(entry->path()));
        if (!kText.has_value()) {
            continue;
        }
        const auto kSidecar = rawframe::content::readSidecar(*kText);
        if (!kSidecar.has_value()) {
            continue;
        }
        std::array<char, rawframe::base::kBits128HexDigits> digits{};
        rawframe::base::formatBits128Hex(kSidecar->id.value, digits);
        std::error_code relative;
        made.push_back(SourceListed{.path = std::filesystem::relative(entry->path(), kRoot, relative).generic_string(),
                                    .importer = kSidecar->importer,
                                    .id = std::string{digits.data(), digits.size()}});
    }
    std::ranges::sort(made, {}, &SourceListed::path);
    return made;
}

} // namespace rawframe::authoring_session
