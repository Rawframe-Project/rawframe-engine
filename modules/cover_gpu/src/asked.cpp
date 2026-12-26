#include "rawframe/cover_gpu/asked.h"

#include "compute.h"
#include "generated/ask_container.h"
#include "rawframe/render/uploads.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace rawframe::cover_gpu {

namespace {

constexpr std::array<std::string_view, 1> kEntries = {"ask"};
/// The side of a workgroup, as the shader's entry says.
constexpr std::uint32_t kGroup = 8;

/// The grid's three sizes, as shaders/asks.slang has them.
struct GridSize {
    std::uint32_t side = 0;
    std::uint32_t first = 0;
};
constexpr std::array<GridSize, 3> kSizes = {{{32, 0}, {8, 1024}, {2, 1088}}};
constexpr float kSteps = 65534;

/// `Asking` in shaders/ask.slang (std140).
struct AskingBlock {
    std::array<float, 16> toPoint{};
    std::array<std::array<float, 16>, 4> maps{};
    std::array<float, 4> forward{};
    std::array<float, 4> ends{};
    std::array<float, 4> size{};
};
static_assert(sizeof(AskingBlock) == 368, "the asking's shader reads a view as 368 bytes");

} // namespace

std::vector<std::uint32_t> gridsOf(const AskingView& view, std::span<const AskingBox> boxes) {
    std::vector<std::uint32_t> grids(kGridsWords, 0);
    for (const AskingBox& box : boxes) {
        if (box.map >= view.count) {
            continue;
        }
        const std::array<float, 16>& kMap = view.maps.at(box.map);
        std::array<float, 3> least{};
        std::array<float, 3> most{};
        for (std::size_t row = 0; row < 3; ++row) {
            float middle = kMap[12 + row];
            float half = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const float kAlong = kMap[(axis * 4) + row];
                middle += kAlong * (box.least[axis] + box.most[axis]) / 2;
                half += std::abs(kAlong) * (box.most[axis] - box.least[axis]) / 2;
            }
            least[row] = middle - half;
            most[row] = middle + half;
        }
        const auto kCell = [](float inMap, std::uint32_t side) {
            return static_cast<std::uint32_t>(std::clamp(inMap, 0.0F, 0.99999F) * static_cast<float>(side));
        };
        const auto kFar = 1 + static_cast<std::uint32_t>(std::clamp(1 - least[2], 0.0F, 1.0F) * kSteps);
        for (const GridSize& kSize : kSizes) {
            for (std::uint32_t y = kCell(0.5F - (most[1] / 2), kSize.side);
                 y <= kCell(0.5F - (least[1] / 2), kSize.side);
                 ++y) {
                for (std::uint32_t x = kCell((least[0] / 2) + 0.5F, kSize.side);
                     x <= kCell((most[0] / 2) + 0.5F, kSize.side);
                     ++x) {
                    std::uint32_t& asked = grids[(box.map * kGridWords) + kSize.first + (y * kSize.side) + x];
                    asked = std::max(asked, kFar);
                }
            }
        }
    }
    return grids;
}

struct Asked::State {
    mrhiDevice* native = nullptr;
    Pipelines pipelines;
    bool enabled = false;
    bool waiting = false;
    /// A view that asks, and its pass.
    struct Asker {
        AskingBlock block;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        mrhiResourceId blockResource{};
        mrhiResourceId depth{};
        mrhiPassId pass{};
    };
    std::vector<Asker> askers;
    std::vector<std::uint32_t> grids;
    mrhiResourceId gridsResource{};
    mrhiPassId uploadPass{};

    explicit State(render::Device& device)
        : native(device.native()), pipelines(device, std::span<const std::uint8_t>{kAskContainer}, kEntries) {
    }

    result::Status declare(const AskingView& view) {
        Asker& asker = askers.emplace_back();
        asker.width = view.width;
        asker.height = view.height;
        asker.block = {.toPoint = view.toPoint,
                       .maps = view.maps,
                       .forward = {view.forward[0], view.forward[1], view.forward[2], static_cast<float>(view.count)},
                       .ends = view.ends,
                       .size = {static_cast<float>(view.width), static_cast<float>(view.height), view.distance, 0}};
        return declareBuffer(native, sizeof(AskingBlock), asker.blockResource);
    }
};

