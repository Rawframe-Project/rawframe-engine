#pragma once

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// The overlay's block (std140): the view and projection, unjittered,
/// taking eye-relative places; the target's size in pixels and its
/// inverse; and the share of its alpha a piece keeps behind the scene.
struct OverlayBlock {
    Matrix4 seen{};
    std::array<float, 4> size{};
    std::array<float, 4> behind{};
};
static_assert(sizeof(OverlayBlock) == 96, "the overlay's shader reads its block as 96 bytes");

/// The ground's grid's block (std140): the view and projection
/// unjittered and its inverse, from clip space to the eye-relative World;
/// the eye's X and Z folded into its widest spacing (`groundSpacing`), its
/// height, and whether the grid is drawn; the eye's X and Z as they are,
/// for the axes, the finest spacing and how far it has faded into the
/// next; the target's size in pixels and its inverse.
struct GroundBlock {
    Matrix4 seen{};
    Matrix4 toEye{};
    std::array<float, 4> eye{};
    std::array<float, 4> spacing{};
    std::array<float, 4> size{};
};
static_assert(sizeof(GroundBlock) == 176, "the overlay's shader reads the grid's block as 176 bytes");

/// The eye's height up to which the grid's finest lines are a meter
/// apart; each ten times higher, they are ten times wider apart.
inline constexpr double kGroundFinest = 3;

/// The grid's spacings for an eye `height` above the ground: its finest
/// lines' (a meter, ten, a hundred and so on), how far they have faded
/// into the next ten times wider, nought to one, and the widest it
/// draws, a hundred times the finest, which the eye's place is folded
/// into so every line falls where it would and a float about it holds a
/// pixel's part of a spacing.
struct GroundSpacing {
    double finest = 1;
    double into = 0;
    double widest = 100;
};
[[nodiscard]] GroundSpacing groundSpacing(double height) noexcept;

/// A piece as the overlay's shader reads it (std430): its three points,
/// the first's fourth its width in pixels, nought for a triangle; its
/// color with its alpha.
struct PieceBlock {
    std::array<float, 4> a{};
    std::array<float, 4> b{};
    std::array<float, 4> c{};
    std::array<float, 4> color{};
};
static_assert(sizeof(PieceBlock) == 64, "the overlay's shader reads a piece as 64 bytes");

/// What an editor draws over the frame's finished picture
/// (`SceneFrame::overlay`): its pieces in their order into a target of
/// their own, `kSamples` a pixel where the device takes them, which
/// smooths a triangle's edges; each a share of its alpha where the scene's
/// depth is nearer; the target resolved as its pass ends and blended over
/// the picture, over the ground's grid where the frame asks for it
/// (`SceneFrame::ground`). A frame with neither adds no pass.
class OverlayPass {
public:
    static constexpr std::uint32_t kSamples = 4;

    /// Its target taking `samples` a pixel, as its pipelines do.
    OverlayPass(mrhiDevice* native, std::uint32_t samples) noexcept;

    /// Joins the open frame at `width` by `height`, its pieces seen through
    /// `seen` when `made`, its pipelines are made: its targets and
    /// blocks declared, and what the upload pass writes added to `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const Matrix4& seen,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);

    /// Whether the open frame draws an overlay, and its pieces.
    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] std::size_t drawn() const noexcept;
    /// Whether it draws the ground's grid.
    [[nodiscard]] bool grounded() const noexcept;

    /// Its passes: the pieces, reading the scene's `depth`, and the
    /// overlay and the grid over `picture`.
    result::Status addPasses(mrhiResourceId depth, mrhiResourceId picture);

    /// Its writes, in the upload pass.
    result::Status write(mrhiPassId upload);

    /// Its passes recorded.
    result::Status record(const Pipelines& pipelines);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    std::uint32_t samples_ = 1;
    bool enabled_ = false;
    OverlayBlock block_;
    GroundBlock ground_;
    std::vector<PieceBlock> pieces_;
    mrhiResourceId blockResource_{};
    mrhiResourceId piecesResource_{};
    mrhiResourceId groundResource_{};
    mrhiResourceId sampled_{};
    mrhiResourceId resolved_{};
    mrhiResourceId depth_{};
    mrhiPassId drawPass_{};
    mrhiPassId overPass_{};
};

} // namespace rawframe::render_scene_gpu
