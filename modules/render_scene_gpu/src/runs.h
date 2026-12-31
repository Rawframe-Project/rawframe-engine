#pragma once

// A frame's draws placed for the device: each draw's instance data, in
// order, and the runs of one mesh, one material's program, and its textures
// each, an
// instanced draw apiece from its first instance; the opaque, masked, and
// translucent draws', and each shadow's casters'.

#include "meshes.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::render_scene_gpu {

/// Bytes of a buffer of the frame's, from one on.
struct BufferFrom {
    mrhiResourceId buffer{};
    std::uint64_t offset = 0;
};

/// Which of a model's faces a view draws: those that wind counterclockwise
/// toward it; those that wind the other way, a mirrored model's own fronts,
/// whose placement turns it inside out; or both, for a double-sided material
/// and for every caster, whose backs shade too.
enum class Side : std::uint8_t {
    Front,
    Turned,
    Both
};
inline constexpr std::size_t kSides = 3;

/// How a view draws a model, by what shows through it: whole; cut by its
/// coverage; as water, whose thickness reaches what lies behind it; or as
/// glass, over what is behind it. A `Placed` has the runs of each.
enum class Kind : std::uint8_t {
    Whole,
    Cut,
    Water,
    Glass
};

/// How the models of a material are drawn: what is placed (`placeDraws`, the
/// covers, the stands) and what pipelines are asked for ahead (`Pipelines::
/// wantPrograms`) are both told from here, so that one is never without the
/// other.
struct Look {
    Kind kind = Kind::Whole;
    Side side = Side::Front;
};

/// Of a model, unless it is mirrored.
[[nodiscard]] Look lookOf(const render_scene::SceneFrame& scene, std::uint32_t material) noexcept;
/// Of a cover's or a stand's plant, which nothing shows through; with
/// `shared`, of what several of a stand's materials draw together, which is cut
/// and seen from behind whatever each of them says.
[[nodiscard]] Look
plantLookOf(const render_scene::SceneFrame& scene, std::uint32_t material, bool shared = false) noexcept;

struct Run {
    const HeldMesh* mesh = nullptr;
    /// The mesh's indices it draws.
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    render_scene::SceneTextures texture;
    /// Its material's own program, which draws it, and cuts
    /// it as a masked caster; none for the engine's own, and for
    /// the solid casters.
    const material::ProgramMaterial* program = nullptr;
    Side side = Side::Front;
    /// A posed model's first joint matrix among the frame's, and how many;
    /// none for one drawn as bound. Each posed model is a run.
    std::uint32_t palette = 0;
    std::uint32_t joints = 0;
    /// Its first joint matrix the frame before.
    std::uint32_t previousPalette = 0;
    /// Where its instances are, the first at the offset, if not among the
    /// frame's placements; and the arguments of its draw where the device
    /// counts them, `first` and `count` nought.
    std::optional<BufferFrom> instances;
    std::optional<BufferFrom> arguments;
};
using Runs = std::vector<Run>;

/// Draws `run`, its mesh bound before as `bound` says: from its own instances,
/// or from the frame's placements, `shared`; bound again where `placed`, those
/// bound last in the pass, are others.
result::Status drawRun(mrhiDevice* native,
                       mrhiPassId pass,
                       const Run& run,
                       const BoundMesh& bound,
                       mrhiResourceId shared,
                       std::optional<BufferFrom>& placed);

/// A shadow square's casters: the solid by mesh, the masked by mesh and
/// texture, cut.
struct Casters {
    Runs solid;
    Runs masked;

    [[nodiscard]] bool empty() const noexcept {
        return solid.empty() && masked.empty();
    }
};

/// The plants a frame's mirror shows, and those that cast into each cascade
/// of its own shadow maps.
struct MirroredPlants {
    Casters seen;
    std::array<Casters, 4> cascades;
};

struct Placed {
    std::vector<float> instances;
    /// The opaque draws', the translucent draws', then each of the
    /// sun's cascades' casters', then each square of the punctual
    /// shadows' atlas's.
    Runs runs;
    /// The masked draws', cut in the depth prepass.
    Runs maskedRuns;
    Runs translucentRuns;
    /// Those of them that are drawn after the particles (`Panes`).
    Runs overSmokeRuns;
    /// The translucent draws' whose material's thickness reaches what lies
    /// behind them, as water's: drawn before the others.
    Runs waterRuns;
    std::array<Casters, 4> cascadeRuns;
    /// Of each square of the punctual shadows' atlas, those that move or, where
    /// nothing is kept, all; and those that stand still, where they are drawn
    /// anew.
    std::vector<Casters> slotRuns;
    std::vector<Casters> stillRuns;
};

/// The placements of `scene`'s draws whose mesh is `usable`, and their
/// runs; each model left out for its mesh is counted in `modelsLeftOut`.
/// `anew` says of each square of the punctual shadows whether what stands still
/// in it is drawn anew; none where nothing is kept. `overSmoke` says of each draw
/// whether it is a pane drawn after the particles; none where none is.
[[nodiscard]] Placed placeDraws(const render_scene::SceneFrame& scene,
                                const std::map<std::uint64_t, const HeldMesh*>& usable,
                                std::uint64_t& modelsLeftOut,
                                std::span<const std::uint8_t> anew = {},
                                std::span<const std::uint8_t> overSmoke = {});

} // namespace rawframe::render_scene_gpu
