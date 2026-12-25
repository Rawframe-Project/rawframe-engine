#include "rawframe/cover_gpu/covers.h"

#include "compute.h"
#include "generated/grow_container.h"
#include "rawframe/render/uploads.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::cover_gpu {

namespace {

/// The cells and the ranges a workgroup takes, as the shader's entries say.
constexpr std::uint32_t kGroup = 64;
constexpr std::uint32_t kGroupsABlock = static_cast<std::uint32_t>(cover::kBlock * cover::kBlock) / kGroup;
constexpr std::size_t kArguments = kArgumentBytes / 4;
/// The shader's entries, and their places among the pipelines.
constexpr std::array<std::string_view, 2> kEntries = {"grow", "limit"};
constexpr std::size_t kGrow = 0;
constexpr std::size_t kLimit = 1;

mrhiBinding textureAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    return mrhiBinding{
        .slot = slot,
        .resource = resource,
        .offset = 0,
        .size = 0,
        .viewKind = mrhi_texture2d,
        .viewFormat = mrhi_formatNone,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}},
        .sampler = {}};
}

} // namespace

struct Covers::State {
    render::Device* asking = nullptr;
    mrhiDevice* native = nullptr;
    Pipelines pipelines;
    /// The open frame's: whether it grows any, what it writes, the batches
    /// it dispatches with their grounds' textures, and what it declared.
    bool enabled = false;
    bool waiting = false;
    std::vector<std::uint32_t> words;
    std::vector<std::uint8_t> blocks;
    std::vector<std::uint32_t> arguments;
    std::vector<Batch> batches;
    std::vector<GroundTextures> grounds;
    std::uint64_t instanceBytes = 0;
    mrhiResourceId wordsResource{};
    mrhiResourceId blocksResource{};
    mrhiResourceId argumentsResource{};
    mrhiResourceId instancesResource{};
    /// The frame's materials' rows, or the words where it gives none.
    mrhiResourceId rowsResource{};
    std::uint64_t rowsBytes = 0;
    mrhiPassId uploadPass{};
    mrhiPassId growPass{};
    mrhiPassId limitPass{};

    // MEASURING: what the card counted into each draw, read back.
    std::optional<mrhiPassId> countPass;
    std::optional<std::pair<std::uint64_t, std::vector<std::uint32_t>>> counting;
    std::uint64_t counted = 0;
    void tellCount() {
        if (!counting.has_value()) {
            return;
        }
        const auto kAnswer = asking->answer(counting->first);
        if (!kAnswer.has_value()) {
            return;
        }
        std::vector<std::uint32_t>& into = counting->second;
        std::size_t taken = 0;
        const mrhiRequestId kRequest{.index1 = static_cast<std::uint32_t>(counting->first >> 32U),
                                     .generation = static_cast<std::uint32_t>(counting->first)};
        if (kAnswer->has_value() &&
            mrhiRequest_TakeReadback(native, kRequest, into.data(), into.size() * 4, &taken) == mrhi_success) {
            std::uint64_t clumps = 0;
            std::uint64_t indices = 0;
            for (std::size_t at = 0; at + kArguments <= into.size(); at += kArguments) {
                if (into[at + 1] > 0 && into[at] > 0) {
                    std::fprintf(stderr,
                                 "COVER range %zu: %u triangles x %u clumps\n",
                                 at / kArguments,
                                 into[at] / 3,
                                 into[at + 1]);
                }
                clumps += into[at + 1];
                indices += std::uint64_t{into[at]} * into[at + 1];
            }
            std::fprintf(stderr,
                         "COVER all: %llu clumps, %llu triangles\n",
                         static_cast<unsigned long long>(clumps),
                         static_cast<unsigned long long>(indices / 3));
        }
        counting.reset();
    }

    explicit State(render::Device& device)
        : asking(&device), native(device.native()),
          pipelines(device, std::span<const std::uint8_t>{kGrowContainer}, kEntries) {
    }

    /// The bindings both passes read: the growing's textures stand in for
    /// the limit's, which reads none.
    [[nodiscard]] std::array<mrhiBinding, 10> bindings(std::size_t block, const GroundTextures& ground) const {
        std::array<mrhiBinding, 10> made = {
            bufferAt(0, blocksResource, block * kBlockStride, sizeof(GrowingBlock)),
            bufferAt(1, wordsResource, 0, words.size() * 4),
            bufferAt(2, instancesResource, 0, instanceBytes),
            bufferAt(3, argumentsResource, 0, arguments.size() * 4),
            textureAt(4, resourceOf(ground.height)),
        };
        for (std::uint32_t each = 0; each < ground.weights.size(); ++each) {
            made[5 + each] =
                textureAt(5 + each, resourceOf(ground.weights[each] != 0 ? ground.weights[each] : ground.weights[0]));
        }
        made[9] = bufferAt(9, rowsResource, 0, rowsBytes);
        return made;
    }

