#include "rawframe/cook/mesh.h"

#include "compression.h"
#include "rawframe/cook/errors.h"
#include "rawframe/document/record.h"
#include "rawframe/material/material.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/mesh_import/import.h"
#include "rawframe/mesh_import/pieces.h"
#include "rawframe/texture/texture.h"
#include "rawframe/texture_import/import.h"
#include "uncompressed.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <string>
#include <vector>

namespace rawframe::cook {

namespace {

using document::Record;
using document::Value;

constexpr std::array<std::string_view, 3> kSettingsFields = {"exact", "levels", "values"};
constexpr std::string_view kWithoutLevels = " levels=0";
constexpr std::string_view kValues = " values=";
constexpr std::size_t kLongestAttribute = 64;

std::unexpected<result::Error> badValues() {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument,
                     kCookDomain,
                     code(CookError::BadSidecar),
                     "$.settings.values is one or two of the glTF's own attributes, each once: "
                     "an underscore, then capitals, digits and underscores")
            .error()};
}

/// The attributes as glTF has the application's own named.
result::Result<std::string> namesOf(const Value& listed) {
    std::string names;
    std::vector<std::string_view> seen;
    for (const Value& kEach : listed.items()) {
        const std::string* const kName = kEach.text();
        if (kName == nullptr || kName->size() < 2 || kName->size() > kLongestAttribute || kName->front() != '_' ||
            std::ranges::contains(seen, *kName) || !std::ranges::all_of(*kName, [](char letter) {
                return letter == '_' || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9');
            })) {
            return badValues();
        }
        names += std::string{seen.empty() ? "" : ","} + *kName;
        seen.emplace_back(*kName);
    }
    if (seen.empty() || seen.size() > mesh::kValueSets) {
        return badValues();
    }
    return names;
}

/// `exact=0|1`: whether the textures its materials sample are kept exact,
/// as a texture's own setting keeps it. Then ` levels=0` for a mesh that is
/// drawn whole however far away it is, and ` values=`, where it has any,
/// and the attributes that become its values a vertex.
result::Result<std::string> normalize(const Value* settings) {
    bool exact = false;
    bool levels = true;
    std::string values;
    if (settings != nullptr) {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(*settings, kSettingsFields, "$.settings"));
        RAWFRAME_TRY_ASSIGN(exact, kRecord.truth("exact", false));
        RAWFRAME_TRY_ASSIGN(levels, kRecord.truth("levels", true));
        RAWFRAME_TRY_ASSIGN(const Value* kListed, kRecord.optional("values", Value::Kind::Array));
        if (kListed != nullptr) {
            RAWFRAME_TRY_ASSIGN(const std::string kNames, namesOf(*kListed));
            values = std::string{kValues} + kNames;
        }
    }
    return std::string{"exact="} + (exact ? "1" : "0") + (levels ? "" : std::string{kWithoutLevels}) + values;
}

/// The mesh, and each material its primitives draw with and each image
/// those sample as a subasset; the game knows a subasset by the first
/// half of the resource its sidecar maps it to.
result::Result<Artifact> cookMesh(std::span<const std::byte> source, std::string_view settings, Reads& reads) {
    const mesh_import::ReadFile kRead = [&reads](std::string_view path) {
        return reads.file(path);
    };
    const mesh_import::Identify kIdentify = [&reads](std::string_view key) -> result::Result<std::uint64_t> {
        RAWFRAME_TRY_ASSIGN(const content::ResourceId kId, reads.subasset(key));
        if (kId.value.high == 0) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kCookDomain,
                             code(CookError::BadSidecar),
                             "a subasset's resource whose first half is nought names nothing in a game")
                    .error()
                    .withContext("subasset", std::string{key})};
        }
        return kId.value.high;
    };
    std::vector<std::string_view> values;
    if (const std::size_t kAt = settings.find(kValues); kAt != std::string_view::npos) {
        for (const auto kName : std::views::split(settings.substr(kAt + kValues.size()), ',')) {
            values.emplace_back(kName.begin(), kName.end());
        }
    }
    RAWFRAME_TRY_ASSIGN(mesh_import::Imported imported, mesh_import::importGltf(source, kRead, kIdentify, {}, values));
    mesh_import::addPieces(imported.mesh, !settings.contains(kWithoutLevels));
    RAWFRAME_TRY_ASSIGN(std::vector<std::byte> bytes, mesh::encode(imported.mesh));
    Artifact made{.type = content::ResourceTypeId{mesh::kMeshType},
                  .representation = *content::RepresentationId::parse(mesh::kMeshRepresentation),
                  .bytes = std::move(bytes)};
    for (const mesh_import::ImportedMaterial& kMaterial : imported.materials) {
        made.subassets.push_back(
            Subasset{.key = kMaterial.key,
                     .type = content::ResourceTypeId{material::kMaterialType},
                     .representation = *content::RepresentationId::parse(material::kMaterialRepresentation),
                     .bytes = material::encode(kMaterial.made)});
    }
    for (const mesh_import::ImportedTexture& kTexture : imported.textures) {
        RAWFRAME_TRY_ASSIGN(const texture_import::Image kImage, texture_import::decodeImage(kTexture.image));
        RAWFRAME_TRY_ASSIGN(const texture::Texture kCooked,
                            texture_import::cookTexture(kImage,
                                                        {.srgb = kTexture.color,
                                                         .exact = settings.contains("exact=1"),
                                                         .levels = true,
                                                         .compression = compressionFor(reads.target())}));
        RAWFRAME_TRY_ASSIGN(std::vector<std::byte> texels, texture::encode(kCooked));
        tellUncompressed(kCooked, kTexture.key, made);
        made.subassets.push_back(
            Subasset{.key = kTexture.key,
                     .type = content::ResourceTypeId{texture::kTextureType},
                     .representation = *content::RepresentationId::parse(texture::kTextureRepresentation),
                     .bytes = std::move(texels)});
    }
    std::ranges::sort(made.subassets, {}, &Subasset::key);
    // Each material a variant, the same at every quality.
    if (!imported.materials.empty()) {
        made.report.emplace_back("variants", static_cast<std::int64_t>(imported.materials.size()));
    }
    return made;
}

} // namespace

constexpr std::array<SettingField, 2> kFields = {
    SettingField{.name = "exact", .kind = SettingField::Kind::Truth, .fallback = "false"},
    SettingField{.name = "levels", .kind = SettingField::Kind::Truth, .fallback = "true"}};

Importer meshImporter() noexcept {
    return Importer{
        .identity = "rawframe.mesh", .fields = kFields, .normalize = &normalize, .cook = &cookMesh, .slow = true};
}

} // namespace rawframe::cook
