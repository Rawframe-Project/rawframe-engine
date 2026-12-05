#pragma once

// The `audio.acoustics` document a game's `acoustics` line names: the
// acoustic materials its static bodies are made of, each by the identity a
// `rawframe.sound.Surface` gives it, and what each lets through.

#include "rawframe/audio/acoustic_scene.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace rawframe::audio {

/// The most materials an acoustics document declares: a scene's, less the
/// one a surface without a material is made of.
inline constexpr std::size_t kMaximumDeclaredMaterials = kMaximumAcousticMaterials - 1;

/// A material as the document declares it.
struct DeclaredMaterial {
    /// Its identity, never nought: nought is a surface of no material.
    std::uint64_t id = 0;
    AcousticMaterial material;
};

/// Reads an `audio.acoustics` document in its canonical text: one material
/// or more, at most `kMaximumDeclaredMaterials`, each identity used once and
/// not nought, and three transmissions each nought to one. Refused in
/// `rawframe.document`'s domain at the field at fault.
[[nodiscard]] result::Result<std::vector<DeclaredMaterial>> readAcoustics(std::string_view text);

} // namespace rawframe::audio
