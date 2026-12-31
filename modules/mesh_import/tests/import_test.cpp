// glTF import: every container form gives the same mesh, nodes place their
// meshes and a mirror keeps triangles facing out, strips and fans become
// lists, materials and their images become subassets the parts name, a
// skinned mesh keeps its space and names its joints' bones, what is not
// supported is refused by name, and damaged sources are refused without a
// crash; and a mesh's pieces keep to its surface and to each other.

#include "rawframe/animation/skeleton.h"
#include "rawframe/base/sha256.h"
#include "rawframe/mesh/errors.h"
#include "rawframe/mesh/shape.h"
#include "rawframe/mesh_import/import.h"
#include "rawframe/mesh_import/pieces.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::mesh_import;
using mesh::MeshError;

namespace {

bool refusedWith(const auto& outcome, MeshError error) {
    return !outcome.has_value() && outcome.error().domain() == mesh::kMeshDomain &&
           outcome.error().code() == mesh::code(error);
}

std::vector<std::byte> bytesOf(std::string_view text) {
    std::vector<std::byte> out(text.size());
    std::memcpy(out.data(), text.data(), text.size());
    return out;
}

void putU32(std::vector<std::byte>& out, std::uint32_t value) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
    }
}

/// One right triangle facing +Z: positions, normals, texture coordinates,
/// then three 16-bit indices and two bytes of padding.
std::vector<std::byte> triangleBuffer() {
    std::vector<std::byte> out;
    for (const float kValue : {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F}) {
        putU32(out, std::bit_cast<std::uint32_t>(kValue));
    }
    for (std::size_t i = 0; i < 3; ++i) {
        for (const float kValue : {0.0F, 0.0F, 1.0F}) {
            putU32(out, std::bit_cast<std::uint32_t>(kValue));
        }
    }
    for (const float kValue : {0.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F}) {
        putU32(out, std::bit_cast<std::uint32_t>(kValue));
    }
    for (const std::uint8_t kByte : {0, 0, 1, 0, 2, 0, 0, 0}) {
        out.push_back(std::byte{kByte});
    }
    return out;
}

std::string base64(std::span<const std::byte> bytes) {
    constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        std::uint32_t group = std::to_integer<std::uint32_t>(bytes[i]) << 16U;
        if (i + 1 < bytes.size()) {
            group |= std::to_integer<std::uint32_t>(bytes[i + 1]) << 8U;
        }
        if (i + 2 < bytes.size()) {
            group |= std::to_integer<std::uint32_t>(bytes[i + 2]);
        }
        out.push_back(kAlphabet[(group >> 18U) & 63U]);
        out.push_back(kAlphabet[(group >> 12U) & 63U]);
        out.push_back(i + 1 < bytes.size() ? kAlphabet[(group >> 6U) & 63U] : '=');
        out.push_back(i + 2 < bytes.size() ? kAlphabet[group & 63U] : '=');
    }
    return out;
}

struct Shape {
    /// The buffer's `"uri"` member, or none for a `.glb`'s own chunk.
    std::string buffer = R"("uri": "triangle.bin", )";
    std::string node = R"({"mesh": 0})";
    std::string attributes = R"("POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2)";
    std::string primitive = R"("indices": 3)";
    std::string extras;
};

std::string gltf(const Shape& shape) {
    return R"({"asset": {"version": "2.0"}, )" + shape.extras + R"("scene": 0, "scenes": [{"nodes": [0]}], )" +
           R"("nodes": [)" + shape.node + "], " + R"("meshes": [{"primitives": [{"attributes": {)" + shape.attributes +
           "}, " + shape.primitive + "}]}], " + R"("buffers": [{)" + shape.buffer + R"("byteLength": 104}], )" +
           R"("bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 96}, )" +
           R"({"buffer": 0, "byteOffset": 96, "byteLength": 6}], )" + R"("accessors": [)" +
           R"({"bufferView": 0, "byteOffset": 0, "componentType": 5126, "count": 3, "type": "VEC3", )" +
           R"("min": [0, 0, 0], "max": [1, 1, 0]}, )" +
           R"({"bufferView": 0, "byteOffset": 36, "componentType": 5126, "count": 3, "type": "VEC3"}, )" +
           R"({"bufferView": 0, "byteOffset": 72, "componentType": 5126, "count": 3, "type": "VEC2"}, )" +
           R"({"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}]})";
}

std::vector<std::byte> glb(std::string json, std::span<const std::byte> buffer) {
    while (json.size() % 4 != 0) {
        json.push_back(' ');
    }
    std::vector<std::byte> out;
    putU32(out, 0x46546C67U);
    putU32(out, 2);
    putU32(out, static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + buffer.size()));
    putU32(out, static_cast<std::uint32_t>(json.size()));
    putU32(out, 0x4E4F534AU);
    const std::vector<std::byte> kJson = bytesOf(json);
    out.insert(out.end(), kJson.begin(), kJson.end());
    putU32(out, static_cast<std::uint32_t>(buffer.size()));
    putU32(out, 0x004E4942U);
    out.insert(out.end(), buffer.begin(), buffer.end());
    return out;
}

/// Files by path, as a cook's reads give them.
struct Files {
    std::map<std::string, std::vector<std::byte>, std::less<>> files;

    ReadFile reader() {
        return [this](std::string_view path) -> result::Result<std::span<const std::byte>> {
            const auto kFound = files.find(path);
            if (kFound == files.end()) {
                return result::fail(result::ErrorClass::NotFound, mesh::kMeshDomain, result::ErrorCode{99}, "absent");
            }
            return std::span<const std::byte>{kFound->second};
        };
    }
};

/// Identities as a sidecar gives them: one for each key, but none for
/// `material/Unmapped`.
result::Result<std::uint64_t> identify(std::string_view key) {
    if (key == "material/Unmapped") {
        return result::fail(result::ErrorClass::NotFound, mesh::kMeshDomain, result::ErrorCode{98}, "unmapped");
    }
    std::uint64_t made = 0xcbf29ce484222325ULL;
    for (const char kLetter : key) {
        made = (made ^ static_cast<unsigned char>(kLetter)) * 0x100000001b3ULL;
    }
    return made;
}

result::Result<Imported> importWhole(const std::string& text, Files& files) {
    return importGltf(bytesOf(text), files.reader(), &identify);
}

result::Result<mesh::Mesh> importText(const std::string& text, Files& files, const ImportLimits& limits = {}) {
    RAWFRAME_TRY_ASSIGN(Imported imported, importGltf(bytesOf(text), files.reader(), &identify, limits));
    return std::move(imported.mesh);
}

