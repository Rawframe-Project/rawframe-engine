#pragma once

// What a frame draws of the stands it shows, before the device chooses each
// plant's level: for each view, the camera's and each shadow's, the chunks
// in its reach and in it, and room for all of their plants at every level
// that any of them can be at. Plain code: the device's pass (stands.h) reads
// what it lists, and the tests hold both to `stand`'s own choice.

#include "rawframe/cover_gpu/plan.h"
#include "rawframe/stand/packed.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::cover_gpu {

/// A stand in the World, its entity at `position`, neither turned nor
/// scaled.
struct StandAt {
    std::array<double, 3> position{};
    const stand::Packed* stand = nullptr;
};

/// A view of the stands. A shadow's has the camera's eye, by which a kind
/// casts or not, and its own planes; it takes each kind's one level that
/// casts.
struct StandView {
    View view;
    bool shadow = false;
    /// How far from the camera the shadows of a shadow map fall, in meters, by
    /// which it takes what a kind casts; and the way to its light.
    float falls = 0;
    std::array<float, 3> toLight{};
    /// How many times as large the view shows a thing as one 60 degrees high
    /// does, for which a stand's distances are: each level reaches as many
    /// times as far. A shadow's own distance is as it is.
    float larger = 1;
    /// How many times as many lines the view draws as those distances are for:
    /// each level but the last reaches as many times as far as well, since what
    /// is wrong with the next one is seen so much better. Where a plant ends is
    /// the last one's, and no matter of lines.
    float finer = 1;
};

/// `kind` with its levels as far as `view`, no shadow's, has them.
[[nodiscard]] stand::PackedKind kindIn(const stand::PackedKind& kind, const StandView& view);

/// One draw of a frame's: a level of a stand's kind in a view, and the
/// instances its plants are written in.
struct StandRange {
    std::uint32_t view = 0;
    std::uint64_t mesh = 0;
    std::uint64_t material = 0;
    /// Whether its plants change to this level or from it: each keeps some of
    /// its pixels, as its instance says, and has to be drawn cut.
    bool shared = false;
    std::uint32_t first = 0;
    /// Never fewer than are written.
    std::uint32_t room = 0;
};

/// A stand in a view as the shader reads it (std140, shaders/choose.slang's
/// `Choosing`).
struct ChoosingBlock {
    std::array<std::uint32_t, 4> what{};
    std::array<std::uint32_t, 4> where{};
    std::array<std::array<float, 4>, 6> planes{};
    /// The view's eye in the World.
    std::array<float, 4> eye{};
    Blowing blowing;
    /// Of a shadow map whose plants are chosen by what is asked of it.
    std::array<std::array<float, 4>, 3> toMap{};
};
static_assert(sizeof(ChoosingBlock) == 256, "the stands' shader reads a stand in a view as 256 bytes");

/// A stand in a view: both by their place among those given, and the chunks it
/// has.
struct StandBatch {
    ChoosingBlock choosing;
    std::uint32_t view = 0;
    std::uint32_t stand = 0;
    std::uint32_t chunks = 0;
};

struct StandPlan {
    /// Everything the shader reads but the batches' own and the plants.
    std::vector<std::uint32_t> words;
    std::vector<StandBatch> batches;
    std::vector<StandRange> ranges;
    /// The ranges' room, together.
    std::uint32_t instances = 0;
    /// Plants in chunks there was no room for, each view's farthest.
    std::uint32_t leftOut = 0;
};

/// What `views` draw of `stands`, in at most `mostInstances` plants: the
/// views in their order, and in each the nearest chunks first.
[[nodiscard]] StandPlan standsPlanned(std::span<const StandAt> stands,
                                      std::span<const StandView> views,
                                      const MaterialPlace& materials,
                                      std::uint32_t mostInstances);

} // namespace rawframe::cover_gpu
