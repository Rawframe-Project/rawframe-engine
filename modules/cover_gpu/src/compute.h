#pragma once

// What the passes that place plants share: Maul RHI's refusals named, the
// open frame's buffers declared and bound, and a shader's pipelines asked
// for once.

#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <maul-rhi/shader.h>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::cover_gpu {

/// The stride between uniform blocks: no device asks uniform offsets
/// aligned past 256 bytes (Vulkan's and WebGPU's bound).
inline constexpr std::uint64_t kBlockStride = 256;

/// Maul RHI's refusal, named.
[[nodiscard]] std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome);

[[nodiscard]] mrhiResourceId resourceOf(std::uint64_t key) noexcept;

[[nodiscard]] mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept;

[[nodiscard]] mrhiBinding
bufferAt(std::uint32_t slot, mrhiResourceId resource, std::uint64_t offset, std::uint64_t bytes) noexcept;

[[nodiscard]] result::Status declareBuffer(mrhiDevice* native, std::uint64_t bytes, mrhiResourceId& made);

/// Adds a pass by this name to the frame, timed.
[[nodiscard]] result::Status addPass(mrhiDevice* native,
                                     render::Frame& frame,
                                     std::string_view name,
                                     std::span<const mrhiAccess> accesses,
                                     bool transfer,
                                     mrhiPassId& made);

/// A shader's compute pipelines, one an entry, asked for when they are
/// first wanted.
class Pipelines {
public:
    /// `container` and `entries` outlive this, as does `device`.
    Pipelines(render::Device& device,
              std::span<const std::uint8_t> container,
              std::span<const std::string_view> entries) noexcept;
    Pipelines(const Pipelines&) = delete;
    Pipelines& operator=(const Pipelines&) = delete;
    ~Pipelines();

    /// Whether all are made, looking for their answers.
    [[nodiscard]] result::Result<bool> ready();
    /// The pipeline of the entry at this place.
    [[nodiscard]] mrhiComputePipelineId of(std::size_t entry) const noexcept;

private:
    /// A pipeline and the request that answers whether it is made.
    struct Asked {
        mrhiComputePipelineId pipeline{};
        std::uint64_t request = 0;
        bool made = false;
    };

    result::Status ask();

    render::Device* device_ = nullptr;
    std::span<const std::uint8_t> container_;
    std::span<const std::string_view> entries_;
    mrhiShaderId shader_{};
    std::vector<Asked> asked_;
};

} // namespace rawframe::cover_gpu
