#pragma once

// A cover's clumps grown on the device: a frame's plan (plan.h) turned, a
// cell at a time, into the instances a model's draw reads, and into the
// arguments of an indexed draw for each of the plan's ranges. Nothing is
// kept from frame to frame: a cut to another camera is whole at once.
//
// The host names the open frame's resources as `render::requestKey` names
// ids, so Maul RHI stays behind the rendering cluster's sources.

#include "rawframe/cover_gpu/plan.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace rawframe::cover_gpu {

/// The bytes of a clump's instance, as the scene's models are placed: the
/// model's rows relative to the eye, the color, the model's rows the frame before (the same: a clump stands), its
/// material's place among the frame's, and the wind at its foot along x and z, now and the frame before.
inline constexpr std::uint32_t kInstanceBytes = 132;

/// The bytes of a range's arguments: the indices, the instances, the first
/// index, the base vertex, and the first instance, always nought.
inline constexpr std::uint32_t kArgumentBytes = 20;

/// A ground's textures in the open frame (terrain::Pictures'), nought for a
/// weights texture it has not; the height and the first weights always.
struct GroundTextures {
    std::uint64_t height = 0;
    std::array<std::uint64_t, 4> weights{};
};

/// The part of its buffer's indices a range draws, and the vertex added to each;
/// none leaves it out.
struct Indices {
    std::uint32_t count = 0;
    std::uint32_t first = 0;
    std::uint32_t vertex = 0;
};

/// The bytes a frame uploads to grow `plan`.
[[nodiscard]] std::uint64_t uploadedBy(const Plan& plan) noexcept;

class Covers {
public:
    /// On `device`, which must be ready and must outlive this.
    [[nodiscard]] static result::Result<std::unique_ptr<Covers>> create(render::Device& device);

    Covers(const Covers&) = delete;
    Covers& operator=(const Covers&) = delete;
    ~Covers();

    /// Joins the open frame where `plan` grows anything on a ground that is
    /// `usable`, by the plan's grounds, and the pipelines are made (asked for
    /// here the first time): its buffers declared. `indices` are the plan's
    /// ranges'.
    result::Status declare(const Plan& plan, std::span<const Indices> indices, std::span<const std::uint8_t> usable);

    /// Its passes added, where it joined: an upload, the growing, and the
    /// draws held to their room. `grounds` are the plan's; the pass writing
    /// their textures was added before, as was the one writing `air`'s rows.
    result::Status addPasses(render::Frame& frame, std::span<const GroundTextures> grounds, const Air& air = {});

    /// Its passes recorded, in the order they were added.
    result::Status record();

    /// Whether the open frame grows any.
    [[nodiscard]] bool enabled() const noexcept;

    /// Whether the open frame goes without only because the pipelines are
    /// still being made.
    [[nodiscard]] bool waiting() const noexcept;

    /// The open frame's instances and arguments, for the draws' pass to
    /// declare, read as vertices and as an indirect draw's: range `n` draws
    /// from instance `Range::first`, by the arguments at `n` times
    /// `kArgumentBytes`.
    [[nodiscard]] std::uint64_t instances() const noexcept;
    [[nodiscard]] std::uint64_t arguments() const noexcept;

    struct State;

private:
    explicit Covers(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::cover_gpu
