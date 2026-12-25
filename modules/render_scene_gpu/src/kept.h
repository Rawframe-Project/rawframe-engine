#pragma once

// The lamps' shadow squares kept from frame to frame: what stands still to its
// lamp is drawn into an atlas of its own and only when it is another thing, and
// what moves is drawn over that into the atlas the lit passes read.

#include "meshes.h"
#include "pipelines.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <span>
#include <vector>

namespace rawframe::render_scene_gpu {

/// `value` taken into what `made` tells apart: SplitMix64's finalizer.
[[nodiscard]] constexpr std::uint64_t mixed(std::uint64_t made, std::uint64_t value) noexcept {
    made = (made ^ value) + 0x9E3779B97F4A7C15U;
    made = (made ^ (made >> 30U)) * 0xBF58476D1CE4E5B9U;
    made = (made ^ (made >> 27U)) * 0x94D049BB133111EBU;
    return made ^ (made >> 31U);
}

/// A number for each of `scene`'s materials as a caster is cut by it now: what it
/// says of itself, the pictures it has on the device, and which of its program's
/// pipelines are there. One that a view draws is another one each `picture`.
[[nodiscard]] std::vector<std::uint64_t> looksOf(const render_scene::SceneFrame& scene,
                                                 const render::DeviceTextures& textures,
                                                 const Pipelines& pipelines,
                                                 std::uint64_t picture);

class KeptSquares {
public:
    explicit KeptSquares(mrhiDevice* native) noexcept;
    KeptSquares(const KeptSquares&) = delete;
    KeptSquares& operator=(const KeptSquares&) = delete;
    ~KeptSquares();

    /// What the squares of `shadows` have to draw, held against what their
    /// places hold: by what their still casters are known by, and by the meshes
    /// and materials those are drawn with, `looks` a number for each material as
    /// the device has it now.
    void plan(const render_scene::SceneLightShadows& shadows,
              const std::map<std::uint64_t, const HeldMesh*>& usable,
              std::span<const std::uint64_t> looks);

    /// Nothing is kept: the next frame draws every square whole.
    void drop() noexcept;

    /// Whether a square's still casters are drawn anew, and whether it is begun
    /// from what is kept and its moving ones drawn over it; one for each.
    [[nodiscard]] std::span<const std::uint8_t> anew() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> begun() const noexcept;
    /// Whether any is, and whether nothing is held yet, so that a pass begins
    /// with an empty atlas.
    [[nodiscard]] bool anyAnew() const noexcept;
    [[nodiscard]] bool anyBegun() const noexcept;
    [[nodiscard]] bool empty() const noexcept;

    /// The two atlases, `side` texels wide, in the open frame.
    result::Status declare(std::uint32_t side);
    [[nodiscard]] mrhiResourceId still() const noexcept;
    [[nodiscard]] mrhiResourceId shown() const noexcept;

    /// The frame ended: what it drew is held only if it was submitted.
    void ended(bool submitted) noexcept;

private:
    /// What a place of the atlas holds.
    struct Held {
        std::uint32_t x = 0;
        std::uint32_t y = 0;
        std::uint32_t side = 0;
        std::uint64_t still = 0;
        std::uint64_t look = 0;
        /// Whether something that moves was drawn over it.
        bool moved = false;
    };

    void destroy() noexcept;

    mrhiDevice* native_ = nullptr;
    mrhiTextureId stillMap_{};
    mrhiTextureId shownMap_{};
    std::uint32_t side_ = 0;
    mrhiResourceId still_{};
    mrhiResourceId shown_{};
    std::vector<Held> held_;
    std::vector<Held> coming_;
    std::vector<std::uint8_t> anew_;
    std::vector<std::uint8_t> begun_;
};

} // namespace rawframe::render_scene_gpu
