#include "rawframe/cover_gpu/stands.h"

#include "compute.h"
#include "generated/choose_container.h"
#include "rawframe/cover_gpu/asked.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <map>
#include <string_view>
#include <utility>

namespace rawframe::cover_gpu {

namespace {

constexpr std::size_t kArguments = kArgumentBytes / 4;
constexpr std::array<std::string_view, 1> kEntries = {"choose"};

/// A stand's plants on the device: how many of their bytes are there, and
/// up to which the open frame writes.
struct Held {
    std::shared_ptr<const stand::Packed> source;
    mrhiBufferId buffer{};
    mrhiResourceId resource{};
    std::uint64_t written = 0;
    std::uint64_t writing = 0;
    bool shown = false;

    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return source->plants.size() * sizeof(stand::PackedPlant);
    }
};

} // namespace

static_assert(sizeof(ChoosingBlock) <= kBlockStride, "a block of the stands' ends before the next begins");

struct Stands::State {
    mrhiDevice* native = nullptr;
    Pipelines pipelines;
    std::map<const stand::Packed*, Held> held;
    /// The open frame's: the held by stand, whether it chooses any, what it
    /// writes, the batches it dispatches, and what it declared.
    std::vector<const stand::Packed*> stands;
    bool enabled = false;
    bool waiting = false;
    bool uploads = false;
    std::vector<std::uint32_t> words;
    std::vector<std::uint8_t> blocks;
    std::vector<std::uint32_t> arguments;
    std::vector<StandBatch> batches;
    std::uint64_t instanceBytes = 0;
    mrhiResourceId wordsResource{};
    mrhiResourceId blocksResource{};
    mrhiResourceId argumentsResource{};
    mrhiResourceId instancesResource{};
    /// The frame's materials' rows, or the words where it gives none.
    mrhiResourceId rowsResource{};
    std::uint64_t rowsBytes = 0;
    bool givenRows = false;
    mrhiPassId uploadPass{};
    mrhiPassId choosePass{};
    /// The views whose plants are chosen by what is asked, in a pass of their own.
    std::vector<AskedMap> asked;
    mrhiResourceId gridsResource{};
    mrhiPassId askedPass{};

