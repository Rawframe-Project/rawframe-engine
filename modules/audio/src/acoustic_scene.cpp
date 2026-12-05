#include "rawframe/audio/acoustic_scene.h"

#include "acoustic_scene_state.h"
#include "rawframe/audio/errors.h"

#include <algorithm>
#include <cmath>

namespace rawframe::audio {

namespace {

std::unexpected<result::Error> refuse(std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kAudioDomain, code(AudioError::BadScene), why).error()};
}

bool shareOf(float value) noexcept {
    return value >= 0 && value <= 1;
}

bool finite(const Position& at) noexcept {
    return std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z);
}

} // namespace

AcousticScene::AcousticScene(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

AcousticScene::~AcousticScene() = default;

result::Result<std::unique_ptr<AcousticScene>> AcousticScene::create(std::span<const AcousticMesh> meshes,
                                                                     std::span<const AcousticMaterial> materials) {
    if (materials.size() > kMaximumAcousticMaterials) {
        return refuse("a scene names at most 1,024 materials");
    }
    if (!std::ranges::all_of(materials, [](const AcousticMaterial& material) {
            return std::ranges::all_of(material.transmission, shareOf);
        })) {
        return refuse("a material lets through nought to one of each band");
    }
    std::size_t triangles = 0;
    for (const AcousticMesh& mesh : meshes) {
        const std::size_t kTriangles = mesh.indices.size() / 3;
        if (mesh.indices.size() % 3 != 0 || mesh.materials.size() != kTriangles ||
            mesh.vertices.size() > 0xFFFF'FFFFU) {
            return refuse("a mesh has three indices and one material a triangle");
        }
        if (kTriangles > kMaximumAcousticTriangles - triangles) {
            return refuse("a scene holds at most 16,777,216 triangles");
        }
        triangles += kTriangles;
        if (!std::ranges::all_of(mesh.indices, [&mesh](std::uint32_t index) {
                return index < mesh.vertices.size();
            })) {
            return refuse("a triangle's vertex is one of its mesh's");
        }
        if (!std::ranges::all_of(mesh.materials, [&materials](std::uint32_t index) {
                return index < materials.size();
            })) {
            return refuse("a triangle's material is one of the scene's");
        }
        if (!std::ranges::all_of(mesh.vertices, finite)) {
            return refuse("a mesh's vertices are finite");
        }
    }
    auto state = std::make_unique<State>();
    state->materials.assign(materials.begin(), materials.end());
    state->triangles = triangles;
    // Maul Audio takes its own vectors; Position is three floats, but is
    // copied field by field rather than taken for one.
    std::vector<std::vector<maudVector3>> vertices;
    std::vector<maudMesh> made;
    vertices.reserve(meshes.size());
    made.reserve(meshes.size());
    for (const AcousticMesh& mesh : meshes) {
        std::vector<maudVector3>& points = vertices.emplace_back();
        points.reserve(mesh.vertices.size());
        for (const Position& at : mesh.vertices) {
            points.push_back(maudVector3{.x = at.x, .y = at.y, .z = at.z});
        }
        made.push_back(maudMesh{.vertices = points.data(),
                                .vertexCount = static_cast<std::uint32_t>(points.size()),
                                .indices = mesh.indices.data(),
                                .materials = mesh.materials.data(),
                                .triangleCount = static_cast<std::uint32_t>(mesh.indices.size() / 3)});
    }
    maudSceneDef def = maudDefaultSceneDef();
    def.meshes = made.data();
    def.meshCount = static_cast<std::uint32_t>(made.size());
    def.maxTriangles = static_cast<std::uint32_t>(std::max<std::size_t>(triangles, 1));
    if (maudCreateScene(&def, &state->scene) != maud_success) {
        return result::fail(result::ErrorClass::ResourceExhausted,
                            kAudioDomain,
                            code(AudioError::BadScene),
                            "the acoustic scene could not be built");
    }
    return std::unique_ptr<AcousticScene>{new AcousticScene{std::move(state)}};
}

std::span<const AcousticMaterial> AcousticScene::materials() const noexcept {
    return state_->materials;
}

std::size_t AcousticScene::triangles() const noexcept {
    return state_->triangles;
}

} // namespace rawframe::audio
