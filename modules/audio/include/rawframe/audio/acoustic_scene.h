#pragma once

// What sound meets on its way: the static triangles a client hears the World
// through, each of a material that lets so much through, in the three bands
// of Maul Audio's direct effect. Sounds whose attenuation asks for occlusion
// are hidden by it; see `Sounds::setScene`.

#include "rawframe/audio/sounds.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::audio {

/// The most materials a scene names.
inline constexpr std::size_t kMaximumAcousticMaterials = 1'024;
/// The most triangles a scene holds, over all its meshes.
inline constexpr std::size_t kMaximumAcousticTriangles = 16'777'216;

/// What a surface lets through: the share of amplitude one crossing passes,
/// per band (up to 800 Hz, 800 Hz to 8 kHz, above 8 kHz), each nought to
/// one. A closed wall has two surfaces, and each lets its share through.
struct AcousticMaterial {
    std::array<float, 3> transmission{};
};

/// Triangles over shared vertices, in the World's meters.
struct AcousticMesh {
    std::span<const Position> vertices;
    /// Three vertex indices a triangle.
    std::span<const std::uint32_t> indices;
    /// Each triangle's material, by index in the scene's.
    std::span<const std::uint32_t> materials;
};

class AcousticScene {
public:
    /// Copies the meshes and materials into a scene. Refuses a mesh whose
    /// indices are not three a triangle or name a vertex it lacks, whose
    /// materials are not one a triangle or name one the scene lacks, or with
    /// a vertex not finite; a material outside nought to one; and more than
    /// `kMaximumAcousticMaterials` materials or `kMaximumAcousticTriangles`
    /// triangles.
    [[nodiscard]] static result::Result<std::unique_ptr<AcousticScene>>
    create(std::span<const AcousticMesh> meshes, std::span<const AcousticMaterial> materials);

    AcousticScene(const AcousticScene&) = delete;
    AcousticScene& operator=(const AcousticScene&) = delete;
    ~AcousticScene();

    [[nodiscard]] std::span<const AcousticMaterial> materials() const noexcept;
    [[nodiscard]] std::size_t triangles() const noexcept;

private:
    // Sounds runs its queries on the scene within.
    friend class Sounds;
    struct State;
    explicit AcousticScene(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::audio