    explicit State(render::Device& device)
        : native(device.native()), pipelines(device, std::span<const std::uint8_t>{kChooseContainer}, kEntries) {
    }
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        for (const auto& [kSource, kHeld] : held) {
            static_cast<void>(mrhiDestroyBuffer(native, kHeld.buffer));
        }
    }

    result::Status hold(std::span<const std::shared_ptr<const stand::Packed>> shown, render::UploadShare& share) {
        enabled = false;
        uploads = false;
        stands.clear();
        for (auto& [source, each] : held) {
            each.shown = false;
            each.writing = each.written;
            each.resource = {};
        }
        for (const std::shared_ptr<const stand::Packed>& source : shown) {
            stands.push_back(source.get());
            if (source == nullptr || source->plants.empty()) {
                continue;
            }
            auto found = held.find(source.get());
            if (found == held.end()) {
                Held made{.source = source};
                mrhiBufferDef def = mrhiDefaultBufferDef();
                def.size = made.bytes();
                def.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
                if (const mrhiResult kMade = mrhiCreateBuffer(native, &def, &made.buffer); kMade != mrhi_success) {
                    return failed("a stand's plants could not be given a buffer", kMade);
                }
                found = held.emplace(source.get(), std::move(made)).first;
            }
            Held& each = found->second;
            if (!each.shown && each.written < each.bytes()) {
                const std::uint64_t kEnds = render::bufferUploadBytes(1);
                const std::uint64_t kLeft = share.left();
                const std::uint64_t kTaken =
                    std::min(each.bytes() - each.written, (kLeft - std::min(kLeft, kEnds)) / 4 * 4);
                if (kTaken > 0) {
                    share.take(std::min(kLeft, kTaken + kEnds));
                    each.writing = each.written + kTaken;
                    uploads = true;
                }
                if (each.writing < each.bytes()) {
                    share.waits();
                }
            }
            each.shown = true;
        }
        // Maul RHI retires what a frame still uses once the frame is done.
        std::erase_if(held, [this](const auto& each) {
            if (each.second.shown) {
                return false;
            }
            static_cast<void>(mrhiDestroyBuffer(native, each.second.buffer));
            return true;
        });
        return {};
    }

    result::Status declare(const StandPlan& plan, std::span<const Indices> indices, std::span<const AskedMap> maps) {
        bool chooses = !plan.batches.empty() && plan.instances > 0;
        waiting = false;
        if (chooses) {
            RAWFRAME_TRY_ASSIGN(chooses, pipelines.ready());
            waiting = !chooses;
        }
        for (auto& [source, each] : held) {
            if (each.writing == each.written && !chooses) {
                continue;
            }
            if (const mrhiResult kImported = mrhiImportBuffer(native, each.buffer, &each.resource);
                kImported != mrhi_success) {
                return failed("a stand's plants could not join the frame", kImported);
            }
        }
        if (!chooses) {
            return {};
        }
        batches = plan.batches;
        words = plan.words;
        arguments.assign(plan.ranges.size() * kArguments, 0);
        for (std::size_t at = 0; at < std::min(plan.ranges.size(), indices.size()); ++at) {
            arguments[at * kArguments] = indices[at].count;
            arguments[(at * kArguments) + 2] = indices[at].first;
            arguments[(at * kArguments) + 3] = indices[at].vertex;
        }
        blocks.assign(batches.size() * kBlockStride, 0);
        asked.assign(maps.begin(), maps.end());
        for (StandBatch& batch : batches) {
            const auto kMap = std::ranges::find(asked, batch.view, &AskedMap::view);
            if (kMap == asked.end()) {
                continue;
            }
            batch.choosing.where[1] = 1 + (kMap->map * kGridWords);
            batch.choosing.where[2] = std::bit_cast<std::uint32_t>(kMap->beside);
            for (std::size_t row = 0; row < 3; ++row) {
                for (std::size_t column = 0; column < 4; ++column) {
                    batch.choosing.toMap.at(row).at(column) = kMap->toMap.at((column * 4) + row);
                }
            }
        }
        for (std::size_t at = 0; at < batches.size(); ++at) {
            std::memcpy(blocks.data() + (at * kBlockStride), &batches[at].choosing, sizeof(ChoosingBlock));
        }
        instanceBytes = std::uint64_t{plan.instances} * kInstanceBytes;
        RAWFRAME_TRY(declareBuffer(native, words.size() * 4, wordsResource));
        RAWFRAME_TRY(declareBuffer(native, blocks.size(), blocksResource));
        RAWFRAME_TRY(declareBuffer(native, arguments.size() * 4, argumentsResource));
        RAWFRAME_TRY(declareBuffer(native, instanceBytes, instancesResource));
        enabled = true;
        return {};
    }

    result::Status addPasses(render::Frame& frame, const Air& air) {
        std::vector<mrhiAccess> writes;
        for (const auto& [kSource, kHeld] : held) {
            if (kHeld.writing > kHeld.written) {
                writes.push_back(wholeOf(kHeld.resource, mrhi_accessCopyDestination));
            }
        }
        if (enabled) {
            for (const mrhiResourceId kResource : {wordsResource, blocksResource, argumentsResource}) {
                writes.push_back(wholeOf(kResource, mrhi_accessCopyDestination));
            }
        }
        if (writes.empty()) {
            return {};
        }
        RAWFRAME_TRY(addPass(native, frame, "stands upload", writes, uploadPass));
        if (!enabled) {
            return {};
        }
        for (std::size_t at = 0; at < batches.size(); ++at) {
            std::memcpy(blocks.data() + (at * kBlockStride) + offsetof(ChoosingBlock, blowing),
                        &air.blowing,
                        sizeof(air.blowing));
        }
        givenRows = air.rows != 0;
        rowsResource = givenRows ? resourceOf(air.rows) : wordsResource;
        rowsBytes = givenRows ? air.bytes : words.size() * 4;
        return addChoosing(frame, "stands", false, choosePass);
    }

    /// Whether a batch is of a view that is asked.
    [[nodiscard]] static bool isAsked(const StandBatch& batch) noexcept {
        return batch.choosing.where[1] != 0;
    }

    result::Status addChoosing(render::Frame& frame, std::string_view name, bool late, mrhiPassId& made) {
        std::vector<mrhiAccess> accesses = {wholeOf(blocksResource, mrhi_accessUniform),
                                            wholeOf(wordsResource, mrhi_accessStorageRead),
                                            wholeOf(instancesResource, mrhi_accessStorageWrite),
                                            wholeOf(argumentsResource, mrhi_accessStorageReadWrite)};
        if (givenRows) {
            accesses.push_back(wholeOf(rowsResource, mrhi_accessStorageRead));
        }
        if (late) {
            accesses.push_back(wholeOf(gridsResource, mrhi_accessStorageRead));
        }
        std::vector<const stand::Packed*> read;
        for (const StandBatch& kBatch : batches) {
            if (isAsked(kBatch) == late && !std::ranges::contains(read, stands[kBatch.stand])) {
                read.push_back(stands[kBatch.stand]);
                accesses.push_back(wholeOf(held.at(read.back()).resource, mrhi_accessStorageRead));
            }
        }
        return addPass(native, frame, name, accesses, made);
    }

    result::Status write() {
        if (const mrhiResult kBegun = mrhiPass_Begin(native, uploadPass); kBegun != mrhi_success) {
            return failed("the stands' upload could not begin", kBegun);
        }
        const auto kWrite = [this](mrhiResourceId into, std::uint64_t at, const void* from, std::uint64_t bytes) {
            const mrhiResult kWritten = mrhiPass_WriteBuffer(native, uploadPass, into, at, from, bytes);
            return kWritten == mrhi_success ? result::Status{} : failed("the stands could not be written", kWritten);
        };
        for (const auto& [kSource, kHeld] : held) {
            if (kHeld.writing > kHeld.written) {
                const auto kPlants = std::as_bytes(std::span{kSource->plants});
                RAWFRAME_TRY(kWrite(
                    kHeld.resource, kHeld.written, kPlants.data() + kHeld.written, kHeld.writing - kHeld.written));
            }
        }
        if (enabled) {
            RAWFRAME_TRY(kWrite(wordsResource, 0, words.data(), words.size() * 4));
            RAWFRAME_TRY(kWrite(blocksResource, 0, blocks.data(), blocks.size()));
            RAWFRAME_TRY(kWrite(argumentsResource, 0, arguments.data(), arguments.size() * 4));
        }
        if (const mrhiResult kEnded = mrhiPass_End(native, uploadPass); kEnded != mrhi_success) {
            return failed("the stands' upload could not end", kEnded);
        }
        return {};
    }

    result::Status record() {
        if (!enabled && !uploads) {
            return {};
        }
        RAWFRAME_TRY(write());
        return enabled ? choose(choosePass, false) : result::Status{};
    }

    result::Status choose(mrhiPassId pass, bool late) {
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, pass)) != mrhi_success ||
            (outcome = mrhiPass_SetComputePipeline(native, pass, pipelines.of(0))) != mrhi_success) {
            return failed("the stands' choosing could not begin", outcome);
        }
        for (std::size_t at = 0; at < batches.size(); ++at) {
            if (isAsked(batches[at]) != late) {
                continue;
            }
            const Held& kHeld = held.at(stands[batches[at].stand]);
            // Every slot bound: what is asked is read by an asked view's alone.
            const std::array<mrhiBinding, 7> kBindings = {
                bufferAt(0, blocksResource, at * kBlockStride, sizeof(ChoosingBlock)),
                bufferAt(1, wordsResource, 0, words.size() * 4),
                bufferAt(2, kHeld.resource, 0, kHeld.bytes()),
                bufferAt(3, instancesResource, 0, instanceBytes),
                bufferAt(4, argumentsResource, 0, arguments.size() * 4),
                bufferAt(5, rowsResource, 0, rowsBytes),
                late ? bufferAt(6, gridsResource, 0, std::uint64_t{kGridsWords} * 4)
                     : bufferAt(6, wordsResource, 0, words.size() * 4),
            };
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetBindings(native, pass, 0, kBindings.data(), kBindings.size())) != mrhi_success ||
                (outcome = mrhiPass_Dispatch(native, pass, batches[at].chunks, 1, 1)) != mrhi_success) {
                return failed("a stand's plants could not be chosen", outcome);
            }
        }
        if (const mrhiResult kEnded = mrhiPass_End(native, pass); kEnded != mrhi_success) {
            return failed("the stands' choosing could not end", kEnded);
        }
        return {};
    }
};