const mesh::Mesh kTriangle = *mesh::cooked({.positions = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}},
                                            .normals = {{0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 1.0F}},
                                            .uvs = {{0.0F, 1.0F}, {1.0F, 1.0F}, {0.0F, 0.0F}},
                                            .indices = {0, 1, 2},
                                            .parts = {{.firstIndex = 0, .indexCount = 3}}});

} // namespace

RAWFRAME_TEST(EveryContainerGivesTheSameMesh) {
    const std::vector<std::byte> kBuffer = triangleBuffer();
    Files files{.files = {{"triangle.bin", kBuffer}}};
    const auto kSibling = importText(gltf({}), files);
    RAWFRAME_EXPECT(kSibling.has_value() && *kSibling == kTriangle);

    Shape embedded;
    embedded.buffer = R"("uri": "data:application/octet-stream;base64,)" + base64(kBuffer) + R"(", )";
    Files none;
    const auto kEmbedded = importText(gltf(embedded), none);
    RAWFRAME_EXPECT(kEmbedded.has_value() && *kEmbedded == kTriangle);

    Shape binary;
    binary.buffer.clear();
    const auto kBinary = importGltf(glb(gltf(binary), kBuffer), none.reader(), &identify);
    RAWFRAME_EXPECT(kBinary.has_value() && kBinary->mesh == kTriangle && kBinary->materials.empty());
}

RAWFRAME_TEST(NodesPlaceMeshesAndMirrorsKeepFaces) {
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    // A child mirrored in X under a parent moved up two meters.
    Shape placed;
    placed.node = R"({"translation": [0, 2, 0], "children": [1]}, {"mesh": 0, "scale": [-1, 1, 1]})";
    const auto kPlaced = importText(gltf(placed), files);
    RAWFRAME_EXPECT(kPlaced.has_value());
    RAWFRAME_EXPECT(kPlaced->positions ==
                    (std::vector<mesh::Vector3>{{0.0F, 2.0F, 0.0F}, {-1.0F, 2.0F, 0.0F}, {0.0F, 3.0F, 0.0F}}));
    // Mirrored, the triangle would face -Z; its order turns so it faces +Z,
    // as its normals, which a mirror in X leaves alone, say.
    RAWFRAME_EXPECT(kPlaced->indices == (std::vector<std::uint32_t>{0, 2, 1}));
    RAWFRAME_EXPECT(kPlaced->shading[0].normal == kTriangle.shading[0].normal);
}

RAWFRAME_TEST(StripsAndFansBecomeLists) {
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    Shape strip;
    strip.primitive = R"("mode": 5)";
    const auto kStrip = importText(gltf(strip), files);
    RAWFRAME_EXPECT(kStrip.has_value() && kStrip->indices == (std::vector<std::uint32_t>{0, 1, 2}));
    Shape fan;
    fan.primitive = R"("mode": 6)";
    const auto kFan = importText(gltf(fan), files);
    RAWFRAME_EXPECT(kFan.has_value() && kFan->indices == (std::vector<std::uint32_t>{1, 2, 0}));
    Shape points;
    points.primitive = R"("mode": 0)";
    RAWFRAME_EXPECT(refusedWith(importText(gltf(points), files), MeshError::BadSource));
}

RAWFRAME_TEST(NodesAndTextTooDeepAreRefused) {
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    // One node below another, the triangle on the last.
    const auto kChain = [](int nodes) {
        Shape shape;
        shape.node.clear();
        for (int each = 1; each < nodes; ++each) {
            shape.node += R"({"children": [)" + std::to_string(each) + "]}, ";
        }
        shape.node += R"({"name": "lowest", "mesh": 0})";
        return gltf(shape);
    };
    RAWFRAME_EXPECT(importText(kChain(1024), files).has_value());
    const auto kDeep = importText(kChain(1025), files);
    RAWFRAME_EXPECT(refusedWith(kDeep, MeshError::BadSource) && kDeep.error().context().size() == 1 &&
                    kDeep.error().context()[0].value == "lowest");
    // Arrays inside the text's one object; what a string holds is none.
    const auto kWith = [](const std::string& extras) {
        Shape shape;
        shape.extras = R"("extras": )" + extras + ", ";
        return gltf(shape);
    };
    const auto kNested = [&kWith](std::size_t arrays) {
        return kWith(std::string(arrays, '[') + R"("\"[[[")" + std::string(arrays, ']'));
    };
    const auto kRefused = [](const auto& outcome) {
        return refusedWith(outcome, MeshError::BadSource) &&
               outcome.error().description().find("JSON") != std::string_view::npos;
    };
    RAWFRAME_EXPECT(importText(kNested(127), files).has_value());
    RAWFRAME_EXPECT(kRefused(importText(kNested(128), files)));
    RAWFRAME_EXPECT(kRefused(importGltf(glb(kNested(128), triangleBuffer()), files.reader(), &identify)));
    // Every kind of value, and what may come after the text.
    RAWFRAME_EXPECT(
        importText(kWith(R"([ -0.5e+3 , 10, 0, true, false, null, {}, {"\u00e9\\" : [ ]}, "\n/"])") + " \n", files)
            .has_value());
    RAWFRAME_EXPECT(importText(gltf({}) + std::string(1, '\0') + "}", files).has_value());
    // What is no JSON.
    for (const std::string_view kExtras : {R"("a": "b": "c")",
                                           R"([1"2", 3])",
                                           R"([1,])",
                                           R"([1 2])",
                                           R"({"a"})",
                                           R"({"a": 1,})",
                                           R"([1})",
                                           R"(["\x"])",
                                           R"(["\1])",
                                           R"([01])",
                                           R"([1.])",
                                           R"([-])",
                                           R"([1e])",
                                           R"([nul])"}) {
        RAWFRAME_EXPECT(kRefused(importText(kWith(std::string{kExtras}), files)));
    }
    for (const std::string_view kAfter : {"}", "{}", ","}) {
        RAWFRAME_EXPECT(kRefused(importText(gltf({}) + std::string{kAfter}, files)));
    }
}

RAWFRAME_TEST(AnAttributeMissingAnywhereIsDroppedEverywhere) {
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    Shape bare;
    bare.attributes = R"("POSITION": 0)";
    const auto kBare = importText(gltf(bare), files);
    // Then its face gives the normal, and every vertex is at the corner.
    RAWFRAME_EXPECT(kBare.has_value() && kBare->shading[1].normal == kTriangle.shading[1].normal &&
                    (kBare->shading[1].uv == mesh::Vector2{}));
    RAWFRAME_EXPECT(kBare.has_value() && kBare->positions == kTriangle.positions);
}

