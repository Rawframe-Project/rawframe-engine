#pragma once

// The particles' shader, its pipelines and the billows' noise on one device,
// made once and shared by every view that draws into a picture of one format.

#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render/device.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <string_view>

namespace rawframe::particles_gpu {

/// Maul RHI's refusal, named.
std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome);

/// A pipeline asked of the device: the request's key until it is answered,
/// and whether it was asked for and made.
struct Asked {
    std::uint64_t request = 0;
    bool asked = false;
    bool made = false;
};

/// The passes that draw the lit bodies as the sun sees them: where each begins and
/// ends, and how thick it is from its end nearest the sun on.
constexpr std::size_t kSunPasses = 2;

/// The cells of the billows' noise a side, and those its shader fills at once.
constexpr std::uint32_t kBillowsSide = 64;
constexpr std::uint32_t kBillowsGroup = 4;

/// The drawing's shader and pipelines on one device, for one picture's
/// format: made once and shared by every view drawing into a picture of it,
/// so the device compiles them once.
struct Programs {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    Target target = Target::Light;
    /// The shader, and the particles' and the ribbons' pipelines by blend.
    mrhiShaderId shader{};
    bool made = false;
    std::array<mrhiGraphicsPipelineId, kBlends> particles{};
    std::array<mrhiGraphicsPipelineId, kBlends> ribbons{};
    std::array<Asked, kBlends> particlesAsked{};
    std::array<Asked, kBlends> ribbonsAsked{};
    /// The noise smoke wears away by, and what fills it, once: made for the
    /// first frame that draws any that wears. A frame that draws none binds
    /// `noBillows`, one cell nothing reads.
    mrhiShaderId billowsShader{};
    mrhiComputePipelineId billowsPipeline{};
    Asked billowsAsked{};
    mrhiTextureId billows{};
    mrhiTextureId noBillows{};
    mrhiSamplerId billowsSampler{};
    /// What draws where the lit bodies begin and end, and how thick they are
    /// between.
    mrhiGraphicsPipelineId ends{};
    Asked endsAsked{};
    mrhiGraphicsPipelineId thickness{};
    Asked thicknessAsked{};
    /// What puts a lit body's particles together, and lays them down.
    mrhiGraphicsPipelineId weighing{};
    Asked weighingAsked{};
    mrhiGraphicsPipelineId putting{};
    Asked puttingAsked{};
    /// The same where those that are large are in a picture of half the side.
    mrhiGraphicsPipelineId weighingHalf{};
    Asked weighingHalfAsked{};
    mrhiGraphicsPipelineId puttingHalf{};
    Asked puttingHalfAsked{};
    /// What draws the lit bodies as the sun sees them.
    std::array<mrhiGraphicsPipelineId, kSunPasses> sun{};
    std::array<Asked, kSunPasses> sunAsked{};
    bool billowsFilled = false;

    Programs() = default;
    Programs(const Programs&) = delete;
    Programs& operator=(const Programs&) = delete;

    ~Programs();

    /// The picture's format.
    [[nodiscard]] mrhiFormat format() const noexcept {
        return target == Target::Light ? mrhi_formatRgba16Float : mrhi_formatRgba8UnormSrgb;
    }

    result::Status makeShader();

    /// A noise's texture, `side` cells a side.
    result::Status makeNoise(std::uint32_t side, mrhiTextureUsage usage, mrhiTextureId& noise);

    result::Status makeBillows();

    /// Whether what wears can be drawn, asked for the first time one is.
    result::Result<bool> wears();

    /// The particles' or the ribbons' pipeline for `blend` asked for:
    /// premultiplied, over what is behind, its coverage hiding it; added to
    /// it; or multiplying it; the last two leaving its alpha as it was.
    result::Status askDrawing(Blend blend, bool ribbon);

    /// A pipeline that draws the lit particles into a picture their light
    /// reads, their texels put together by `blend`.
    result::Status askInto(std::string_view label,
                           std::string_view vertex,
                           std::string_view fragment,
                           mrhiBlendOperation blend,
                           mrhiGraphicsPipelineId& into,
                           Asked& asked);

    /// Those that tell where the lit bodies begin and end and how thick they are
    /// between, draw them as the sun sees them, and put each body together.
    result::Status askLight();

    /// Whether a pipeline asked for is made, looking for its answer.
    result::Result<bool> answered(Asked& asked);

    /// Which of the pipelines are made.
    struct Made {
        std::array<bool, kBlends> particles{};
        std::array<bool, kBlends> ribbons{};
        /// All that lit ones need.
        bool light = false;
    };

    /// The pipelines of the blends `wanted`, asked for the first time one is,
    /// and which of all are made. A scene's first particles ask for the
    /// light's too, lit or not, so the first lit ones seldom wait for them.
    result::Result<Made> ready(const std::array<bool, kBlends>& wanted);
};

} // namespace rawframe::particles_gpu
