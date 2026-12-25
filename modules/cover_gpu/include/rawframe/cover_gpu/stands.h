#pragma once

// The plants of a frame's stands chosen on the device: a plan
// (stand_plan.h) turned, a plant at a time, into the instances a model's
// draw reads, and into the arguments of an indexed draw for each of the
// plan's ranges. A stand's plants are kept on the device, sixteen bytes
// each, for as long as it is shown; nothing else is, so a cut to another
// camera is whole at once.

#include "rawframe/cover_gpu/covers.h"
#include "rawframe/cover_gpu/stand_plan.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/uploads.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::cover_gpu {

/// The bytes a frame uploads to choose from `plan`, but for the plants.
[[nodiscard]] std::uint64_t uploadedBy(const StandPlan& plan) noexcept;

/// A view of a plan that is one of the maps visible places ask (asked.h), by its
/// place among them: its plants are chosen once the asking is done.
struct AskedMap {
    std::uint32_t view = 0;
    std::uint32_t map = 0;
    /// How far beside itself a place asks, in meters.
    float beside = 0;
    /// The World about the eye to the map's clip space, column by column.
    std::array<float, 16> toMap{};
};

class Stands {
public:
    /// On `device`, which must be ready and must outlive this.
    [[nodiscard]] static result::Result<std::unique_ptr<Stands>> create(render::Device& device);

    Stands(const Stands&) = delete;
    Stands& operator=(const Stands&) = delete;
    ~Stands();

    /// Whether all of a stand's plants are on the device: only such a one
    /// may have any in a plan.
    [[nodiscard]] bool whole(const stand::Packed& stand) const noexcept;

    /// Keeps the plants of the `shown` on the device, letting go of others:
    /// what `share` has room for is written by the frame about to be
    /// declared, the rest by later ones.
    result::Status hold(std::span<const std::shared_ptr<const stand::Packed>> shown, render::UploadShare& share);

    /// Joins the open frame where `plan`, of the stands `hold` was given,
    /// draws any or a stand's plants are to be written, and the pipelines
    /// are made (asked for here the first time): its buffers declared.
    /// `indices` are the plan's ranges'; the plants of the views `asked` has are
    /// chosen by `addAsked`'s pass.
    result::Status
    declare(const StandPlan& plan, std::span<const Indices> indices, std::span<const AskedMap> asked = {});

    /// Its passes added, where it joined: an upload and the choosing. The
    /// pass writing `air`'s rows was added before.
    result::Status addPasses(render::Frame& frame, const Air& air = {});

    /// The asked views' choosing added, where it joined and has any: after the
    /// asking, whose `grids` it reads, and before those views are drawn.
    result::Status addAsked(render::Frame& frame, std::uint64_t grids);

    /// Its passes recorded, in the order they were added, and then the asked
    /// views' choosing.
    result::Status record();
    result::Status recordAsked();

    /// The frame ended: what it wrote counts only if it was submitted.
    void ended(bool submitted) noexcept;

    /// Whether the open frame chooses any.
    [[nodiscard]] bool enabled() const noexcept;

    /// Whether the open frame goes without only because the pipeline is
    /// still being made.
    [[nodiscard]] bool waiting() const noexcept;

    /// The open frame's instances and arguments, as `Covers` gives its own.
    [[nodiscard]] std::uint64_t instances() const noexcept;
    [[nodiscard]] std::uint64_t arguments() const noexcept;

    struct State;

private:
    explicit Stands(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::cover_gpu
