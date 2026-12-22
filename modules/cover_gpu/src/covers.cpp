#include "rawframe/cover_gpu/covers.h"

#include "generated/grow_container.h"
#include "rawframe/cover_gpu/errors.h"
#include "rawframe/render/timing.h"
#include "rawframe/render/uploads.h"

#include <algorithm>
#include <cstring>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <maul-rhi/shader.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::cover_gpu {

namespace {

/// The stride between batches' blocks: no device asks uniform offsets
/// aligned past 256 bytes (Vulkan's and WebGPU's bound).
constexpr std::uint64_t kBlockStride = 256;
/// The cells and the ranges a workgroup takes, as the shader's entries say.
constexpr std::uint32_t kGroup = 64;
constexpr std::uint32_t kGroupsABlock = static_cast<std::uint32_t>(cover::kBlock * cover::kBlock) / kGroup;
constexpr std::size_t kArguments = kArgumentBytes / 4;

/// Maul RHI's refusal, named.
std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kCoverGpuDomain, code(CoverGpuError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

mrhiBinding bufferAt(std::uint32_t slot, mrhiResourceId resource, std::uint64_t offset, std::uint64_t bytes) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = resource,
                       .offset = offset,
                       .size = bytes,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = {}};
}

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

/// A pipeline and the request that answers whether it is made.
struct Asked {
    mrhiComputePipelineId pipeline{};
    std::uint64_t request = 0;
    bool made = false;
};

} // namespace

struct Covers::State {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    mrhiShaderId shader{};
    Asked grow;
    Asked limit;
    bool asked = false;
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
    mrhiPassId uploadPass{};
    mrhiPassId growPass{};
    mrhiPassId limitPass{};

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;

    ~State() {
        if (native == nullptr) {
            return;
        }
        // Maul RHI retires what a frame still uses once the frame is done.
        for (const Asked* each : {&grow, &limit}) {
            static_cast<void>(mrhiDestroyComputePipeline(native, each->pipeline));
        }
        static_cast<void>(mrhiDestroyShader(native, shader));
    }

    result::Status ask() {
        mrhiShaderDef shaderDef = mrhiDefaultShaderDef();
        const std::span<const std::uint8_t> kContainer{kGrowContainer};
        shaderDef.bytes = kContainer.data();
        shaderDef.byteCount = kContainer.size();
        if (const mrhiResult kMade = mrhiCreateShader(native, &shaderDef, &shader); kMade != mrhi_success) {
            return failed("the covers' shader could not be made", kMade);
        }
        for (const auto& [kEntry, kInto] :
             {std::pair{std::string_view{"grow"}, &grow}, std::pair{std::string_view{"limit"}, &limit}}) {
            mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
            def.shader = shader;
            def.entry = kEntry.data();
            def.entryLength = kEntry.size();
            mrhiRequestId request{};
            if (const mrhiResult kMade = mrhiCreateComputePipeline(native, &def, &kInto->pipeline, &request);
                kMade != mrhi_success) {
                return failed("a covers' pipeline could not be asked for", kMade);
            }
            kInto->request = render::requestKey(request.index1, request.generation);
        }
        asked = true;
        return {};
    }

    /// Whether both pipelines are made, looking for their answers.
    result::Result<bool> ready() {
        if (!asked) {
            RAWFRAME_TRY(ask());
        }
        for (Asked* each : {&grow, &limit}) {
            if (each->made) {
                continue;
            }
            const auto kAnswer = device->answer(each->request);
            if (!kAnswer.has_value()) {
                continue;
            }
            if (!kAnswer->has_value()) {
                return std::unexpected<result::Error>{kAnswer->error().clone()};
            }
            each->made = true;
        }
        return grow.made && limit.made;
    }

