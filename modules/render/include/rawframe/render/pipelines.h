#pragma once

// A pipeline asked of the device, for the rendering cluster only.

#include "rawframe/render/device.h"

#include <cstdint>

struct mrhiComputePipelineDef;
struct mrhiComputePipelineId;
struct mrhiGraphicsPipelineDef;
struct mrhiGraphicsPipelineId;
struct mrhiRequestId;

namespace rawframe::render {

/// As Maul RHI's creation, whose result this is, and answered as its is
/// (`Device::answer`), but compiled beside the frames where the device has
/// workers for it (`DeviceSettings::builders`), whatever `def` says of its
/// build.
[[nodiscard]] std::int32_t createPipeline(Device& device,
                                          const mrhiGraphicsPipelineDef& def,
                                          mrhiGraphicsPipelineId& pipeline,
                                          mrhiRequestId& request);
[[nodiscard]] std::int32_t createPipeline(Device& device,
                                          const mrhiComputePipelineDef& def,
                                          mrhiComputePipelineId& pipeline,
                                          mrhiRequestId& request);

} // namespace rawframe::render