Asked::Asked(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Asked::~Asked() = default;

result::Result<std::unique_ptr<Asked>> Asked::create(render::Device& device) {
    return std::unique_ptr<Asked>{new Asked{std::make_unique<State>(device)}};
}

result::Status Asked::declare(const AskingView& view, std::span<const AskingBox> boxes) {
    State& state = *state_;
    state.enabled = view.count > 0;
    state.waiting = false;
    state.askers.clear();
    if (!state.enabled) {
        return {};
    }
    RAWFRAME_TRY_ASSIGN(state.enabled, state.pipelines.ready());
    state.waiting = !state.enabled;
    if (!state.enabled) {
        return {};
    }
    state.grids = gridsOf(view, boxes);
    RAWFRAME_TRY(state.declare(view));
    return declareBuffer(state.native, kGridsWords * sizeof(std::uint32_t), state.gridsResource);
}

result::Status Asked::declareBeside(const AskingView& view) {
    return state_->enabled ? state_->declare(view) : result::Status{};
}

std::uint64_t Asked::uploads(std::size_t views) noexcept {
    return (views * render::bufferUploadBytes(sizeof(AskingBlock))) +
           render::bufferUploadBytes(kGridsWords * sizeof(std::uint32_t));
}

result::Status Asked::addPasses(render::Frame& frame, std::span<const std::uint64_t> depths) {
    State& state = *state_;
    if (!state.enabled) {
        return {};
    }
    std::vector<mrhiAccess> writes = {wholeOf(state.gridsResource, mrhi_accessCopyDestination)};
    for (const State::Asker& asker : state.askers) {
        writes.push_back(wholeOf(asker.blockResource, mrhi_accessCopyDestination));
    }
    RAWFRAME_TRY(addPass(state.native, frame, "asked upload", writes, state.uploadPass));
    for (std::size_t at = 0; at < state.askers.size(); ++at) {
        State::Asker& asker = state.askers[at];
        asker.depth = resourceOf(depths[at]);
        mrhiAccess seen = wholeOf(asker.depth, mrhi_accessSampled);
        seen.range.aspect = mrhi_aspectDepthOnly;
        const std::array<mrhiAccess, 3> kAccesses = {wholeOf(asker.blockResource, mrhi_accessUniform),
                                                     seen,
                                                     wholeOf(state.gridsResource, mrhi_accessStorageReadWrite)};
        RAWFRAME_TRY(addPass(state.native, frame, "asked", kAccesses, asker.pass));
    }
    return {};
}

result::Status Asked::record() {
    State& state = *state_;
    if (!state.enabled) {
        return {};
    }
    mrhiResult outcome = mrhiPass_Begin(state.native, state.uploadPass);
    for (const State::Asker& asker : state.askers) {
        outcome = outcome == mrhi_success
                      ? mrhiPass_WriteBuffer(
                            state.native, state.uploadPass, asker.blockResource, 0, &asker.block, sizeof(AskingBlock))
                      : outcome;
    }
    if (outcome != mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(state.native,
                                        state.uploadPass,
                                        state.gridsResource,
                                        0,
                                        state.grids.data(),
                                        state.grids.size() * sizeof(std::uint32_t))) != mrhi_success ||
        (outcome = mrhiPass_End(state.native, state.uploadPass)) != mrhi_success) {
        return failed("what is asked of the shadow maps could not be written", outcome);
    }
    for (const State::Asker& asker : state.askers) {
        mrhiBinding seen = bufferAt(1, asker.depth, 0, 0);
        seen.range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = mrhi_aspectDepthOnly};
        const std::array<mrhiBinding, 3> kBindings = {
            bufferAt(0, asker.blockResource, 0, sizeof(AskingBlock)),
            seen,
            bufferAt(2, state.gridsResource, 0, kGridsWords * sizeof(std::uint32_t))};
        if ((outcome = mrhiPass_Begin(state.native, asker.pass)) != mrhi_success ||
            (outcome = mrhiPass_SetComputePipeline(state.native, asker.pass, state.pipelines.of(0))) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(state.native, asker.pass, 0, kBindings.data(), kBindings.size())) !=
                mrhi_success ||
            (outcome = mrhiPass_Dispatch(state.native,
                                         asker.pass,
                                         (asker.width + kGroup - 1) / kGroup,
                                         (asker.height + kGroup - 1) / kGroup,
                                         1)) != mrhi_success ||
            (outcome = mrhiPass_End(state.native, asker.pass)) != mrhi_success) {
            return failed("what is asked of the shadow maps could not be found", outcome);
        }
    }
    return {};
}

bool Asked::enabled() const noexcept {
    return state_->enabled;
}

bool Asked::waiting() const noexcept {
    return state_->waiting;
}

std::uint64_t Asked::grids() const noexcept {
    return render::requestKey(state_->gridsResource.index1, state_->gridsResource.generation);
}

} // namespace rawframe::cover_gpu
