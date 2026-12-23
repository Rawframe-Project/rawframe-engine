#pragma once

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A reflection probe as the lit pass reads it (std430): its
/// box's middle relative to the eye and its cube of the atlas, below nought
/// for none this frame; its half sides, with one where its picture's light
/// is known; its turn; its light's scale; and the irradiance over π its
/// picture gives, as the frame's block has the sky's.
struct ProbeBlock {
    std::array<float, 4> place{};
    std::array<float, 4> extent{};
    std::array<float, 4> turn{0, 0, 0, 1};
    std::array<float, 4> light{};
    std::array<std::array<float, 4>, 9> irradiance{};
};
static_assert(sizeof(ProbeBlock) == 208, "the lit shader reads a probe as 208 bytes");

/// The reflection probes' pictures as the lit pass samples them: one cube
/// array kept from frame to frame, each cube's mips the light as ever rougher
/// surfaces reflect it, and beside it the irradiance of each, which lights
/// what the box holds. The pictures of the probes nearest the eye have a cube
/// each, drawn a few a frame and kept while no nearer one needs it. A probe
/// whose picture has none is lit all the same, and reflects the irradiance.
/// One whose picture is not there yet is passed over.
class ProbeAtlas {
public:
    /// A face's side in texels, its mips, and the cubes.
    static constexpr std::uint32_t kSide = 128;
    static constexpr std::uint32_t kLevels = 8;
    static constexpr std::uint32_t kCubes = 16;
    /// The pictures drawn into cubes in one frame, at most.
    static constexpr std::size_t kMostFills = 2;
    /// The pictures whose irradiance is kept while no probe in view has them.
    static constexpr std::size_t kMostLearned = 256;

    explicit ProbeAtlas(mrhiDevice* native) noexcept;
    ProbeAtlas(const ProbeAtlas&) = delete;
    ProbeAtlas& operator=(const ProbeAtlas&) = delete;
    ~ProbeAtlas();

    /// The cube array made.
    result::Status make();

    /// Whether the irradiance of `picture` is known, and taken from
    /// `texture`, an environment.
    [[nodiscard]] bool knows(std::uint64_t picture) const noexcept;
    void learn(std::uint64_t picture, const texture::Texture& texture);
    /// The pictures known of `frame`'s probes that are to have a cube and
    /// have none, so `textures` must hold them.
    [[nodiscard]] std::vector<std::uint64_t> lacks(const render_scene::SceneFrame& frame) const;

    /// Joins the open frame: the atlas imported; when `made`, its pipeline is
    /// made, the pictures of the nearest probes given cubes, the new ones to
    /// be drawn from `textures`; its blocks declared, and what the upload
    /// pass writes added to `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const render::DeviceTextures& textures,
                           std::vector<mrhiAccess>& writes);

    /// The atlas joined to the open frame, none for a frame without
    /// probes; its probes' blocks, and how many it draws.
    [[nodiscard]] mrhiResourceId atlas() const noexcept;
    [[nodiscard]] mrhiResourceId blocks() const noexcept;
    [[nodiscard]] std::uint64_t blockBytes() const noexcept;
    /// The rooms `air` lies in given to it: the boxes of `frame`'s probes, in
    /// their order, their air lit as their pictures are on the mean, of
    /// which it gives `albedo` on. None for a frame without air.
    void
    giveRooms(render::AirBlock& air, const render_scene::SceneFrame& frame, const std::array<float, 3>& albedo) const;
    /// The rooms `light` falls in given to it: the boxes of `frame`'s probes
    /// whose light is known, in their order, as a surface in them takes it.
    void giveRooms(particles_gpu::LightBlock& light, const render_scene::SceneFrame& frame) const;
    [[nodiscard]] std::size_t drawn() const noexcept;

    /// Its passes: each new picture drawn into its cube's faces and mips.
    result::Status addPasses();

    /// Its write, in the upload pass.
    result::Status write(mrhiPassId upload);

    /// Its passes recorded.
    result::Status record(const Pipelines& pipelines);

    /// The frame ended: a cube drawn this frame holds its picture only
    /// when the frame was submitted.
    void ended(bool submitted) noexcept;

private:
    struct Cube {
        std::uint64_t picture = 0;
        /// The frame it was last drawn in.
        std::uint64_t used = 0;
    };
    struct Fill {
        std::uint32_t cube = 0;
        mrhiResourceId source{};
        std::array<mrhiPassId, std::size_t{6} * kLevels> passes{};
    };

    /// The pictures of the probes nearest the eye, as many as there are cubes.
    [[nodiscard]] std::vector<std::uint64_t> nearest(const render_scene::SceneFrame& frame) const;

    mrhiDevice* native_ = nullptr;
    mrhiTextureId texture_{};
    mrhiResourceId atlas_{};
    std::array<Cube, kCubes> cubes_{};
    std::map<std::uint64_t, std::array<std::array<float, 4>, 9>> learned_;
    std::vector<Fill> fills_;
    std::vector<ProbeBlock> blocks_;
    mrhiResourceId blocksResource_{};
    std::size_t drawn_ = 0;
    std::uint64_t frame_ = 0;
};

} // namespace rawframe::render_scene_gpu