std::uint64_t uploadedBy(const StandPlan& plan) noexcept {
    return plan.batches.empty() ? 0
                                : render::bufferUploadBytes(plan.words.size() * 4) +
                                      render::bufferUploadBytes(plan.batches.size() * kBlockStride) +
                                      render::bufferUploadBytes(plan.ranges.size() * kArgumentBytes);
}

Stands::Stands(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Stands::~Stands() = default;

result::Result<std::unique_ptr<Stands>> Stands::create(render::Device& device) {
    return std::unique_ptr<Stands>{new Stands{std::make_unique<State>(device)}};
}

bool Stands::whole(const stand::Packed& stand) const noexcept {
    const auto kHeld = state_->held.find(&stand);
    return kHeld != state_->held.end() && kHeld->second.written == kHeld->second.bytes();
}

result::Status Stands::hold(std::span<const std::shared_ptr<const stand::Packed>> shown, render::UploadShare& share) {
    return state_->hold(shown, share);
}

result::Status
Stands::declare(const StandPlan& plan, std::span<const Indices> indices, std::span<const AskedMap> asked) {
    return state_->declare(plan, indices, asked);
}

result::Status Stands::addPasses(render::Frame& frame, const Air& air) {
    return state_->addPasses(frame, air);
}

result::Status Stands::addAsked(render::Frame& frame, std::uint64_t grids) {
    if (!state_->enabled || std::ranges::none_of(state_->batches, State::isAsked)) {
        return {};
    }
    state_->gridsResource = resourceOf(grids);
    return state_->addChoosing(frame, "stands asked", true, state_->askedPass);
}

result::Status Stands::record() {
    return state_->record();
}

result::Status Stands::recordAsked() {
    if (!state_->enabled || std::ranges::none_of(state_->batches, State::isAsked)) {
        return {};
    }
    return state_->choose(state_->askedPass, true);
}

void Stands::ended(bool submitted) noexcept {
    for (auto& [source, each] : state_->held) {
        each.written = submitted ? each.writing : each.written;
        each.writing = each.written;
    }
}

bool Stands::enabled() const noexcept {
    return state_->enabled;
}

bool Stands::waiting() const noexcept {
    return state_->waiting;
}

std::uint64_t Stands::instances() const noexcept {
    return render::requestKey(state_->instancesResource.index1, state_->instancesResource.generation);
}

std::uint64_t Stands::arguments() const noexcept {
    return render::requestKey(state_->argumentsResource.index1, state_->argumentsResource.generation);
}

} // namespace rawframe::cover_gpu