namespace {

/// The triangle drawn with `material`, beside the textures, images, and
/// samplers given, and the extensions used.
std::string drawn(std::string_view material,
                  std::string_view more,
                  std::string_view attributes = R"("POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2)") {
    Shape shape;
    shape.primitive = R"("indices": 3, "material": 0)";
    shape.attributes = std::string{attributes};
    shape.extras = R"("extensionsUsed": ["KHR_texture_transform", "KHR_materials_emissive_strength"], )" +
                   std::string{more} + R"("materials": [)" + std::string{material} + "], ";
    return gltf(shape);
}

constexpr std::string_view kImages =
    R"("samplers": [{"magFilter": 9728, "wrapS": 33071, "wrapT": 33071}], )"
    R"("images": [{"name": "Wood", "uri": "wood.png"}, {"name": "Orm", "uri": "data:image/png;base64,b3Jt"}, )"
    R"({"uri": "bumps.png"}], )"
    R"("textures": [{"source": 0}, {"source": 1}, {"source": 2, "sampler": 0}], )";

} // namespace

RAWFRAME_TEST(ImagesThatNameTheSameBytesAreBounded) {
    // Images that are all one buffer view of 17 MiB: four of them, then five.
    Files files{
        .files = {{"triangle.bin", triangleBuffer()}, {"large.bin", std::vector<std::byte>(std::size_t{17} << 20U)}}};
    const auto kDrawing = [&files](std::string_view second) {
        Shape shape;
        shape.primitive = R"("indices": 3, "material": 0}, {"attributes": {)" + shape.attributes +
                          R"(}, "indices": 3, "material": 1)";
        std::string images;
        std::string textures;
        for (int each = 0; each < 5; ++each) {
            const std::string kBefore = each == 0 ? "" : ", ";
            images +=
                kBefore + R"({"name": "I)" + std::to_string(each) + R"(", "bufferView": 2, "mimeType": "image/png"})";
            textures += kBefore + R"({"source": )" + std::to_string(each) + "}";
        }
        shape.extras = R"("images": [)" + images + R"(], "textures": [)" + textures +
                       R"(], "materials": [{"name": "A", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, )"
                       R"("metallicRoughnessTexture": {"index": 1}}, "normalTexture": {"index": 2}, )"
                       R"("emissiveFactor": [1, 1, 1], "emissiveTexture": {"index": 3}}, )" +
                       std::string{second} + "], ";
        std::string text = gltf(shape);
        for (const auto& [kFrom, kTo] :
             {std::pair{R"("byteLength": 104}])",
                        R"("byteLength": 104}, {"uri": "large.bin", "byteLength": 17825792}])"},
              std::pair{R"("byteLength": 6}])", R"("byteLength": 6}, {"buffer": 1, "byteLength": 17825792}])"}}) {
            text.replace(text.find(kFrom), std::string_view{kFrom}.size(), kTo);
        }
        return importWhole(text, files);
    };
    const auto kFour = kDrawing(R"({"name": "B"})");
    RAWFRAME_EXPECT(kFour.has_value() && kFour->textures.size() == 4);
    RAWFRAME_EXPECT(
        refusedWith(kDrawing(R"({"name": "B", "pbrMetallicRoughness": {"baseColorTexture": {"index": 4}}})"),
                    MeshError::OverLimit));
}

RAWFRAME_TEST(MaterialsAndTheirImagesAreSubassetsThePartsName) {
    Files files{
        .files = {{"triangle.bin", triangleBuffer()}, {"wood.png", bytesOf("wood")}, {"bumps.png", bytesOf("bumps")}}};
    const auto kWhole = importWhole(
        drawn(R"({"name": "Painted", "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.25, 1, 0.5], )"
              R"("baseColorTexture": {"index": 0, "extensions": {"KHR_texture_transform": )"
              R"({"offset": [0.5, 0], "scale": [2, 2]}}}, "metallicFactor": 0.25, "roughnessFactor": 0.75, )"
              R"("metallicRoughnessTexture": {"index": 1}}, "occlusionTexture": {"index": 1}, )"
              R"("normalTexture": {"index": 2, "scale": 0.5}, "emissiveFactor": [0, 0.5, 0.25], )"
              R"("extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 2}}, )"
              R"("alphaMode": "MASK", "alphaCutoff": 0.25, "doubleSided": true})",
              kImages),
        files);
    RAWFRAME_EXPECT(kWhole.has_value());
    if (!kWhole.has_value() || kWhole->materials.size() != 1 || kWhole->textures.size() != 3) {
        RAWFRAME_EXPECT(false);
        return;
    }
    RAWFRAME_EXPECT(kWhole->mesh.parts[0].material == *identify("material/Painted"));
    const material::Material& kMade = kWhole->materials[0].made;
    RAWFRAME_EXPECT(kWhole->materials[0].key == "material/Painted");
    RAWFRAME_EXPECT(kMade.blend == material::Blend::Masked && kMade.alphaCutoff == 0.25F && kMade.doubleSided);
    RAWFRAME_EXPECT(kMade.surface.baseColor == (std::array<float, 3>{0.5F, 0.25F, 1}) &&
                    kMade.surface.geometryOpacity == 0.5F);
    RAWFRAME_EXPECT(kMade.textures.base.id == *identify("texture/Wood") && kMade.textures.baseColor &&
                    kMade.textures.opacity);
    RAWFRAME_EXPECT(kMade.textures.base.scale == (std::array<float, 2>{2, 2}) &&
                    kMade.textures.base.offset == (std::array<float, 2>{0.5F, 0}));
    // The packed texture: metalness blue, roughness green, occlusion red.
    RAWFRAME_EXPECT(
        kMade.textures.packed.id == *identify("texture/Orm") && kMade.textures.metalness == material::Channel::Blue &&
        kMade.textures.roughness == material::Channel::Green && kMade.textures.occlusion == material::Channel::Red);
    RAWFRAME_EXPECT(kMade.surface.baseMetalness == 0.25F && kMade.surface.specularRoughness == 0.75F);
    // An image with no name is keyed by its URI; its sampler is nearest and
    // clamped.
    RAWFRAME_EXPECT(kMade.textures.normal.id == *identify("texture/bumps.png") && kMade.textures.normalScale == 0.5F &&
                    kMade.textures.normal.filter == material::Filter::Nearest &&
                    kMade.textures.normal.address == material::Address::Clamp);
    // Emission: its color at its peak, and a thousand nits for each of
    // glTF's ones.
    RAWFRAME_EXPECT(kMade.surface.emissionColor == (std::array<float, 3>{0, 1, 0.5F}) &&
                    kMade.surface.emissionLuminance == 1000.0F);
    // Images as the glTF holds them, colors or data, in key order.
    RAWFRAME_EXPECT(kWhole->textures[0].key == "texture/Orm" && kWhole->textures[0].image == bytesOf("orm") &&
                    !kWhole->textures[0].color);
    RAWFRAME_EXPECT(kWhole->textures[1].key == "texture/Wood" && kWhole->textures[1].image == bytesOf("wood") &&
                    kWhole->textures[1].color);
    RAWFRAME_EXPECT(kWhole->textures[2].key == "texture/bumps.png" && !kWhole->textures[2].color);

    // An opaque material ignores its alpha; unlit is kept.
    const auto kPlain =
        importWhole(drawn(R"({"name": "Chalk", "pbrMetallicRoughness": {"baseColorFactor": [1, 1, 1, 0.5]}, )"
                          R"("extensions": {"KHR_materials_unlit": {}}})",
                          ""),
                    files);
    RAWFRAME_EXPECT(kPlain.has_value() && kPlain->materials[0].made.surface.geometryOpacity == 1 &&
                    kPlain->materials[0].made.shading == material::Shading::Unlit && kPlain->textures.empty());
}

