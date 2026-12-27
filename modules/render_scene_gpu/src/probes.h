#pragma once

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"
#include "windows.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <span>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A reflection probe as the lit pass reads it (std430): its
/// box's middle relative to the eye and its cube of the atlas, below nought
/// for none this frame; its half sides, with one where its picture's light
/// is known; its turn; its light's scale, what its cube's alpha is told in, and one
/// where it has windows; the irradiance over π its picture gives, as the frame's block has the
/// sky's, and last how much of it is the picture's own; and, where it is lit by place,
/// the half sides of the box its places stand in and what their light is told
/// in, how many there are along each axis, and where their light begins, in
/// sixteen bytes.
struct ProbeBlock {
    std::array<float, 4> place{};
    std::array<float, 4> extent{};
    std::array<float, 4> turn{0, 0, 0, 1};
    std::array<float, 4> light{};
    std::array<std::array<float, 4>, 9> irradiance{};
    std::array<float, 4> within{};
    std::array<std::uint32_t, 4> places{};
    /// What its picture's windows show (`pastWindows`): the light of the rooms
    /// about it, and the share where none stands.
    std::array<float, 4> windows{};
    /// All that comes in by them on the mean, the sky's light and the land's too.
    std::array<float, 4> through{};
};
static_assert(sizeof(ProbeBlock) == 272, "the lit shader reads a probe as 272 bytes");

/// The reflection probes' pictures as the lit pass samples them: one cube
/// array kept from frame to frame, each cube's mips the light as ever rougher
/// surfaces reflect it, and beside it the irradiance of each, which lights
/// what the box holds. The pictures of the probes nearest the eye have a cube
/// each, drawn a few a frame and kept while no nearer one needs it. A probe
/// whose picture has none is lit all the same, and reflects the irradiance.
/// One whose picture is not there yet is passed over, but one that changes its
/// picture goes on showing the last until the new one is there as that was.
class ProbeAtlas {
public:
    /// A face's side in texels, its mips, and the cubes.
    static constexpr std::uint32_t kSide = 128;
    static constexpr std::uint32_t kLevels = 8;
    static constexpr std::uint32_t kCubes = 16;
    /// The pictures drawn into cubes in one frame, at most.
    static constexpr std::size_t kMostFills = 2;
    /// The frames a probe whose picture's light is known goes on showing its last
    /// one for want of a cube of the new.
    static constexpr std::uint32_t kMostWaited = 60;
    /// The cells of rows' windows asked anew in a frame, at most: a train through a
    /// row of twelve rooms has them all anew in a quarter of a second.
    static constexpr std::size_t kMostAsked = 24;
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
    /// be drawn from `textures`.
    /// `sky` has the frame's light, which comes in by their windows.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const render::DeviceTextures& textures,
                           const FrameBlock& sky);
    /// Its probes' blocks in the frame's order, to be told what lights their
    /// rooms by place.
    [[nodiscard]] std::span<ProbeBlock> rooms() noexcept;
    /// How many blocks lie before those of the probes its mirror shows, which
    /// follow the frame's own in the same buffer.
    [[nodiscard]] std::size_t mirrored() const noexcept;

    /// Whether a picture that is there waits for a later frame to be drawn
    /// into its cube.
    [[nodiscard]] bool waits() const noexcept {
        return waits_;
    }
    /// Gives the mirror's probes the light by place of `frame`'s own rooms
    /// that are the same: it is made once and read by both. A room the mirror
    /// alone shows is lit as without its volume.
    void shareRooms(const render_scene::SceneFrame& frame) noexcept;
    /// The blocks' buffer declared, with `behind` more bytes after them for
    /// the places' light, and what the upload pass writes added to `writes`.
    result::Status declareBlocks(std::uint64_t behind, std::vector<mrhiAccess>& writes);

    /// The atlas joined to the open frame, none where no probe of the frame
    /// or of its mirror has a cube in it; its probes' blocks, and how many of
    /// the frame's have one.
    [[nodiscard]] mrhiResourceId atlas() const noexcept;
    [[nodiscard]] mrhiResourceId blocks() const noexcept;
    [[nodiscard]] std::uint64_t blockBytes() const noexcept;
    /// The rooms `air` lies in given to it: the boxes of `frame`'s probes, in
    /// their order, their air lit as their pictures are on the mean, of
    /// which it gives `albedo` on. None for a frame without air.
    void giveRooms(render::AirBlock& air, const render_scene::SceneFrame& frame) const;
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

    /// The probes of `frame`, the declared one or the one its mirror shows,
    /// as the lit shader reads them, never none: each with the cube its
    /// picture has this frame.
    /// What the ways past the windows of `frame`'s probes meet, in their order: of
    /// those longest not asked whole a few cells anew, new ones first.
    std::vector<PastWays> waysOf(const render_scene::SceneFrame& frame, std::span<const ShownPicture> shown);
    std::vector<ProbeBlock> blocksOf(const render_scene::SceneFrame& frame, const FrameBlock& sky);
    [[nodiscard]] bool hasCube(std::uint64_t picture) const noexcept;
    /// What `probe` is drawn with: its own picture, or the last it showed, as
    /// bright as it was, until its own is known, and has a cube where it is to
    /// have one and the last has one.
    [[nodiscard]] ShownPicture shownOf(const render_scene::SceneProbe& probe) const;
    /// The pictures of the probes nearest the eye, as many as there are cubes,
    /// then the last ones that are still shown, where cubes are left for them.
    [[nodiscard]] std::vector<std::uint64_t> nearest(const render_scene::SceneFrame& frame) const;

    mrhiDevice* native_ = nullptr;
    mrhiTextureId texture_{};
    mrhiResourceId atlas_{};
    std::array<Cube, kCubes> cubes_{};
    std::map<std::uint64_t, std::array<std::array<float, 4>, 9>> learned_;
    /// The same pictures in few ways, for what is seen past windows.
    std::map<std::uint64_t, Outlook> outlooks_;
    std::vector<Fill> fills_;
    bool waits_ = false;
    /// The frame's own, then those of the probes its mirror shows.
    std::vector<ProbeBlock> blocks_;
    std::size_t own_ = 0;
    /// Whether one of them has a cube.
    bool read_ = false;
    mrhiResourceId blocksResource_{};
    std::uint64_t behind_ = 0;
    std::size_t drawn_ = 0;
    /// What was to have a cube in the frame declared last.
    std::vector<std::uint64_t> wanted_;
    /// What each probe of the World showed last, by its entity, the mirror's too.
    std::map<std::uint64_t, ShownPicture> shown_;
    /// What the ways past the windows of each such probe meet, by the same entity,
    /// and the frame each was last asked whole in and last drawn.
    struct Asked {
        PastWays ways;
        std::uint64_t whole = 0;
        std::uint64_t drawn = 0;
    };
    std::map<std::uint64_t, Asked> asked_;
    /// How many cells the frame may still ask.
    std::size_t mayAsk_ = 0;
    /// Whether the open frame may take cubes from the atlas.
    bool joined_ = false;
    std::uint64_t frame_ = 0;
};

} // namespace rawframe::render_scene_gpu