    result::Status declareBuffer(std::uint64_t bytes, mrhiResourceId& made) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = bytes;
        if (const mrhiResult kDeclared = mrhiDeclareBuffer(native, &def, &made); kDeclared != mrhi_success) {
            return failed("the covers' buffers could not be declared", kDeclared);
        }
        return {};
    }

    result::Status addPass(render::Frame& frame,
                           std::string_view name,
                           std::span<const mrhiAccess> accesses,
                           bool transfer,
                           mrhiPassId& made) {
        mrhiPassDef def = mrhiDefaultPassDef();
        render::timePass(frame, def, name);
        if (transfer) {
            def.passClass = mrhi_passTransfer;
        }
        def.accesses = accesses.data();
        def.accessCount = static_cast<std::uint32_t>(accesses.size());
        if (const mrhiResult kAdded = mrhiAddPass(native, &def, &made); kAdded != mrhi_success) {
            return failed("a covers' pass could not be added", kAdded);
        }
        return {};
    }

    /// The bindings both passes read: the growing's textures stand in for
    /// the limit's, which reads none.
    [[nodiscard]] std::array<mrhiBinding, 9> bindings(std::size_t block, const GroundTextures& ground) const {
        std::array<mrhiBinding, 9> made = {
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
        return made;
    }

    result::Status declare(const Plan& plan, std::span<const Indices> indices, std::span<const std::uint8_t> usable) {
        enabled = false;
        waiting = false;
        if (plan.batches.empty() || plan.instances == 0) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(const bool kReady, ready());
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
        }
        // Each batch's block, then the limit's.
        blocks.assign((batches.size() + 1) * kBlockStride, 0);
        for (std::size_t at = 0; at < batches.size(); ++at) {
            std::memcpy(blocks.data() + (at * kBlockStride), &batches[at].growing, sizeof(GrowingBlock));
        }
        const GrowingBlock kLimiting{.what = {0, 0, static_cast<std::uint32_t>(plan.ranges.size()), 0}};
        std::memcpy(blocks.data() + (batches.size() * kBlockStride), &kLimiting, sizeof(kLimiting));
        instanceBytes = std::uint64_t{plan.instances} * kInstanceBytes;
        RAWFRAME_TRY(declareBuffer(words.size() * 4, wordsResource));
        RAWFRAME_TRY(declareBuffer(blocks.size(), blocksResource));
        RAWFRAME_TRY(declareBuffer(arguments.size() * 4, argumentsResource));
        RAWFRAME_TRY(declareBuffer(instanceBytes, instancesResource));
        enabled = true;
        return {};
    }

    result::Status addPasses(render::Frame& frame, std::span<const GroundTextures> given) {
        if (!enabled) {
            return {};
        }
        grounds.assign(given.begin(), given.end());
        const std::array<mrhiAccess, 3> kWrites = {wholeOf(wordsResource, mrhi_accessCopyDestination),
                                                   wholeOf(blocksResource, mrhi_accessCopyDestination),
                                                   wholeOf(argumentsResource, mrhi_accessCopyDestination)};
        RAWFRAME_TRY(addPass(frame, "covers upload", kWrites, true, uploadPass));
        std::vector<mrhiAccess> accesses = {wholeOf(blocksResource, mrhi_accessUniform),
                                            wholeOf(wordsResource, mrhi_accessStorageRead),
                                            wholeOf(instancesResource, mrhi_accessStorageWrite),
                                            wholeOf(argumentsResource, mrhi_accessStorageReadWrite)};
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
        RAWFRAME_TRY(addPass(frame, "covers", accesses, false, growPass));
        RAWFRAME_TRY(addPass(frame, "covers limit", accesses, false, limitPass));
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
            (outcome = mrhiPass_SetComputePipeline(native, growPass, grow.pipeline)) != mrhi_success) {
            return failed("the covers' growing could not begin", outcome);
        }
        for (std::size_t at = 0; at < batches.size(); ++at) {
            const std::array<mrhiBinding, 9> kBindings = bindings(at, grounds[batches[at].ground]);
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
        const std::array<mrhiBinding, 9> kBindings = bindings(batches.size(), grounds[batches[0].ground]);
        const auto kRanges = static_cast<std::uint32_t>(arguments.size() / kArguments);
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, limitPass)) != mrhi_success ||
            (outcome = mrhiPass_SetComputePipeline(native, limitPass, limit.pipeline)) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native, limitPass, 0, kBindings.data(), kBindings.size())) !=
                mrhi_success ||
            (outcome = mrhiPass_Dispatch(native, limitPass, (kRanges + kGroup - 1) / kGroup, 1, 1)) != mrhi_success ||
            (outcome = mrhiPass_End(native, limitPass)) != mrhi_success) {
            return failed("the covers' draws could not be held to their room", outcome);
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
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    return std::unique_ptr<Covers>{new Covers{std::move(state)}};
}

result::Status
Covers::declare(const Plan& plan, std::span<const Indices> indices, std::span<const std::uint8_t> usable) {
    return state_->declare(plan, indices, usable);
}

result::Status Covers::addPasses(render::Frame& frame, std::span<const GroundTextures> grounds) {
    return state_->addPasses(frame, grounds);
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
