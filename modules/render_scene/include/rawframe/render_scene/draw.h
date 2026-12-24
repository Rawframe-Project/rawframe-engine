#pragma once

// One model as a frame draws it, in the picture and in the lights' shadows.

#include "rawframe/world/world.h"

#include <array>
#include <cstdint>

namespace rawframe::render_scene {

/// Column-major, as shaders read them.
using Matrix = std::array<float, 16>;

/// One model to draw, or a run of its mesh's parts that draw with one
/// material: its mesh and the run's indices, where it is relative to
/// the eye (the World's axes, meters), and its surface's base color in
/// linear light.
struct SceneDraw {
    std::uint64_t mesh = 0;
    std::uint32_t firstIndex = 0;
    /// Nought for every index from the first.
    std::uint32_t indexCount = 0;
    /// Model space to eye-relative World space: turn, scale, and place.
    Matrix model{};
    std::array<float, 4> color{1, 1, 1, 1};
    /// Its material's place in the frame's materials: the Model's
    /// when it names one, else its parts' own.
    std::uint32_t material = 0;
    /// Drawn, and no light's shadow has it (`Casts::Nothing`): the contact
    /// shadows, which go by what is drawn, are to pass over it.
    bool castsNothing = false;
    world::EntityHandle entity;
    /// Where the model was the frame before, relative to this frame's eye:
    /// what its motion is measured from; the model itself where it
    /// was not drawn then.
    Matrix previous{};
    /// A posed skinned mesh's palette: its first matrix among the
    /// frame's, and how many; none for one drawn as its mesh was bound. A
    /// vertex is skinned in the model's space, then the model places it.
    std::uint32_t palette = 0;
    std::uint32_t joints = 0;
    /// The palette it was posed with the frame before, as many matrices
    /// among the frame's: what its vertices' motion is measured from, as
    /// `previous` is its model's; `palette` where it was not posed
    /// then.
    std::uint32_t previousPalette = 0;

    friend bool operator==(const SceneDraw&, const SceneDraw&) = default;
};

} // namespace rawframe::render_scene