RAWFRAME_TEST(WhatAMaterialCannotBeIsRefused) {
    Files files{
        .files = {{"triangle.bin", triangleBuffer()}, {"wood.png", bytesOf("wood")}, {"bumps.png", bytesOf("bumps")}}};
    for (const std::string_view kMaterial :
         {// No name: no stable key.
          R"({"pbrMetallicRoughness": {}})",
          // Coordinates other than the first.
          R"({"name": "A", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0, "texCoord": 1}}})",
          // Turned.
          R"({"name": "A", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0, "extensions": )"
          R"({"KHR_texture_transform": {"rotation": 1}}}}})",
          // Occlusion apart from the metallic-roughness texture.
          R"({"name": "A", "pbrMetallicRoughness": {"metallicRoughnessTexture": {"index": 1}}, )"
          R"("occlusionTexture": {"index": 0}})",
          // Occlusion at another strength.
          R"({"name": "A", "occlusionTexture": {"index": 1, "strength": 0.5}})",
          // One image as colors and as data.
          R"({"name": "A", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, )"
          R"("metallicRoughnessTexture": {"index": 0}}})",
          // A factor out of range.
          R"({"name": "A", "pbrMetallicRoughness": {"roughnessFactor": 2}})"}) {
        RAWFRAME_EXPECT(refusedWith(importWhole(drawn(kMaterial, kImages), files), MeshError::UnsupportedMaterial));
    }
    // Textures on a mesh without coordinates.
    RAWFRAME_EXPECT(refusedWith(importWhole(drawn(R"({"name": "A", "pbrMetallicRoughness": )"
                                                  R"({"baseColorTexture": {"index": 0}}})",
                                                  kImages,
                                                  R"("POSITION": 0, "NORMAL": 1)"),
                                            files),
                                MeshError::UnsupportedMaterial));
    // A material the sidecar does not map: the identity's own refusal.
    const auto kUnmapped = importWhole(drawn(R"({"name": "Unmapped"})", ""), files);
    RAWFRAME_EXPECT(!kUnmapped.has_value() && kUnmapped.error().code() == result::ErrorCode{98});
}

RAWFRAME_TEST(ExtensionsAreRefusedByName) {
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    Shape compressed;
    compressed.extras = R"("extensionsUsed": ["KHR_draco_mesh_compression"], )"
                        R"("extensionsRequired": ["KHR_draco_mesh_compression"], )";
    const auto kCompressed = importText(gltf(compressed), files);
    RAWFRAME_EXPECT(refusedWith(kCompressed, MeshError::UnsupportedExtension));
    RAWFRAME_EXPECT(!kCompressed.has_value() &&
                    kCompressed.error().description().find("KHR_draco_mesh_compression") != std::string_view::npos);
    Shape quantized;
    quantized.extras = R"("extensionsUsed": ["KHR_mesh_quantization", "KHR_materials_unlit"], )"
                       R"("extensionsRequired": ["KHR_mesh_quantization"], )";
    RAWFRAME_EXPECT(importText(gltf(quantized), files).has_value());
}

RAWFRAME_TEST(WhatCannotBeReadIsRefused) {
    Files absent;
    RAWFRAME_EXPECT(refusedWith(importText(gltf({}), absent), MeshError::BadSource));
    std::vector<std::byte> shortBuffer = triangleBuffer();
    shortBuffer.resize(90);
    Files cut{.files = {{"triangle.bin", shortBuffer}}};
    RAWFRAME_EXPECT(refusedWith(importText(gltf({}), cut), MeshError::BadSource));
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    Shape wrongShape;
    wrongShape.attributes = R"("POSITION": 3)";
    RAWFRAME_EXPECT(refusedWith(importText(gltf(wrongShape), files), MeshError::BadSource));
    RAWFRAME_EXPECT(refusedWith(importText(R"({"asset": {"version": "1.0"}})", files), MeshError::BadSource));
    RAWFRAME_EXPECT(refusedWith(importText(R"({"asset": {"version": "2.0"}})", files), MeshError::BadSource));
    RAWFRAME_EXPECT(refusedWith(importText(gltf({}), files, {.mesh = {.maximumVertices = 2}}), MeshError::OverLimit));
    RAWFRAME_EXPECT(refusedWith(importText(gltf({}), files, {.maximumBytes = 64}), MeshError::OverLimit));
    // A sampler value glTF does not define: none is read as one it does,
    // and one past what the parser's enumeration holds is no exception.
    Files images{.files = {{"triangle.bin", triangleBuffer()}, {"bumps.png", bytesOf("bumps")}}};
    for (const std::string_view kSampler : {R"("wrapS": 1, "wrapT": 1)",
                                            R"("wrapS": 233071, "wrapT": 233071)",
                                            R"("magFilter": 5)",
                                            R"("minFilter": 99999)"}) {
        const std::string kImage =
            R"("samplers": [{)" + std::string{kSampler} +
            R"(}], "images": [{"uri": "bumps.png"}], "textures": [{"source": 0, "sampler": 0}], )";
        RAWFRAME_EXPECT(refusedWith(
            importWhole(drawn(R"({"name": "A", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}})", kImage),
                        images),
            MeshError::BadSource));
    }
    // Indices with no buffer view are zeros, as many as they say: a count
    // past the limit is refused before anything that size is made.
    std::string unbacked = gltf({});
    constexpr std::string_view kIndices = R"({"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"})";
    unbacked.replace(unbacked.find(kIndices),
                     kIndices.size(),
                     R"({"componentType": 5123, "count": 9223372036854775807, "type": "SCALAR"})");
    RAWFRAME_EXPECT(refusedWith(importText(unbacked, files), MeshError::OverLimit));
}

