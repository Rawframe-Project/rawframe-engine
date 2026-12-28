#include "rawframe/world_audio/headphones.h"

#include "rawframe/assets/assets.h"

#include <atomic>
#include <optional>
#include <utility>
#include <vector>

namespace rawframe::world_audio {

namespace {

constexpr content::ResourceTypeId kSetType{audio::kHrtfType};

/// The cooked bytes as they are: what is made of them hangs on the mixer's rate.
result::Result<assets::DecodedForm> keep(const content::VerifiedContent& content) {
    return assets::DecodedForm{.value = content.shared(), .bytes = content.bytes().size()};
}

/// A set being resampled on a worker, which outlives whoever asked for it.
struct Making {
    std::shared_ptr<const std::vector<std::byte>> bytes;
    std::uint32_t rate = 0;
    std::optional<result::Result<std::shared_ptr<const audio::Hrtf>>> made;
    std::atomic<bool> done = false;
};

} // namespace

content::AdmittedRepresentation hrtfRepresentation() {
    return {.type = kSetType, .representation = *content::RepresentationId::parse(audio::kHrtfRepresentation)};
}

struct Headphones::State {
    execution::Executor* cpu = nullptr;
    execution::OwnerId owner;
    content::ResourceRef set;
    std::unique_ptr<assets::AssetSet> read;
    std::optional<assets::RequesterId> requester;
    std::shared_ptr<Making> making;
    /// Whether the mixer has it, or never will.
    bool given = false;
    bool failed = false;
};

Headphones::Headphones(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Headphones::~Headphones() = default;

result::Result<std::unique_ptr<Headphones>> Headphones::create(content::ContentStore& store,
                                                               execution::Executor& cpu,
                                                               execution::OwnerId owner,
                                                               execution::CancellationScope& parent,
                                                               const execution::MonotonicSource& clock,
                                                               base::Bits128 resource) {
    auto state = std::make_unique<State>();
    state->cpu = &cpu;
    state->owner = owner;
    state->set = {.id = content::ResourceId{resource}, .type = kSetType};
    RAWFRAME_TRY_ASSIGN(
        state->read, assets::AssetSet::create(store, cpu, owner, parent, clock, {.type = kSetType, .decode = &keep}));
    return std::unique_ptr<Headphones>{new Headphones{std::move(state)}};
}

result::Status Headphones::update(audio::Mixer& mixer, bool on, std::uint64_t tick) {
    State& state = *state_;
    if (state.given) {
        if (mixer.binaural() != on) {
            mixer.setBinaural(on);
        }
        return {};
    }
    if (state.failed || (!on && !state.requester.has_value())) {
        return {};
    }
    const auto kFail = [&state](result::Error error) {
        state.failed = true;
        return result::Status{std::unexpected<result::Error>{std::move(error)}};
    };
    if (state.making == nullptr) {
        if (!state.requester.has_value()) {
            auto requested = state.read->request(state.set);
            if (!requested.has_value()) {
                return kFail(std::move(requested).error());
            }
            state.requester = *requested;
        }
        state.read->update(tick);
        if (const result::Error* const kWhy = state.read->failure(*state.requester); kWhy != nullptr) {
            return kFail(kWhy->clone());
        }
        const std::optional<assets::AssetHandle> kHandle = state.read->handle(*state.requester);
        if (!kHandle.has_value()) {
            return {};
        }
        auto bytes = assets::Assets<std::vector<std::byte>>{*state.read}.share(*kHandle, tick);
        if (!bytes.has_value()) {
            return kFail(std::move(bytes).error());
        }
        auto making = std::make_shared<Making>();
        making->bytes = std::move(*bytes);
        making->rate = mixer.rate();
        const result::Status kSubmitted =
            state.cpu->submit(state.owner, execution::Priority::Normal, execution::Task{[making]() noexcept {
                                  making->made = audio::Hrtf::load(*making->bytes, making->rate);
                                  making->done.store(true, std::memory_order_release);
                              }});
        if (kSubmitted.has_value()) {
            state.making = std::move(making);
        }
        // Else the executor is full, and the next frame asks again.
        return {};
    }
    if (!state.making->done.load(std::memory_order_acquire)) {
        return {};
    }
    result::Result<std::shared_ptr<const audio::Hrtf>>& made = *state.making->made;
    if (!made.has_value()) {
        return kFail(std::move(made).error());
    }
    if (result::Status given = mixer.giveHrtf(std::move(*made)); !given.has_value()) {
        return kFail(std::move(given).error());
    }
    state.given = true;
    mixer.setBinaural(on);
    // The mixer has what it needs of them.
    state.making.reset();
    state.read->release(*state.requester);
    return {};
}

} // namespace rawframe::world_audio
