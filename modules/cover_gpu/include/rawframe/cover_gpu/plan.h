#pragma once

// What a frame grows, worked out before the device does: for each ring of
// each cover, the blocks of cells that are within reach, in view and on a
// ground with something to grow, with what the device needs to know of each
// (`cover::blockOf`), and the room each mesh's clumps may take. The rest, a
// cell at a time, is the compute pass's (covers.h).

#include "rawframe/cover/cover.h"
#include "rawframe/cover/placement.h"
#include "rawframe/terrain/terrain.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace rawframe::cover_gpu {

/// A terrain in the World, its first sample at `position`, neither turned
/// nor scaled.
struct GroundAt {
    std::array<double, 3> position{};
    const terrain::Terrain* terrain = nullptr;
};

/// Where a frame is seen from. What is in view is on the inside of each of
/// the first `planeCount` planes: its place from the eye along the plane's
/// direction (a unit long) no further back than its last number. None hides
/// nothing.
struct View {
    std::array<double, 3> eye{};
    std::array<std::array<float, 4>, 6> planes{};
    std::uint32_t planeCount = 0;

    /// The eye as a shader takes it.
    [[nodiscard]] std::array<float, 4> place() const noexcept {
        return {static_cast<float>(eye[0]), static_cast<float>(eye[1]), static_cast<float>(eye[2]), 1};
    }
};

/// The World's wind as the frame's materials read it, which each plant is given
/// at its foot (std140, shaders/instance.slang's `Blowing`): as it is, as it was
/// the frame before, its drift along x and z at both, and where the air its
/// sources move begins among the materials' rows at both, nought for none. The
/// last number is one where any of it is given: without, a plant's instance
/// says that it brings none, and its vertices work it out.
struct Blowing {
    std::array<float, 4> wind{};
    std::array<float, 4> before{};
    std::array<float, 4> drift{};
    std::array<float, 4> from{};
};

/// The wind a frame gives its plants, and the open frame's buffer of the
/// materials' rows its air lies in; no key where it gives none.
struct Air {
    Blowing blowing;
    std::uint64_t rows = 0;
    std::uint64_t bytes = 0;
};

/// A cover shown, with the lines it keeps clear of, and the share of its clumps the
/// player asks to see.
struct Shown {
    const cover::Cover* cover = nullptr;
    std::span<const cover::Cleared> lines;
    float density = 1;
};

/// One draw of a frame's: a mesh of a kind in a ring of a cover, and the
/// instances its clumps are written in.
struct Range {
    std::uint64_t mesh = 0;
    std::uint64_t material = 0;
    std::uint32_t first = 0;
    /// The clumps there is room for: past them, none is drawn.
    std::uint32_t room = 0;
};

/// A ring of a cover on a ground as the shader reads it (std140,
/// shaders/grow.slang's `Growing`).
struct GrowingBlock {
    std::array<std::uint32_t, 4> what{};
    std::array<std::uint32_t, 4> where{};
    std::array<float, 4> ring{};
    std::array<float, 4> before{};
    std::array<float, 4> ground{};
    std::array<std::array<float, 4>, 6> planes{};
    /// The eye in the World.
    std::array<float, 4> eye{};
    Blowing blowing;
};
static_assert(sizeof(GrowingBlock) == 256, "the cover's shader reads a ring as 256 bytes");

/// A ring of a cover on a ground: the ground's place among those given, and
/// the blocks it has.
struct Batch {
    GrowingBlock growing;
    std::uint32_t ground = 0;
    std::uint32_t blocks = 0;
};

struct Plan {
    /// Everything the shader reads but the batches' own.
    std::vector<std::uint32_t> words;
    std::vector<Batch> batches;
    std::vector<Range> ranges;
    /// The ranges' room, together.
    std::uint32_t instances = 0;
    /// The clumps, at most, of the blocks there was no room for.
    std::uint64_t leftOut = 0;
};

/// A material's place among those the frame draws with.
using MaterialPlace = std::function<std::uint32_t(std::uint64_t material)>;

/// The words of a plan's blocks, at most, two megabytes: far more than a
/// field of many small blocks takes. What says how its kinds grow, a ring on a
/// ground each, is beside them, less than four megabytes in the largest frame.
inline constexpr std::uint32_t kMostBlockWords = 1U << 19U;

/// What `view` grows of `covers` on `grounds`, in at most `mostInstances`
/// clumps and `kMostBlockWords`: past them, the furthest blocks grow none.
[[nodiscard]] Plan planned(std::span<const Shown> covers,
                           std::span<const GroundAt> grounds,
                           const View& view,
                           const MaterialPlace& materials,
                           std::uint32_t mostInstances);

} // namespace rawframe::cover_gpu
