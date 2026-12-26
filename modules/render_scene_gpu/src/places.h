#pragma once

#include "blocks.h"
#include "pipelines.h"
#include "probes.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A light volume as one frame lights it, as places.slang reads it (std140).
struct PlacingBlock {
    std::array<float, 4> turn{0, 0, 0, 1};
    std::array<float, 4> extent{};
    std::array<float, 4> walls{-1, 0, 0, 0};
    std::array<float, 4> sky{};
    std::array<float, 4> ground{};
    std::array<float, 4> above{};
    std::array<float, 4> below{};
    std::array<float, 4> land{};
    std::array<float, 4> landInSun{};
    std::array<float, 4> toSun{};
    std::array<std::uint32_t, 4> what{};
    std::array<std::uint32_t, 4> count{};
    /// What comes from the rooms round this one: the first two ways of its
    /// first point behind the places' light, in sixteen bytes, its points, and
    /// the axis they lie along.
    std::array<std::uint32_t, 4> round{};
    std::array<std::array<float, 4>, light_volume::kWays / 4> shares{};
    std::array<std::array<float, 4>, 16> skyline{};
};
static_assert(sizeof(PlacingBlock) == 752, "the places' shader reads a volume as 752 bytes");

/// The rooms lit by place: what each place of their light volumes sees, kept
/// on the device while a frame shows them, and each frame the light it makes
/// of the sky as it is, written behind the probes' blocks, where the lit pass
/// reads both. A room's light is as without its volume until what its places
/// see is there.
class DevicePlaces {
public:
    /// The bytes one place's light takes behind the blocks.
    static constexpr std::uint64_t kLitBytes = 128;

    explicit DevicePlaces(mrhiDevice* native) noexcept;
    DevicePlaces(const DevicePlaces&) = delete;
    DevicePlaces& operator=(const DevicePlaces&) = delete;
    ~DevicePlaces();

    /// Keeps what the places of `frame`'s rooms see, uploading what `share`
    /// has room for.
    result::Status hold(const render_scene::SceneFrame& frame, render::UploadShare& share);
    /// Whether a room of the frame still waits for some of it.
    [[nodiscard]] bool waits() const noexcept {
        return waits_;
    }
    /// Joins the open frame, once `made`: tells `blocks`, the frame's probes
    /// in their order, which rooms are lit by place and from where on, their
    /// light `before` bytes behind the first block, and
    /// gives a room of no probe the light it has on the mean. Adds what the
    /// upload pass writes to `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const FrameBlock& view,
                           std::span<ProbeBlock> blocks,
                           std::uint64_t before,
                           std::vector<mrhiAccess>& writes);
    /// The bytes its light and what comes from the rooms round each take behind
    /// the blocks, and the rooms it lights.
    [[nodiscard]] std::uint64_t litBytes() const noexcept;
    [[nodiscard]] std::size_t rooms() const noexcept;

    /// Its pass, reading the sky's picture and the probes' and writing into
    /// `blocks`, the probes' buffer.
    result::Status addPass(mrhiResourceId environment, mrhiResourceId pictures, mrhiResourceId blocks);
    result::Status write(mrhiPassId upload);
    result::Status record(const Pipelines& pipelines, std::uint64_t blockBytes);
    /// The frame ended: what it uploaded is there only when it was submitted.
    void ended(bool submitted) noexcept;

private:
    /// What a volume's places see on the device: how many of its bytes are
    /// there, up to which the open frame writes, and how open the places are
    /// each way on the mean.
    struct Held {
        std::shared_ptr<const light_volume::Volume> source;
        std::vector<std::uint32_t> words;
        std::array<float, light_volume::kWays> open{};
        mrhiBufferId buffer{};
        mrhiResourceId resource{};
        std::uint64_t bytes = 0;
        std::uint64_t written = 0;
        std::uint64_t writing = 0;
        bool shown = false;
    };

    /// What comes to a point of a room from the rooms it stands in, by the
    /// room's own ways: their pictures' light, and what they leave to the sky.
    using Around = std::array<std::array<float, 4>, light_volume::kWays>;
    struct Turns;
    /// That for the room `at` of the frame's, whose rooms stand along `axes`, at
    /// even points from one end of its longest side to the other: each stands for
    /// its stretch of the box, shared out as `light_volume::Sharing` does, and
    /// the places of a room that stand round the point say how much it lets
    /// through, as they say it to a surface there.
    [[nodiscard]] std::vector<Around> aroundOf(const render_scene::SceneFrame& frame,
                                               std::span<const ProbeBlock> blocks,
                                               std::span<const std::array<light_volume::Vector3, 3>> axes,
                                               std::size_t at,
                                               Turns& turns) const;

    mrhiDevice* native_ = nullptr;
    bool waits_ = false;
    std::map<const light_volume::Volume*, Held> held_;
    /// The open frame's rooms: each one's volume and its places.
    struct Room {
        const light_volume::Volume* volume = nullptr;
        std::uint32_t places = 0;
    };
    std::vector<Room> rooms_;
    std::vector<std::uint8_t> placings_;
    /// Each way of each point of the rooms, in halves.
    std::vector<std::array<std::uint32_t, 2>> around_;
    std::uint64_t lit_ = 0;
    /// Where those begin in the probes' buffer.
    std::uint64_t aroundBegins_ = 0;
    mrhiResourceId placingsResource_{};
    mrhiResourceId environment_{};
    mrhiResourceId pictures_{};
    mrhiResourceId blocks_{};
    mrhiPassId pass_{};
};

/// What lighting `frame`'s rooms by place writes each frame at most, besides
/// what their places see, which waits for room.
[[nodiscard]] std::uint64_t placedBytesOf(const render_scene::SceneFrame& frame) noexcept;

} // namespace rawframe::render_scene_gpu
