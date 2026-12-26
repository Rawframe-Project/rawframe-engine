#pragma once

// What the visible places of a view ask of the sun's shadow maps, found on the
// device from the view's depth: over each map a grid of how far from the sun the
// farthest place is that looks there. What casts into a map is chosen by it
// (stands.h), so nothing is drawn whose shadow nobody can see: not the wood over
// a tunnel, nor the trees behind a hill.

#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::cover_gpu {

/// A view and its sun's maps, matrices column by column.
struct AskingView {
    /// From the view's clip space to the World about the eye.
    std::array<float, 16> toPoint{};
    /// From there to each map's clip space, one toward the sun.
    std::array<std::array<float, 16>, 4> maps{};
    std::uint32_t count = 0;
    std::array<float, 3> forward{};
    /// How far ahead each map ends, and shadows do.
    std::array<float, 4> ends{};
    float distance = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

/// A box about the eye that something stands in which the view's depth does not
/// hold and which asks a map: glass, water, or lit particles.
struct AskingBox {
    std::size_t map = 0;
    std::array<float, 3> least{};
    std::array<float, 3> most{};
};

/// The words of a map's grid, and of all maps'.
inline constexpr std::uint32_t kGridWords = 1092;
inline constexpr std::uint32_t kGridsWords = 4 * kGridWords;

/// The grids of `view` with what `boxes` ask in them, and nothing else.
[[nodiscard]] std::vector<std::uint32_t> gridsOf(const AskingView& view, std::span<const AskingBox> boxes);

class Asked {
public:
    /// On `device`, which must be ready and must outlive this.
    [[nodiscard]] static result::Result<std::unique_ptr<Asked>> create(render::Device& device);

    Asked(const Asked&) = delete;
    Asked& operator=(const Asked&) = delete;
    ~Asked();

    /// Joins the open frame where `view` has maps and the pipeline is made (asked
    /// for here the first time).
    result::Status declare(const AskingView& view, std::span<const AskingBox> boxes);
    /// Another view asks the same maps in the same frame, as a mirror's does: its
    /// eye and `maps`' places are its own, the grids are the first one's. Nothing
    /// where the frame does not ask.
    result::Status declareBeside(const AskingView& view);
    /// The bytes a frame uploads in which so many views ask.
    [[nodiscard]] static std::uint64_t uploads(std::size_t views) noexcept;
    /// Its passes added, after those that wrote `depths`, one of each view in the
    /// order they were declared: an upload, and each one's asking.
    result::Status addPasses(render::Frame& frame, std::span<const std::uint64_t> depths);
    /// Its passes recorded, in the order they were added.
    result::Status record();

    /// Whether the open frame asks, and whether it goes without only because the
    /// pipeline is still being made.
    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] bool waiting() const noexcept;
    /// The open frame's grids.
    [[nodiscard]] std::uint64_t grids() const noexcept;

    struct State;

private:
    explicit Asked(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::cover_gpu