    result::Status declare(const Plan& plan, std::span<const Indices> indices, std::span<const std::uint8_t> usable) {
        enabled = false;
        waiting = false;
        if (plan.batches.empty() || plan.instances == 0) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(const bool kReady, pipelines.ready());
        if (!kReady) {
            waiting = true;
            return {};
        }
        // A ground whose textures are not there yet grows nothing.
        batches.clear();
        for (const Batch& kBatch : plan.batches) {
            if (kBatch.ground < usable.size() && usable[kBatch.ground] != 0) {
                batches.push_back(kBatch);
            }
        }
        if (batches.empty()) {
            return {};
        }
        words = plan.words;
        arguments.assign(plan.ranges.size() * kArguments, 0);
        for (std::size_t at = 0; at < std::min(plan.ranges.size(), indices.size()); ++at) {
            arguments[at * kArguments] = indices[at].count;
            arguments[(at * kArguments) + 2] = indices[at].first;
            arguments[(at * kArguments) + 3] = indices[at].vertex;
        }
        // Each batch's block, then the limit's.
        blocks.assign((batches.size() + 1) * kBlockStride, 0);
        for (std::size_t at = 0; at < batches.size(); ++at) {
            std::memcpy(blocks.data() + (at * kBlockStride), &batches[at].growing, sizeof(GrowingBlock));
        }
        const GrowingBlock kLimiting{.what = {0, 0, static_cast<std::uint32_t>(plan.ranges.size()), 0}};
        std::memcpy(blocks.data() + (batches.size() * kBlockStride), &kLimiting, sizeof(kLimiting));
        instanceBytes = std::uint64_t{plan.instances} * kInstanceBytes;
        RAWFRAME_TRY(declareBuffer(native, words.size() * 4, wordsResource));
        RAWFRAME_TRY(declareBuffer(native, blocks.size(), blocksResource));
        RAWFRAME_TRY(declareBuffer(native, arguments.size() * 4, argumentsResource));
        RAWFRAME_TRY(declareBuffer(native, instanceBytes, instancesResource));
        enabled = true;
        return {};
    }

    result::Status addPasses(render::Frame& frame, std::span<const GroundTextures> given, const Air& air) {
        if (!enabled) {
            return {};
        }
        grounds.assign(given.begin(), given.end());
        for (std::size_t at = 0; at < batches.size(); ++at) {
            std::memcpy(blocks.data() + (at * kBlockStride) + offsetof(GrowingBlock, blowing),
                        &air.blowing,
                        sizeof(air.blowing));
        }
        rowsResource = air.rows != 0 ? resourceOf(air.rows) : wordsResource;
        rowsBytes = air.rows != 0 ? air.bytes : words.size() * 4;
        const std::array<mrhiAccess, 3> kWrites = {wholeOf(wordsResource, mrhi_accessCopyDestination),
                                                   wholeOf(blocksResource, mrhi_accessCopyDestination),
                                                   wholeOf(argumentsResource, mrhi_accessCopyDestination)};
        RAWFRAME_TRY(addPass(native, frame, "covers upload", kWrites, true, uploadPass));
        std::vector<mrhiAccess> accesses = {wholeOf(blocksResource, mrhi_accessUniform),
                                            wholeOf(wordsResource, mrhi_accessStorageRead),
                                            wholeOf(instancesResource, mrhi_accessStorageWrite),
                                            wholeOf(argumentsResource, mrhi_accessStorageReadWrite)};
        if (air.rows != 0) {
            accesses.push_back(wholeOf(rowsResource, mrhi_accessStorageRead));
        }
        std::vector<std::uint64_t> read;
        for (const Batch& kBatch : batches) {
            const GroundTextures& kGround = grounds[kBatch.ground];
            for (const std::uint64_t kTexture :
                 {kGround.height, kGround.weights[0], kGround.weights[1], kGround.weights[2], kGround.weights[3]}) {
                if (kTexture != 0 && !std::ranges::contains(read, kTexture)) {
                    read.push_back(kTexture);
                    accesses.push_back(wholeOf(resourceOf(kTexture), mrhi_accessSampled));
                }
            }
        }
        RAWFRAME_TRY(addPass(native, frame, "covers", accesses, false, growPass));
        RAWFRAME_TRY(addPass(native, frame, "covers limit", accesses, false, limitPass));
        countPass.reset();
        tellCount();
        static const bool kCounts = std::getenv("RF_COVER_COUNT") != nullptr;
        if (kCounts && !counting.has_value() && ++counted % 100 == 0) {
            const std::array<mrhiAccess, 1> kRead = {wholeOf(argumentsResource, mrhi_accessCopySource)};
            mrhiPassDef def = mrhiDefaultPassDef();
            def.accesses = kRead.data();
            def.accessCount = 1;
            def.neverCull = true;
            if (mrhiPassId made{}; mrhiAddPass(native, &def, &made) == mrhi_success) {
                countPass = made;
            }
        }
        return {};
    }

