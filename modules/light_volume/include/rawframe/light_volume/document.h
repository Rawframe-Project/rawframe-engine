#pragma once

// A light volume's document: the box it fills and what stands in it and round
// it, from which a cook works out what each place in the box sees. It says
// nothing of light, and names no place: those are the engine's.
//
//     volume 1
//     box 1.4 1.2 9.6
//     apart 0.5
//     mesh coach.glb
//     mesh chair.glb 0.6 -1.1 -3 90
//     sheet curtain.glb 1.3 0 2
//     clear window_glass 0.85
//
// `box` is half its sides in meters, along the axes of the entity that shows
// it. `apart` is how far from one another the places may stand. Each `mesh`
// is a glTF by its path from the document, then where it stands in the box
// and its turn about the upright in degrees, both nought when left out.
// `sheet` is a mesh too, whose faces are walls from both sides: a curtain, or
// a partition without thickness. A mesh's own backs say that a place lies
// inside it, and a glTF's double sided material has none.
// `clear` is a material of theirs by its name that lets light through, and
// how much of it; every other one lets none.

#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::light_volume {

struct Standing {
    std::string mesh;
    std::array<double, 3> at{};
    double turn = 0;
    /// Whether its faces are walls from both sides.
    bool sheet = false;

    friend bool operator==(const Standing&, const Standing&) = default;
};

struct Clear {
    std::string material;
    double share = 0;

    friend bool operator==(const Clear&, const Clear&) = default;
};

struct Document {
    std::array<double, 3> half{};
    double apart = 0;
    std::vector<Standing> meshes;
    std::vector<Clear> clear;

    friend bool operator==(const Document&, const Document&) = default;
};

struct Limits {
    double mostMeters = 1024;
    std::size_t mostPlaces = 32768;
    std::size_t mostMeshes = 256;
    std::size_t mostClear = 64;
    std::size_t mostNameBytes = 256;
};

/// Refuses (`BadSource`), naming the line, what is not a volume as above, and
/// one with more places than the limit.
[[nodiscard]] result::Result<Document> parseDocument(std::string_view text, const Limits& limits = {});

} // namespace rawframe::light_volume