RAWFRAME_TEST(MisalignedAccessorsAreRefusedBeforeTheyAreRead) {
    // glTF puts every accessor's data at a multiple of its component's size;
    // one that is not would be read through a misaligned pointer.
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    const auto kMisaligned = [&files](const std::string& text) {
        const auto kImported = importText(text, files);
        return refusedWith(kImported, MeshError::BadSource) &&
               kImported.error().description().find("aligned") != std::string_view::npos;
    };
    const auto kChanged = [](std::string text, std::string_view from, std::string_view to) {
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    const std::string kWhole = gltf({});
    // Indices of 16 bits at an odd offset; floats at a stride of six bytes.
    RAWFRAME_EXPECT(kMisaligned(kChanged(kWhole,
                                         R"({"buffer": 0, "byteOffset": 96, "byteLength": 6})",
                                         R"({"buffer": 0, "byteOffset": 97, "byteLength": 6})")));
    RAWFRAME_EXPECT(kMisaligned(kChanged(kWhole,
                                         R"({"buffer": 0, "byteOffset": 0, "byteLength": 96})",
                                         R"({"buffer": 0, "byteOffset": 0, "byteLength": 96, "byteStride": 6})")));
    // A sparse accessor's indices at an odd offset, and its values off a
    // float's four bytes.
    constexpr std::string_view kPositions = R"("min": [0, 0, 0], "max": [1, 1, 0]})";
    RAWFRAME_EXPECT(kMisaligned(kChanged(kWhole,
                                         kPositions,
                                         R"("min": [0, 0, 0], "max": [1, 1, 0], "sparse": {"count": 1, )"
                                         R"("indices": {"bufferView": 1, "byteOffset": 1, "componentType": 5123}, )"
                                         R"("values": {"bufferView": 0}}})")));
    RAWFRAME_EXPECT(kMisaligned(kChanged(kWhole,
                                         kPositions,
                                         R"("min": [0, 0, 0], "max": [1, 1, 0], "sparse": {"count": 1, )"
                                         R"("indices": {"bufferView": 1, "componentType": 5123}, )"
                                         R"("values": {"bufferView": 0, "byteOffset": 2}}})")));
    // The same sparse accessor aligned imports.
    RAWFRAME_EXPECT(importText(kChanged(kWhole,
                                        kPositions,
                                        R"("min": [0, 0, 0], "max": [1, 1, 0], "sparse": {"count": 1, )"
                                        R"("indices": {"bufferView": 1, "componentType": 5123}, )"
                                        R"("values": {"bufferView": 0, "byteOffset": 12}}})"),
                               files)
                        .has_value());
}

RAWFRAME_TEST(SparseAccessorsAreReadAsGltfPacksThemAndNeverPastTheirBuffers) {
    Files files{.files = {{"triangle.bin", triangleBuffer()}}};
    const auto kChanged = [](std::string_view from, std::string_view to) {
        std::string text = gltf({});
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    // Positions 36 bytes apart, two of them replaced by two that lie side by
    // side.
    const auto kReplaced =
        importText(kChanged(R"({"buffer": 0, "byteOffset": 96, "byteLength": 6}], "accessors": [{"bufferView": 0, )"
                            R"("byteOffset": 0, "componentType": 5126, "count": 3, "type": "VEC3", )"
                            R"("min": [0, 0, 0], "max": [1, 1, 0]})",
                            R"({"buffer": 0, "byteOffset": 96, "byteLength": 6}, )"
                            R"({"buffer": 0, "byteOffset": 0, "byteLength": 96, "byteStride": 36}], "accessors": [)"
                            R"({"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3", )"
                            R"("min": [0, 0, 0], "max": [1, 1, 1], "sparse": {"count": 2, )"
                            R"("indices": {"bufferView": 1, "componentType": 5123}, )"
                            R"("values": {"bufferView": 0, "byteOffset": 12}}})"),
                   files);
    const std::vector<std::array<float, 3>> kPlaces = {{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 1.0F}};
    RAWFRAME_EXPECT(kReplaced.has_value() && std::ranges::equal(kReplaced->positions, kPlaces));
    // So many of them that the bytes they take, counted in 64 bits, come to
    // nought again.
    const auto kWrapping =
        importText(kChanged(R"("min": [0, 0, 0], "max": [1, 1, 0]})",
                            R"("min": [0, 0, 0], "max": [1, 1, 0], "sparse": {"count": 9223372036854775807, )"
                            R"("indices": {"bufferView": 1, "byteOffset": 2, "componentType": 5123}, )"
                            R"("values": {"bufferView": 0, "byteOffset": 12}}})"),
                   files);
    RAWFRAME_EXPECT(refusedWith(kWrapping, MeshError::BadSource) &&
                    kWrapping.error().description().find("holds") != std::string_view::npos);
    // Indices in a buffer that has a length and no data.
    std::string absent = kChanged(R"("min": [0, 0, 0], "max": [1, 1, 0]})",
                                  R"("min": [0, 0, 0], "max": [1, 1, 0], "sparse": {"count": 1, )"
                                  R"("indices": {"bufferView": 2, "componentType": 5123}, )"
                                  R"("values": {"bufferView": 0, "byteOffset": 12}}})");
    constexpr std::string_view kBuffers = R"("byteLength": 104}], "bufferViews": [)";
    constexpr std::string_view kViews = R"("byteOffset": 96, "byteLength": 6}])";
    absent.replace(absent.find(kViews),
                   kViews.size(),
                   R"("byteOffset": 96, "byteLength": 6}, {"buffer": 1, "byteOffset": 0, "byteLength": 2}])");
    absent.replace(
        absent.find(kBuffers), kBuffers.size(), R"("byteLength": 104}, {"byteLength": 2}], "bufferViews": [)");
    RAWFRAME_EXPECT(refusedWith(importText(absent, files), MeshError::BadSource));
    // A million indices, each as it has to be, that a thousand accessors name:
    // as many as an import goes through, and the triangle's three are too many.
    std::vector<std::byte>& rising = files.files["rising.bin"];
    for (std::uint32_t each = 0; each < 1U << 20U; ++each) {
        putU32(rising, each);
    }
    std::string often = kChanged(kBuffers,
                                 R"("byteLength": 104}, {"uri": "rising.bin", "byteLength": 4194304}], )"
                                 R"("bufferViews": [)");
    often.replace(often.find(kViews),
                  kViews.size(),
                  R"("byteOffset": 96, "byteLength": 6}, {"buffer": 1, "byteOffset": 0, "byteLength": 4194304}])");
    often.resize(often.size() - 2);
    for (int each = 0; each < 1024; ++each) {
        often += R"(, {"componentType": 5121, "count": 1048576, "type": "SCALAR", "sparse": {"count": 1048576, )"
                 R"("indices": {"bufferView": 2, "componentType": 5125}, "values": {"bufferView": 2}}})";
    }
    often += "]}";
    RAWFRAME_EXPECT(refusedWith(importText(often, files), MeshError::BadSource));
}

RAWFRAME_TEST(DamagedSourcesAreRefusedWithoutACrash) {
    const std::vector<std::byte> kBuffer = triangleBuffer();
    Shape binary;
    binary.buffer.clear();
    const std::vector<std::byte> kWhole = glb(gltf(binary), kBuffer);
    Files none;
    for (std::size_t length = 0; length < kWhole.size(); ++length) {
        RAWFRAME_EXPECT(!importGltf(std::span{kWhole}.first(length), none.reader(), &identify).has_value());
    }
    // Every byte flipped whole: refused, or a mesh the format accepts.
    for (std::size_t at = 0; at < kWhole.size(); ++at) {
        std::vector<std::byte> damaged = kWhole;
        damaged[at] ^= std::byte{0xFF};
        const auto kImported = importGltf(damaged, none.reader(), &identify);
        RAWFRAME_EXPECT(!kImported.has_value() || mesh::validate(kImported->mesh).has_value());
    }
}

namespace {

/// A leg: a mesh node placed five meters along x, skinned to a hip
/// and a knee under an armature, the skin listing the knee first. The
/// buffer: three positions, three vertices' joints as bytes, their weights
/// (the first split two to two, the third naming a joint past the skin with
/// no weight), two inverse binds (the knee's raised a meter), and three
/// indices.
struct Leg {
    std::array<std::uint8_t, 12> joints = {0, 1, 0, 0, 1, 0, 0, 0, 0, 9, 0, 0};
    std::array<float, 12> weights = {2.0F, 2.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F};
    std::string attributes = R"("POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2)";
    std::string extraNode;
};

std::string leg(const Leg& shape) {
    std::vector<std::byte> buffer;
    for (const float kValue : {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F}) {
        putU32(buffer, std::bit_cast<std::uint32_t>(kValue));
    }
    for (const std::uint8_t kJoint : shape.joints) {
        buffer.push_back(std::byte{kJoint});
    }
    for (const float kValue : shape.weights) {
        putU32(buffer, std::bit_cast<std::uint32_t>(kValue));
    }
    for (std::size_t joint = 0; joint < 2; ++joint) {
        for (std::size_t at = 0; at < 16; ++at) {
            const float kValue = at % 5 == 0 ? 1.0F : (joint == 0 && at == 13 ? 1.0F : 0.0F);
            putU32(buffer, std::bit_cast<std::uint32_t>(kValue));
        }
    }
    for (const std::uint8_t kByte : {0, 0, 1, 0, 2, 0, 0, 0}) {
        buffer.push_back(std::byte{kByte});
    }
    return R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [)"
           R"({"name": "Armature", "children": [1, 3)" +
           std::string{shape.extraNode.empty() ? "" : ", 4"} +
           R"(]}, {"name": "hip", "children": [2]}, {"name": "knee", "translation": [0, -1, 0]}, )"
           R"({"mesh": 0, "skin": 0, "translation": [5, 0, 0]})" +
           shape.extraNode + R"(], "skins": [{"joints": [2, 1], "inverseBindMatrices": 3}], )" +
           R"("meshes": [{"primitives": [{"attributes": {)" + shape.attributes + R"(}, "indices": 4}]}], )" +
           R"("buffers": [{"byteLength": 232, "uri": "data:application/octet-stream;base64,)" + base64(buffer) +
           R"("}], "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}, )"
           R"({"buffer": 0, "byteOffset": 36, "byteLength": 12}, {"buffer": 0, "byteOffset": 48, "byteLength": 48}, )"
           R"({"buffer": 0, "byteOffset": 96, "byteLength": 128}, {"buffer": 0, "byteOffset": 224, "byteLength": 6}], )"
           R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", )"
           R"("min": [0, 0, 0], "max": [1, 1, 0]}, {"bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4"}, )"
           R"({"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"}, )"
           R"({"bufferView": 3, "componentType": 5126, "count": 2, "type": "MAT4"}, )"
           R"({"bufferView": 4, "componentType": 5123, "count": 3, "type": "SCALAR"}]})";
}

