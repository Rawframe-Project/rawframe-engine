#pragma once

// Which of a mesh's pieces stand for it in one picture: a view's, a shadow
// map's.

#include "rawframe/mesh/mesh.h"
#include "space.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace rawframe::render_scene {

/// A run of a mesh's indices.
struct Range {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
};

/// How far off what lies in a sphere relative to the eye may be, in meters,
/// before a view shows it that shows what is off by more than `most` meters a
/// meter ahead: at the sphere's nearest point.
[[nodiscard]] inline float shownOff(const Vector& center, float radius, float most) noexcept {
    const float kAway = std::sqrt((center[0] * center[0]) + (center[1] * center[1]) + (center[2] * center[2]));
    return std::max(kAway - radius, 0.0F) * most;
}

/// Calls `take` with each run of indices that stands for `pieces`, whole trees
/// of them, those that lie together as one. They are placed by `model`, which
/// makes nothing more than `scale` times as large. A piece whose sphere is
/// `outside(center, radius)` is left out with all beneath it. Of the others the
/// first is taken that is no further off than `enough(center, radius)`, in
/// meters.
template <typename Outside, typename Enough, typename Take>
void choosePieces(std::span<const mesh::Piece> pieces,
                  const Matrix& model,
                  float scale,
                  const Outside& outside,
                  const Enough& enough,
                  const Take& take) {
    Range last{};
    for (std::size_t at = 0; at < pieces.size();) {
        const mesh::Piece& kPiece = pieces[at];
        Vector center = {model[12], model[13], model[14]};
        for (std::size_t column = 0; column < 3; ++column) {
            for (std::size_t row = 0; row < 3; ++row) {
                center[row] += model[(column * 4) + row] * kPiece.center[column];
            }
        }
        const float kRadius = kPiece.radius * scale;
        const bool kOutside = outside(center, kRadius);
        if (!kOutside && kPiece.beneath != 0 && kPiece.error * scale > enough(center, kRadius)) {
            ++at;
            continue;
        }
        at += std::size_t{kPiece.beneath} + 1;
        if (kOutside) {
            continue;
        }
        if (last.firstIndex + last.indexCount == kPiece.firstIndex) {
            last.indexCount += kPiece.indexCount;
            continue;
        }
        if (last.indexCount != 0) {
            take(last);
        }
        last = {.firstIndex = kPiece.firstIndex, .indexCount = kPiece.indexCount};
    }
    if (last.indexCount != 0) {
        take(last);
    }
}

} // namespace rawframe::render_scene
