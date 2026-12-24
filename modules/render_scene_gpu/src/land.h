#pragma once

#include "pipelines.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A terrain as the map's shader reads it (std430, `land.slang`): its first
/// sample's place and height, in meters from the map's corner and base; how
/// far apart its samples are, and how many there are each way.
struct LandGround {
    std::array<float, 4> place{};
    std::array<float, 4> samples{};

    friend bool operator==(const LandGround&, const LandGround&) = default;
};
static_assert(sizeof(LandGround) == 32, "the land's shader reads a terrain as 32 bytes");

/// How the terrains of a frame lie on the map: the map's corner in the
/// World, whose height is the map's base; the meters between two texels and
/// how many there are each way; and each terrain, with its heights' texture.
struct LandMap {
    std::array<double, 3> corner{0, 0, 0};
    float cell = 0;
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    std::vector<LandGround> grounds;
    std::vector<std::uint64_t> heights;
    /// Terrains past the most a map holds.
    std::size_t leftOut = 0;

    friend bool operator==(const LandMap&, const LandMap&) = default;
};

/// The map that holds all of `grounds`, as fine as the finest of them where
/// that many texels are enough; no texels for none.
[[nodiscard]] LandMap landMapOf(const std::vector<render_scene::SceneGround>& grounds);

/// The land's shadow past the cascades: for each place of the terrains the
/// height below which the land toward the sun hides it, in a map kept from
/// frame to frame. It is made again when the terrains change or the sun has
/// moved by a thirtieth of its width.
class LandShadow {
public:
    /// The most texels along a side, and terrains.
    static constexpr std::uint32_t kMostSide = 1024;
    static constexpr std::size_t kMostGrounds = 256;

    explicit LandShadow(mrhiDevice* native) noexcept;
    LandShadow(const LandShadow&) = delete;
    LandShadow& operator=(const LandShadow&) = delete;
    ~LandShadow();

    /// Whether `frame` wants it: it has terrains and a sun that casts
    /// shadows and stands neither overhead nor under the horizon.
    [[nodiscard]] static bool wanted(const render_scene::SceneFrame& frame) noexcept;
    /// The heights' textures it needs to lay `frame`'s terrains, none when
    /// it holds them.
    [[nodiscard]] std::vector<std::uint64_t> needs(const render_scene::SceneFrame& frame);

    /// Joins the open frame when it is wanted and `made`, its pipelines are
    /// made: the map declared, and what the upload pass writes added to
    /// `writes`. Until every terrain's heights are held it waits.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const render::DeviceTextures& textures,
                           std::vector<mrhiAccess>& writes);

    /// Whether the open frame has the map, and it.
    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] mrhiResourceId map() const noexcept;
    /// Where `eye` is on the map in texels, the texels a meter, and its
    /// height over the map's base; and the meters between two texels.
    [[nodiscard]] std::array<float, 4> placeOf(const std::array<double, 3>& eye) const noexcept;
    [[nodiscard]] float cell() const noexcept;

    /// Its passes, when the map is made again.
    result::Status addPasses();
    result::Status write(mrhiPassId upload);
    result::Status record(const Pipelines& pipelines);

    /// The frame ended: what it made is held only when it was submitted.
    void ended(bool submitted) noexcept;
    /// How many times the map was made.
    [[nodiscard]] std::uint64_t times() const noexcept;

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    const PassTimer* timer_ = nullptr;
    /// One pass over the map: into which texture, from which, and the
    /// draw's first instance.
    struct Step {
        mrhiPassId pass{};
        mrhiResourceId from{};
        std::uint32_t instance = 0;
        bool begins = false;
    };

    void destroy() noexcept;
    result::Status make(const LandMap& map);

    mrhiDevice* native_ = nullptr;
    /// The heights' texture, and the two the ways are doubled between.
    mrhiTextureId heights_{};
    std::array<mrhiTextureId, 2> reaches_{};
    /// What the textures are of; whether the heights are laid; the sun the
    /// map was made for, none before; and which texture holds it.
    LandMap map_;
    bool laid_ = false;
    std::array<float, 3> sun_{0, 0, 0};
    std::size_t holds_ = 0;

    bool enabled_ = false;
    bool lays_ = false;
    bool makes_ = false;
    std::array<float, 3> nextSun_{0, 0, 0};
    std::size_t nextHolds_ = 0;
    std::array<float, 4> block_{};
    mrhiResourceId blockResource_{};
    mrhiResourceId groundsResource_{};
    mrhiResourceId heightsResource_{};
    std::array<mrhiResourceId, 2> reachesResources_{};
    std::vector<mrhiResourceId> sources_;
    mrhiPassId laying_{};
    std::vector<Step> steps_;
    std::uint64_t times_ = 0;
};

} // namespace rawframe::render_scene_gpu
