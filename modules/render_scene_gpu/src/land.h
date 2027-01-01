#pragma once

#include "pipelines.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <optional>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A terrain as the map's shader reads it (std430, `land.slang`): its first
/// sample's place and height, in meters from the map's corner and base; how
/// far apart its samples are, how many there are each way, and one where it
/// has holes.
struct LandGround {
    std::array<float, 4> place{};
    std::array<float, 4> samples{};

    friend bool operator==(const LandGround&, const LandGround&) = default;
};
static_assert(sizeof(LandGround) == 32, "the land's shader reads a terrain as 32 bytes");

/// How the terrains of a frame lie on the map: the map's corner in the
/// World, whose height is the map's base; the meters between two texels and
/// how many there are each way; and each terrain, with its heights' texture
/// and its holes', nought for one without.
struct LandMap {
    std::array<double, 3> corner{0, 0, 0};
    float cell = 0;
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    std::vector<LandGround> grounds;
    std::vector<std::uint64_t> heights;
    std::vector<std::uint64_t> holes;
    /// Terrains past the most a map holds.
    std::size_t leftOut = 0;

    friend bool operator==(const LandMap&, const LandMap&) = default;
};

/// The map over all of `grounds`, as fine as the finest of them where that many
/// texels are enough, and those of them that cast, the finest last; no texels
/// where none casts.
[[nodiscard]] LandMap landMapOf(const std::vector<render_scene::SceneGround>& grounds);

/// The land's shadow past the cascades: for each place of the terrains the
/// height below which the land toward the sun hides it, in a map kept from
/// frame to frame. It is made again when the terrains change or the sun has
/// moved by a thirtieth of its width. While the heights of changed terrains are
/// on their way the map before is shown.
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
    /// shadows and does not stand overhead.
    [[nodiscard]] static bool wanted(const render_scene::SceneFrame& frame) noexcept;
    /// How much of the sun's disc stands over the horizon: under it none of
    /// its light reaches the land.
    [[nodiscard]] static float discOf(const render_scene::SceneFrame& frame) noexcept;
    /// The textures it needs to lay `frame`'s terrains, none when it holds
    /// them.
    [[nodiscard]] std::vector<std::uint64_t> needs(const render_scene::SceneFrame& frame);

    /// Joins the open frame when it is wanted and `made`, its pipelines are
    /// made: the map declared, and what the upload pass writes added to
    /// `writes`. Until every changed terrain's textures are held it shows the
    /// map before; a terrain whose textures are refused is left out.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const render::DeviceTextures& textures,
                           std::vector<mrhiAccess>& writes);

    /// Whether the open frame has the map, and it.
    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] mrhiResourceId map() const noexcept;
    /// The land's heights in it.
    [[nodiscard]] mrhiResourceId heights() const noexcept;
    /// Where `eye` is on the map in texels, the texels a meter, and its
    /// height over the map's base; and the meters between two texels.
    [[nodiscard]] std::array<float, 4> placeOf(const std::array<double, 3>& eye) const noexcept;
    [[nodiscard]] float cell() const noexcept;
    /// Says to the particles' `light` where `frame`'s eye is on the map, once the
    /// open frame has it.
    void shade(particles_gpu::LightBlock& light, const render_scene::SceneFrame& frame) const noexcept;
    /// The map and the heights as the particles take them.
    [[nodiscard]] std::optional<particles_gpu::LandMaps> forParticles() const noexcept;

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

    /// A map on the device: what it is of; the heights' texture, and the two
    /// the ways are doubled between; the sun it was made for, none before; and
    /// which texture holds it.
    struct Held {
        LandMap map;
        mrhiTextureId heights{};
        std::array<mrhiTextureId, 2> reaches{};
        std::array<float, 3> sun{0, 0, 0};
        std::size_t holds = 0;
    };

    void destroy(Held& held) noexcept;
    result::Status make(LandMap map);
    /// The open frame's: the one coming, on the frame that lays it.
    [[nodiscard]] const Held& held() const noexcept {
        return lays_ ? coming_ : shown_;
    }

    mrhiDevice* native_ = nullptr;
    Held shown_;
    Held coming_;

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
    /// A terrain laid: its place in the map, its heights, and its holes.
    struct Source {
        std::uint32_t ground = 0;
        mrhiResourceId heights{};
        mrhiResourceId holes{};
    };
    std::vector<Source> sources_;
    mrhiPassId laying_{};
    std::vector<Step> steps_;
    std::uint64_t times_ = 0;
};

/// The sun's shadow maps as a shader asks them for a place nothing is drawn at (std140,
/// `sun_reach.slang`): its cascades, their far ends, how they are laid out and the eye's
/// forward; where the eye is on the land's map, and the sun's width with the meters
/// between the map's texels, nought for no map.
struct SunMapsBlock {
    std::array<Matrix4, 4> cascades{};
    std::array<float, 4> cascadeFar{};
    std::array<float, 4> shadow{};
    std::array<float, 4> forward{};
    std::array<float, 4> eye{};
    std::array<float, 4> land{};
};
static_assert(sizeof(SunMapsBlock) == 336, "the shaders read the sun's maps as 336 bytes");

[[nodiscard]] SunMapsBlock
sunMapsOf(const render_scene::SceneFrame& frame, const FrameBlock& block, const LandShadow& land) noexcept;

} // namespace rawframe::render_scene_gpu