result::Result<Imported> importedLeg(const Leg& shape, std::span<const std::string_view> values = {}) {
    const std::string kText = leg(shape);
    const std::vector<std::byte> kBytes = bytesOf(kText);
    const ReadFile kNothing = [](std::string_view) -> result::Result<std::span<const std::byte>> {
        return result::fail(result::ErrorClass::NotFound, mesh::kMeshDomain, {}, "no file");
    };
    const Identify kIdentity = [](std::string_view) {
        return std::uint64_t{1};
    };
    return importGltf(kBytes, kNothing, kIdentity, {}, values);
}

} // namespace

RAWFRAME_TEST(ASkinnedMeshKeepsItsSpaceAndNamesItsJointsBones) {
    const auto kImported = importedLeg({});
    RAWFRAME_EXPECT(kImported.has_value());
    if (!kImported.has_value()) {
        return;
    }
    const mesh::Mesh& kMesh = kImported->mesh;
    // The mesh's node places nothing; its joints will.
    RAWFRAME_EXPECT(kMesh.positions[1] == (mesh::Vector3{1.0F, 0.0F, 0.0F}));
    // In the skin's order, each joint names the bone the skeleton has for it.
    const std::array<std::string_view, 2> kKnee = {"hip", "knee"};
    const std::array<std::string_view, 1> kHip = {"hip"};
    RAWFRAME_EXPECT(kMesh.joints.size() == 2 && kMesh.joints[0].bone == animation::targetIdOf(kKnee) &&
                    kMesh.joints[1].bone == animation::targetIdOf(kHip));
    RAWFRAME_EXPECT(kMesh.joints[0].inverseBind[13] == 1.0F && kMesh.joints[1].inverseBind[13] == 0.0F);
    // Weights made to sum to one; a joint with none named as the first.
    RAWFRAME_EXPECT((kMesh.influences[0] == mesh::Influence{.joints = {0, 1, 0, 0}, .weights = {32768, 32767, 0, 0}}));
    RAWFRAME_EXPECT((kMesh.influences[2].joints == std::array<std::uint16_t, 4>{}));
}

RAWFRAME_TEST(ColorsAndNamedAttributesComeAlong) {
    // Two primitives, the first alone colored; the weights stand in for the
    // numbers of both.
    Leg colored;
    colored.attributes = R"("POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2, "COLOR_0": 2, "_LIGHT": 2}, "indices": 4}, )"
                         R"({"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2, "_LIGHT": 2)";
    constexpr std::array<std::string_view, 1> kLight = {"_LIGHT"};
    const auto kImported = importedLeg(colored, kLight);
    RAWFRAME_EXPECT(kImported.has_value());
    if (kImported.has_value()) {
        const mesh::Mesh& kMesh = kImported->mesh;
        RAWFRAME_EXPECT((kMesh.colors == std::vector<std::uint32_t>{0x0000FFFF, 0xFF, 0xFF, ~0U, ~0U, ~0U}));
        RAWFRAME_EXPECT(kMesh.values[0].size() == 6 && (kMesh.values[0][3] == mesh::Values{0x4000, 0x4000, 0, 0}) &&
                        kMesh.values[1].empty());
    }
    // One asked for that a primitive lacks.
    constexpr std::array<std::string_view, 2> kBoth = {"_LIGHT", "_WIND"};
    RAWFRAME_EXPECT(refusedWith(importedLeg(colored, kBoth), MeshError::BadSource));
}

