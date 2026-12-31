#include "rawframe/cook/light_volume.h"

#include "rawframe/base/elementary.h"
#include "rawframe/content/named_path.h"
#include "rawframe/cook/errors.h"
#include "rawframe/light_volume/document.h"
#include "rawframe/light_volume/packed.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/mesh_import/import.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <numbers>
#include <set>

namespace rawframe::cook {

namespace {

/// All of a volume's meshes together.
constexpr std::size_t kMostFaces = std::size_t{8} << 20U;

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kCookDomain,
                            code(CookError::BadSidecar),
                            "a light volume takes no settings");
    }
    return std::string{};
}

/// A volume's meshes where they stand, what each face is to the light, and
/// the names of their materials.
struct Round {
    std::vector<light_volume::Face> faces;
    std::vector<light_volume::Skin> skins;
    std::set<std::string, std::less<>> materials;
};

constexpr std::string_view kMaterial = "material/";

/// Refuses a clear material that none of the meshes has: a slip in its name
/// would make a wall of every pane.
result::Status named(const light_volume::Document& of, const Round& round) {
    constexpr std::size_t kMostTold = 16;
    for (const light_volume::Clear& clear : of.clear) {
        if (round.materials.contains(clear.material)) {
            continue;
        }
        std::string why = "no mesh of the volume has the clear material `" + clear.material + "`";
        std::size_t told = 0;
        for (const std::string& material : round.materials) {
            if (told == kMostTold) {
                why += " and " + std::to_string(round.materials.size() - kMostTold) + " more";
                break;
            }
            why += (told++ == 0 ? "; they have " : ", ") + material;
        }
        why += round.materials.empty() ? "; they name none" : "";
        return result::fail(result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadReference), why);
    }
    return {};
}

result::Status
stand(const light_volume::Standing& standing, const light_volume::Document& of, Reads& reads, Round& round) {
    const std::filesystem::path kDirectory = std::filesystem::path{standing.mesh}.parent_path();
    // Only this cook knows the mesh's materials by these numbers.
    std::map<std::string, std::uint64_t, std::less<>> numbers;
    const mesh_import::Identify kIdentify = [&](std::string_view key) -> result::Result<std::uint64_t> {
        return numbers.emplace(std::string{key}, numbers.size() + 1).first->second;
    };
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kSource, reads.file(standing.mesh));
    RAWFRAME_TRY_ASSIGN(const mesh_import::Imported kImported,
                        mesh_import::importGltf(
                            kSource,
                            [&](std::string_view path) -> result::Result<std::span<const std::byte>> {
                                if (!content::portablePath(path)) {
                                    return std::unexpected<result::Error>{
                                        result::fail(result::ErrorClass::InvalidArgument,
                                                     kCookDomain,
                                                     code(CookError::BadRead),
                                                     "a buffer by a name not every system has")
                                            .error()
                                            .withContext("path", path)};
                                }
                                return reads.file((kDirectory / path).lexically_normal().generic_string());
                            },
                            kIdentify));
    const mesh::Mesh& kMesh = kImported.mesh;
    if (round.faces.size() + (kMesh.indices.size() / 3) > kMostFaces) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kCookDomain,
                            code(CookError::OverLimit),
                            "a light volume's meshes have too many triangles together");
    }
    const base::SineCosine kTurn = base::sinCos(standing.turn * std::numbers::pi / 180);
    const auto kPlaced = [&](std::uint32_t vertex) {
        const mesh::Vector3& kAt = kMesh.positions[vertex];
        return light_volume::Vector3{
            static_cast<float>((kAt[0] * kTurn.cosine) + (kAt[2] * kTurn.sine) + standing.at[0]),
            static_cast<float>(kAt[1] + standing.at[1]),
            static_cast<float>((kAt[2] * kTurn.cosine) - (kAt[0] * kTurn.sine) + standing.at[2])};
    };
    std::map<std::uint64_t, light_volume::Skin> skins;
    for (const mesh_import::ImportedMaterial& kEach : kImported.materials) {
        const std::string_view kName = std::string_view{kEach.key}.substr(kMaterial.size());
        const auto kClear = std::ranges::find(of.clear, kName, &light_volume::Clear::material);
        skins[numbers.at(kEach.key)] = {.through = kClear != of.clear.end() ? static_cast<float>(kClear->share) : 0.0F,
                                        .sheet = kEach.made.doubleSided};
        round.materials.emplace(kName);
    }
    for (const mesh::Part& kPart : kMesh.parts) {
        const auto kSkin = skins.find(kPart.material);
        light_volume::Skin skin = kSkin != skins.end() ? kSkin->second : light_volume::Skin{};
        skin.sheet = skin.sheet || standing.sheet;
        for (std::uint32_t at = kPart.firstIndex; at < kPart.firstIndex + kPart.indexCount; at += 3) {
            round.faces.push_back(
                {{kPlaced(kMesh.indices[at]), kPlaced(kMesh.indices[at + 1]), kPlaced(kMesh.indices[at + 2])}});
            round.skins.push_back(skin);
        }
    }
    return {};
}

result::Result<Artifact> cookLightVolume(std::span<const std::byte> source, std::string_view, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const light_volume::Document kDocument,
                        light_volume::parseDocument({reinterpret_cast<const char*>(source.data()), source.size()}));
    Round round;
    for (const light_volume::Standing& standing : kDocument.meshes) {
        if (auto stood = stand(standing, kDocument, reads, round); !stood.has_value()) {
            return std::unexpected<result::Error>{std::move(stood).error().withContext("mesh", standing.mesh)};
        }
    }
    RAWFRAME_TRY(named(kDocument, round));
    const light_volume::Volume kVolume = light_volume::volumeOf(light_volume::Tracer{round.faces},
                                                                round.skins,
                                                                {static_cast<float>(kDocument.half[0]),
                                                                 static_cast<float>(kDocument.half[1]),
                                                                 static_cast<float>(kDocument.half[2])},
                                                                static_cast<float>(kDocument.apart));
    return Artifact{.type = content::ResourceTypeId{light_volume::kPackedType},
                    .representation = *content::RepresentationId::parse(light_volume::kPackedRepresentation),
                    .bytes = light_volume::bytesOf(kVolume),
                    .report = {{"places", static_cast<std::int64_t>(kVolume.seen.size())}}};
}

} // namespace

Importer lightVolumeImporter() noexcept {
    return Importer{
        .identity = "rawframe.light_volume", .normalize = &normalize, .cook = &cookLightVolume, .slow = true};
}

} // namespace rawframe::cook