    result::Status record() {
        if (!enabled) {
            return {};
        }
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, uploadPass)) != mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(native, uploadPass, wordsResource, 0, words.data(), words.size() * 4)) !=
                mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(native, uploadPass, blocksResource, 0, blocks.data(), blocks.size())) !=
                mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, uploadPass, argumentsResource, 0, arguments.data(), arguments.size() * 4)) != mrhi_success ||
            (outcome = mrhiPass_End(native, uploadPass)) != mrhi_success) {
            return failed("the covers could not be written", outcome);
        }
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, growPass)) != mrhi_success ||
            (outcome = mrhiPass_SetComputePipeline(native, growPass, pipelines.of(kGrow))) != mrhi_success) {
            return failed("the covers' growing could not begin", outcome);
        }
        for (std::size_t at = 0; at < batches.size(); ++at) {
            const std::array<mrhiBinding, 10> kBindings = bindings(at, grounds[batches[at].ground]);
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetBindings(native, growPass, 0, kBindings.data(), kBindings.size())) !=
                    mrhi_success ||
                (outcome = mrhiPass_Dispatch(native, growPass, kGroupsABlock, batches[at].blocks, 1)) != mrhi_success) {
                return failed("a cover could not be grown", outcome);
            }
        }
        if (const mrhiResult kOutcome = mrhiPass_End(native, growPass); kOutcome != mrhi_success) {
            return failed("the covers' growing could not end", kOutcome);
        }
        const std::array<mrhiBinding, 10> kBindings = bindings(batches.size(), grounds[batches[0].ground]);
        const auto kRanges = static_cast<std::uint32_t>(arguments.size() / kArguments);
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, limitPass)) != mrhi_success ||
            (outcome = mrhiPass_SetComputePipeline(native, limitPass, pipelines.of(kLimit))) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native, limitPass, 0, kBindings.data(), kBindings.size())) !=
                mrhi_success ||
            (outcome = mrhiPass_Dispatch(native, limitPass, (kRanges + kGroup - 1) / kGroup, 1, 1)) != mrhi_success ||
            (outcome = mrhiPass_End(native, limitPass)) != mrhi_success) {
            return failed("the covers' draws could not be held to their room", outcome);
        }
        if (countPass.has_value()) {
            mrhiRequestId request{};
            if (mrhiPass_Begin(native, *countPass) == mrhi_success &&
                mrhiPass_ReadBuffer(native, *countPass, argumentsResource, 0, arguments.size() * 4, &request) ==
                    mrhi_success) {
                counting = std::pair{render::requestKey(request.index1, request.generation),
                                     std::vector<std::uint32_t>(arguments.size())};
            }
            static_cast<void>(mrhiPass_End(native, *countPass));
        }
        return {};
    }
};

std::uint64_t uploadedBy(const Plan& plan) noexcept {
    return plan.batches.empty() ? 0
                                : render::bufferUploadBytes(plan.words.size() * 4) +
                                      render::bufferUploadBytes((plan.batches.size() + 1) * kBlockStride) +
                                      render::bufferUploadBytes(plan.ranges.size() * kArgumentBytes);
}

Covers::Covers(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Covers::~Covers() = default;

result::Result<std::unique_ptr<Covers>> Covers::create(render::Device& device) {
    return std::unique_ptr<Covers>{new Covers{std::make_unique<State>(device)}};
}

result::Status
Covers::declare(const Plan& plan, std::span<const Indices> indices, std::span<const std::uint8_t> usable) {
    return state_->declare(plan, indices, usable);
}

result::Status Covers::addPasses(render::Frame& frame, std::span<const GroundTextures> grounds, const Air& air) {
    return state_->addPasses(frame, grounds, air);
}

result::Status Covers::record() {
    return state_->record();
}

bool Covers::enabled() const noexcept {
    return state_->enabled;
}

bool Covers::waiting() const noexcept {
    return state_->waiting;
}

std::uint64_t Covers::instances() const noexcept {
    return render::requestKey(state_->instancesResource.index1, state_->instancesResource.generation);
}

std::uint64_t Covers::arguments() const noexcept {
    return render::requestKey(state_->argumentsResource.index1, state_->argumentsResource.generation);
}

} // namespace rawframe::cover_gpu