RAWFRAME_TEST(SkinsAMeshCannotFollowAreRefused) {
    Leg mixed;
    mixed.extraNode = R"(, {"mesh": 0})";
    Leg past;
    past.joints[4] = 2;
    Leg unweighted;
    unweighted.weights[4] = 0.0F;
    Leg noWeights;
    noWeights.attributes = R"("POSITION": 0, "JOINTS_0": 1)";
    Leg negative;
    negative.weights[1] = -1.0F;
    for (const Leg& kLeg : {mixed, past, unweighted, noWeights, negative}) {
        RAWFRAME_EXPECT(refusedWith(importedLeg(kLeg), MeshError::BadSource));
    }
}

namespace {

/// How many cells a side of the hill has, and how many meters that is.
constexpr std::uint32_t kCells = 64;
constexpr float kHillSide = 8;
/// How long the wing of the bird over it is, and how high it flies.
constexpr float kWing = 0.5F;
constexpr float kBirdHigh = 6;

/// A hill of two materials that meet at its middle, each triangle with
/// vertices of its own, as a faceted model has them.
mesh::Shape hill(std::uint32_t cells = kCells) {
    mesh::Shape made;
    const auto kCorner = [&made, cells](std::uint32_t column, std::uint32_t row) {
        const float kX = kHillSide * static_cast<float>(column) / static_cast<float>(cells);
        const float kZ = kHillSide * static_cast<float>(row) / static_cast<float>(cells);
        const float kAcross = kX * (kHillSide - kX) / 16;
        const float kAlong = kZ * (kHillSide - kZ) / 16;
        made.indices.push_back(static_cast<std::uint32_t>(made.positions.size()));
        made.positions.push_back({kX, 2 * kAcross * kAcross * kAlong, kZ});
        made.uvs.push_back({kX / 2, kZ / 2});
    };
    for (std::uint32_t half = 0; half < 2; ++half) {
        for (std::uint32_t column = half * cells / 2; column < (half + 1) * cells / 2; ++column) {
            for (std::uint32_t row = 0; row < cells; ++row) {
                for (const auto& [right, down] :
                     {std::pair{0U, 0U}, {0U, 1U}, {1U, 0U}, {1U, 0U}, {0U, 1U}, {1U, 1U}}) {
                    kCorner(column + right, row + down);
                }
            }
        }
        const auto kHalf = static_cast<std::uint32_t>(cells * cells * 3);
        made.parts.push_back({.firstIndex = half * kHalf, .indexCount = kHalf, .material = half + 1});
    }
    // And a bird over it, thin and by itself.
    for (std::uint32_t side = 0; side < 8; ++side) {
        const float kX = (side & 1U) != 0 ? kWing : -kWing;
        const float kY = (side & 2U) != 0 ? 0.02F : -0.02F;
        const float kZ = (side & 4U) != 0 ? 0.1F : -0.1F;
        const bool kTurned = kX * kY * kZ < 0;
        for (const mesh::Vector3& kPlace : {mesh::Vector3{kX, 0, 0},
                                            kTurned ? mesh::Vector3{0, 0, kZ} : mesh::Vector3{0, kY, 0},
                                            kTurned ? mesh::Vector3{0, kY, 0} : mesh::Vector3{0, 0, kZ}}) {
            made.indices.push_back(static_cast<std::uint32_t>(made.positions.size()));
            made.positions.push_back({kPlace[0] + 1, kPlace[1] + kBirdHigh, kPlace[2] + 1});
            made.uvs.push_back({kPlace[0], kPlace[2]});
            ++made.parts.back().indexCount;
        }
    }
    return made;
}

/// The triangles each part of `mesh` is drawn with, by the coarsest of its
/// pieces that are no further off than `enough` of each.
std::vector<std::vector<std::uint32_t>> drawn(const mesh::Mesh& mesh, const auto& enough) {
    std::vector<std::uint32_t> all = mesh.indices;
    all.insert(all.end(), mesh.coarser.begin(), mesh.coarser.end());
    std::vector<std::vector<std::uint32_t>> made;
    std::size_t at = 0;
    for (const mesh::Part& kPart : mesh.parts) {
        std::vector<std::uint32_t>& part = made.emplace_back();
        for (const std::size_t kEnd = at + kPart.pieces; at < kEnd;) {
            const mesh::Piece& kPiece = mesh.pieces[at];
            if (kPiece.error > enough(kPiece)) {
                ++at;
                continue;
            }
            const auto kTaken = std::span{all}.subspan(kPiece.firstIndex, kPiece.indexCount);
            part.insert(part.end(), kTaken.begin(), kTaken.end());
            at += kPiece.beneath + 1;
        }
    }
    return made;
}

/// How many edges of the hill have a triangle on one side alone, further than
/// `rim` from where the hill ends.
std::size_t openEdges(const mesh::Mesh& mesh, std::span<const std::uint32_t> indices, float rim) {
    std::map<std::pair<mesh::Vector3, mesh::Vector3>, int> sides;
    for (std::size_t at = 0; at < indices.size(); ++at) {
        const mesh::Vector3& kFrom = mesh.positions[indices[at]];
        const mesh::Vector3& kTo = mesh.positions[indices[at % 3 == 2 ? at - 2 : at + 1]];
        if (kFrom != kTo && kFrom[1] < kBirdHigh / 2) {
            sides[std::minmax(kFrom, kTo)] += kFrom < kTo ? 1 : -1;
        }
    }
    const auto kAtRim = [rim](const mesh::Vector3& place) {
        return std::min(std::min(place[0], place[2]), kHillSide - std::max(place[0], place[2])) <= rim;
    };
    return static_cast<std::size_t>(std::ranges::count_if(sides, [&](const auto& edge) {
        return edge.second != 0 && !(kAtRim(edge.first.first) && kAtRim(edge.first.second));
    }));
}

/// How high the triangles of `indices` are over a place, if one is there.
std::optional<float> heightAt(const mesh::Mesh& mesh, std::span<const std::uint32_t> indices, float x, float z) {
    for (std::size_t at = 0; at < indices.size(); at += 3) {
        const mesh::Vector3& a = mesh.positions[indices[at]];
        const mesh::Vector3& b = mesh.positions[indices[at + 1]];
        const mesh::Vector3& c = mesh.positions[indices[at + 2]];
        const float kArea = ((b[0] - a[0]) * (c[2] - a[2])) - ((c[0] - a[0]) * (b[2] - a[2]));
        const float kSecond = (((x - a[0]) * (c[2] - a[2])) - ((c[0] - a[0]) * (z - a[2]))) / kArea;
        const float kThird = (((b[0] - a[0]) * (z - a[2])) - ((x - a[0]) * (b[2] - a[2]))) / kArea;
        if (kArea != 0 && kSecond > -1e-4F && kThird > -1e-4F && kSecond + kThird < 1 + 1e-4F) {
            return a[1] + (kSecond * (b[1] - a[1])) + (kThird * (c[1] - a[1]));
        }
    }
    return std::nullopt;
}

} // namespace

RAWFRAME_TEST(AMeshIsCutIntoPiecesThatKeepToItsSurface) {
    mesh::Mesh made = *mesh::cooked(hill());
    const mesh::Mesh kWhole = made;
    addPieces(made);
    RAWFRAME_EXPECT(mesh::validate(made).has_value() && made.parts[0].pieces > 6 && made.parts[1].pieces > 6);
    std::size_t before = made.indices.size();
    for (const float kEnough : {0.01F, 0.03F, 0.1F, 0.3F, 1.0F}) {
        const std::vector<std::vector<std::uint32_t>> kParts = drawn(made, [kEnough](const mesh::Piece&) {
            return kEnough;
        });
        std::vector<std::uint32_t> all = kParts[0];
        all.insert(all.end(), kParts[1].begin(), kParts[1].end());
        RAWFRAME_EXPECT(all.size() < before);
        before = all.size();
        // Nowhere far from the hill, and no hole in it; at its rim, which
        // may draw in as far, there is nothing to ask.
        float furthest = 0;
        for (std::size_t vertex = 0; vertex < made.positions.size(); vertex += 37) {
            const mesh::Vector3& kPlace = made.positions[vertex];
            if (kPlace[1] > kBirdHigh / 2 ||
                std::min(std::min(kPlace[0], kPlace[2]), kHillSide - std::max(kPlace[0], kPlace[2])) < kEnough) {
                continue;
            }
            const std::optional<float> kHeight = heightAt(made, all, kPlace[0], kPlace[2]);
            furthest = std::max(furthest, kHeight.has_value() ? std::abs(*kHeight - kPlace[1]) : kHillSide);
        }
        RAWFRAME_EXPECT(furthest < 2 * kEnough);
        // The bird is there, its wings no shorter than was allowed.
        float wings = 0;
        for (const std::uint32_t kIndex : all) {
            const mesh::Vector3& kPlace = made.positions[kIndex];
            wings = kPlace[1] > kBirdHigh / 2 ? std::max(wings, std::abs(kPlace[0] - 1)) : wings;
        }
        RAWFRAME_EXPECT(wings > 0 && wings >= kWing - kEnough);
        // Both halves hold every place where they meet.
        for (const std::vector<std::uint32_t>& kPart : kParts) {
            std::vector<float> met;
            for (const std::uint32_t kIndex : kPart) {
                if (const mesh::Vector3& kPlace = made.positions[kIndex]; kPlace[0] == kHillSide / 2) {
                    met.push_back(kPlace[2]);
                }
            }
            std::ranges::sort(met);
            const auto kSame = std::ranges::unique(met);
            RAWFRAME_EXPECT(met.size() - kSame.size() == kCells + 1);
        }
        // And beside the whole triangles of the other end no gap opens.
        for (const std::size_t kAxis : {0U, 2U}) {
            const std::vector<std::vector<std::uint32_t>> kMixed = drawn(made, [&](const mesh::Piece& piece) {
                return piece.center[kAxis] < kHillSide / 2 ? kEnough : 0.0F;
            });
            all = kMixed[0];
            all.insert(all.end(), kMixed[1].begin(), kMixed[1].end());
            RAWFRAME_EXPECT(openEdges(made, all, kEnough) == 0);
        }
    }
    RAWFRAME_EXPECT(before * 8 < made.indices.size());
    // Its finest are its own triangles, and all it has where none is wanted
    // simpler.
    mesh::Mesh exact = kWhole;
    addPieces(exact, false);
    RAWFRAME_EXPECT(mesh::validate(exact).has_value() && exact.coarser.empty() && exact.pieces.size() == 5);
    const auto kTriangles = [](const mesh::Mesh& mesh) {
        std::vector<std::array<std::uint32_t, 3>> all;
        for (std::size_t at = 0; at < mesh.indices.size(); at += 3) {
            all.push_back({mesh.indices[at], mesh.indices[at + 1], mesh.indices[at + 2]});
        }
        std::ranges::sort(all);
        return all;
    };
    RAWFRAME_EXPECT(kTriangles(exact) == kTriangles(kWhole) && exact.indices == made.indices);
    // One of few triangles is not cut.
    mesh::Mesh small = *mesh::cooked(hill(6));
    addPieces(small);
    RAWFRAME_EXPECT(small.pieces.empty());
    // One colored by a palette, a square of it for each stripe, has no
    // triangle that reaches from one square to another.
    mesh::Shape striped = hill();
    for (std::size_t at = 0; at < striped.positions.size(); ++at) {
        const std::size_t kFirst = at / 3 * 3;
        const float kMiddle =
            (striped.positions[kFirst][0] + striped.positions[kFirst + 1][0] + striped.positions[kFirst + 2][0]) / 3;
        striped.uvs[at] = {std::fmod(std::floor(kMiddle) * 0.37F, 1.0F), 0.5F};
    }
    mesh::Mesh palette = *mesh::cooked(striped);
    addPieces(palette);
    RAWFRAME_EXPECT(palette.pieces.front().indexCount * 8 < palette.parts.front().indexCount);
    for (std::size_t at = 0; at < palette.coarser.size(); at += 3) {
        const mesh::Vector2& kSquare = palette.shading[palette.coarser[at]].uv;
        RAWFRAME_EXPECT(palette.shading[palette.coarser[at + 1]].uv == kSquare &&
                        palette.shading[palette.coarser[at + 2]].uv == kSquare);
    }
    // The same bytes on every machine.
    std::string digest;
    for (const std::byte kByte : base::sha256(*mesh::encode(made))) {
        digest += "0123456789abcdef"[std::to_integer<std::size_t>(kByte) >> 4U];
        digest += "0123456789abcdef"[std::to_integer<std::size_t>(kByte) & 0xFU];
    }
    RAWFRAME_EXPECT(digest == "4d9755452601e6c184076075f94b272818b8e63fed575cfe4e2c96e4c4aefa9d");
}
