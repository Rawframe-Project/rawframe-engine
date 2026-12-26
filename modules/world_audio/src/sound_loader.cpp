#include "rawframe/world_audio/sound_loader.h"

#include "rawframe/audio/decode.h"
#include "rawframe/world_audio/errors.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <set>
#include <utility>

namespace rawframe::world_audio {

namespace {

constexpr content::ResourceTypeId kClipType{audio::kSoundClipType};

/// A preloaded variant: the cooked bytes decoded into a clip.
result::Result<assets::DecodedForm> decodeClip(const content::VerifiedContent& content) {
    RAWFRAME_TRY_ASSIGN(audio::Clip clip, audio::decodeCooked(content.bytes()));
    const std::uint64_t kBytes = clip.samples.size() * sizeof(float);
    return assets::DecodedForm{.value = std::make_shared<const audio::Clip>(std::move(clip)), .bytes = kBytes};
}

/// How much a preloaded variant takes decoded, before anything is decoded.
result::Result<assets::DecodedForm> measureClip(const content::VerifiedContent& content) {
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kBytes, audio::decodedBytes(content.bytes()));
    return assets::DecodedForm{.value = std::make_shared<const std::uint64_t>(kBytes), .bytes = sizeof(kBytes)};
}

/// A streamed variant: the cooked bytes as they are, decoded as they play.
result::Result<assets::DecodedForm> keepCooked(const content::VerifiedContent& content) {
    return assets::DecodedForm{.value = content.shared(), .bytes = content.bytes().size()};
}

struct Wanted {
    std::size_t sound = 0;
    std::size_t variant = 0;
    bool streamed = false;
    /// Who asked for it; for a preloaded one, once there is room for its sound.
    assets::RequesterId requester{};
    bool asked = false;
    /// Who asked for its size, of a preloaded one.
    assets::RequesterId measured{};
    /// On demand: whether it was reported arrived or failed.
    bool reported = false;
};

} // namespace

std::vector<content::AdmittedRepresentation> soundRepresentations() {
    return {{.type = kClipType, .representation = *content::RepresentationId::parse("rawframe.audio.wave")},
            {.type = kClipType, .representation = *content::RepresentationId::parse("rawframe.audio.opus")}};
}

struct SoundLoader::State {
    std::vector<std::pair<std::uint64_t, audio::SoundDeclaration>> declared;
    std::unique_ptr<assets::AssetSet> clips;
    std::unique_ptr<assets::AssetSet> cooked;
    /// The sizes of the preloaded variants, until every sound has its room or is
    /// known to have none.
    std::unique_ptr<assets::AssetSet> sizes;
    /// How many sounds that is so of, in declaration order.
    std::size_t placed = 0;
    /// What may be held decoded, and what is spoken for, by clip.
    std::uint64_t heldBytes = 0;
    std::uint64_t taken = 0;
    std::set<content::ResourceId> held;
    /// Every variant asked for at creation, in declaration order.
    std::vector<Wanted> wanted;
    /// Every on-demand variant asked for since, in the order asked.
    std::vector<Wanted> demanded;
    std::vector<bool> askedFor;
    /// Sounds that failed, each reported once.
    std::vector<bool> failed;
    /// Those that failed before the mixer had them, still to be reported.
    std::vector<std::pair<std::size_t, result::Error>> unread;
};

namespace {

/// A sound none of whose variants are in: to the mixer, one that a play asks for.
audio::LoadedSound unheard(const audio::SoundDeclaration& declaration) {
    audio::LoadedSound made{.declaration = declaration, .clips = {}, .cooked = {}};
    made.declaration.loading = audio::Loading::OnDemand;
    made.clips.resize(declaration.variants.size());
    return made;
}

/// A sound that lacks a variant is not heard at all, and holds no room.
void letFailedGo(SoundLoader::State& state) {
    std::erase_if(state.wanted, [&state](const Wanted& wanted) {
        if (!state.failed[wanted.sound]) {
            return false;
        }
        if (wanted.asked) {
            (wanted.streamed ? *state.cooked : *state.clips).release(wanted.requester);
        }
        return true;
    });
}

/// Finds sound `sound` its room and asks for its clips, or fails it; false while
/// a size of its is not known yet.
bool place(SoundLoader::State& state, std::size_t sound, std::uint64_t tick) {
    std::vector<Wanted*> clips;
    for (Wanted& wanted : state.wanted) {
        if (wanted.sound == sound && !wanted.streamed) {
            clips.push_back(&wanted);
        }
    }
    const auto kFail = [&state, sound](result::Error error) {
        state.failed[sound] = true;
        state.unread.emplace_back(sound, std::move(error));
        return true;
    };
    const auto kIdOf = [&state, sound](const Wanted& wanted) {
        return content::ResourceId{state.declared[sound].second.variants[wanted.variant].resource};
    };
    if (std::ranges::any_of(clips, [&state](const Wanted* each) {
            const assets::Readiness kReadiness = state.sizes->readiness(each->measured);
            return kReadiness != assets::Readiness::Ready && kReadiness != assets::Readiness::Failed;
        })) {
        return false;
    }
    std::uint64_t more = 0;
    std::set<content::ResourceId> asked;
    for (const Wanted* each : clips) {
        if (const result::Error* error = state.sizes->failure(each->measured); error != nullptr) {
            return kFail(error->clone());
        }
        auto bytes = assets::Assets<std::uint64_t>{*state.sizes}.get(*state.sizes->handle(each->measured), tick);
        if (!bytes.has_value()) {
            return kFail(std::move(bytes).error());
        }
        if (!state.held.contains(kIdOf(*each)) && asked.insert(kIdOf(*each)).second) {
            more += **bytes;
        }
    }
    if (more > state.heldBytes - state.taken) {
        return kFail(
            result::fail(result::ErrorClass::ResourceExhausted,
                         kWorldAudioDomain,
                         code(WorldAudioError::NoRoom),
                         "the sounds before it leave no room for it among those held decoded: long ones stream")
                .error());
    }
    state.taken += more;
    state.held.merge(asked);
    for (Wanted* each : clips) {
        auto requester = state.clips->request(content::ResourceRef{.id = kIdOf(*each), .type = kClipType});
        if (!requester.has_value()) {
            return kFail(std::move(requester).error());
        }
        each->requester = *requester;
        each->asked = true;
    }
    return true;
}

} // namespace

SoundLoader::SoundLoader(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

SoundLoader::~SoundLoader() = default;

result::Result<std::unique_ptr<SoundLoader>>
SoundLoader::create(content::ContentStore& store,
                    execution::Executor& cpu,
                    execution::OwnerId owner,
                    execution::CancellationScope& parent,
                    const execution::MonotonicSource& clock,
                    std::vector<std::pair<std::uint64_t, audio::SoundDeclaration>> declared,
                    std::uint64_t heldBytes) {
    auto state = std::make_unique<State>();
    RAWFRAME_TRY_ASSIGN(
        state->clips,
        assets::AssetSet::create(
            store, cpu, owner, parent, clock, {.type = kClipType, .decode = &decodeClip, .budgetBytes = heldBytes}));
    // Beside the clips it reads for, so with half of what a set has under way.
    RAWFRAME_TRY_ASSIGN(
        state->sizes,
        assets::AssetSet::create(
            store, cpu, owner, parent, clock, {.type = kClipType, .decode = &measureClip, .maximumUnderway = 4}));
    RAWFRAME_TRY_ASSIGN(
        state->cooked,
        assets::AssetSet::create(store, cpu, owner, parent, clock, {.type = kClipType, .decode = &keepCooked}));
    for (std::size_t sound = 0; sound < declared.size(); ++sound) {
        const audio::SoundDeclaration& declaration = declared[sound].second;
        if (declaration.loading == audio::Loading::OnDemand) {
            continue;
        }
        const bool kStreamed = declaration.loading == audio::Loading::Stream;
        for (std::size_t variant = 0; variant < declaration.variants.size(); ++variant) {
            const content::ResourceRef kReference{.id = content::ResourceId{declaration.variants[variant].resource},
                                                  .type = kClipType};
            RAWFRAME_TRY_ASSIGN(const assets::RequesterId kRequester,
                                (kStreamed ? state->cooked : state->sizes)->request(kReference));
            state->wanted.push_back(Wanted{.sound = sound, .variant = variant, .streamed = kStreamed});
            (kStreamed ? state->wanted.back().requester : state->wanted.back().measured) = kRequester;
            state->wanted.back().asked = kStreamed;
        }
    }
    state->heldBytes = heldBytes;
    state->askedFor.assign(declared.size(), false);
    state->failed.assign(declared.size(), false);
    state->declared = std::move(declared);
    return std::unique_ptr<SoundLoader>{new SoundLoader{std::move(state)}};
}

bool SoundLoader::update(std::uint64_t tick) {
    State& state = *state_;
    if (state.sizes != nullptr) {
        state.sizes->update(tick);
        while (state.placed < state.declared.size() && place(state, state.placed, tick)) {
            ++state.placed;
        }
        if (state.placed == state.declared.size()) {
            state.sizes.reset();
        }
    }
    state.clips->update(tick);
    state.cooked->update(tick);
    bool ready = state.sizes == nullptr;
    for (const Wanted& wanted : state.wanted) {
        if (!wanted.asked) {
            continue;
        }
        const assets::AssetSet& set = wanted.streamed ? *state.cooked : *state.clips;
        const assets::Readiness kReadiness = set.readiness(wanted.requester);
        if (kReadiness == assets::Readiness::Failed && !state.failed[wanted.sound]) {
            state.failed[wanted.sound] = true;
            state.unread.emplace_back(wanted.sound, set.failure(wanted.requester)->clone());
        }
        ready = ready && (kReadiness == assets::Readiness::Ready || state.failed[wanted.sound]);
    }
    letFailedGo(state);
    return ready;
}

result::Result<std::vector<std::pair<std::uint64_t, audio::LoadedSound>>> SoundLoader::sounds(std::uint64_t tick) {
    State& state = *state_;
    std::vector<std::pair<std::uint64_t, audio::LoadedSound>> made;
    for (const auto& [kId, kDeclaration] : state.declared) {
        made.emplace_back(kId,
                          state.failed[made.size()] || kDeclaration.loading == audio::Loading::OnDemand
                              ? unheard(kDeclaration)
                              : audio::LoadedSound{.declaration = kDeclaration, .clips = {}, .cooked = {}});
    }
    for (const Wanted& wanted : state.wanted) {
        audio::LoadedSound& sound = made[wanted.sound].second;
        const assets::AssetSet& set = wanted.streamed ? *state.cooked : *state.clips;
        const std::optional<assets::AssetHandle> kHandle = set.handle(wanted.requester);
        if (!kHandle.has_value()) {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::FailedPrecondition,
                                                               kWorldAudioDomain,
                                                               code(WorldAudioError::NoAudio),
                                                               "a sound's variants are not ready")
                                                      .error()};
        }
        if (wanted.streamed) {
            RAWFRAME_TRY_ASSIGN(auto bytes,
                                assets::Assets<std::vector<std::byte>>{*state.cooked}.share(*kHandle, tick));
            sound.cooked.push_back(std::move(bytes));
        } else {
            RAWFRAME_TRY_ASSIGN(auto clip, assets::Assets<audio::Clip>{*state.clips}.share(*kHandle, tick));
            sound.clips.push_back(std::move(clip));
        }
    }
    return made;
}

result::Result<std::vector<std::pair<std::uint64_t, std::size_t>>> SoundLoader::addTo(audio::Sounds& into,
                                                                                      std::uint64_t tick) {
    State& state = *state_;
    RAWFRAME_TRY_ASSIGN(auto made, sounds(tick));
    std::vector<std::pair<std::uint64_t, std::size_t>> added;
    for (std::size_t sound = 0; sound < made.size(); ++sound) {
        auto index = into.add(std::move(made[sound].second));
        if (!index.has_value() && !state.failed[sound]) {
            state.failed[sound] = true;
            state.unread.emplace_back(sound, std::move(index).error());
            letFailedGo(state);
            index = into.add(unheard(state.declared[sound].second));
        }
        if (!index.has_value()) {
            return std::unexpected<result::Error>{std::move(index).error()};
        }
        added.emplace_back(made[sound].first, *index);
    }
    return added;
}

result::Status SoundLoader::demand(std::size_t sound) {
    State& state = *state_;
    if (sound >= state.declared.size() || state.declared[sound].second.loading != audio::Loading::OnDemand) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                           kWorldAudioDomain,
                                                           code(WorldAudioError::NoAudio),
                                                           "only an on-demand sound is asked for on demand")
                                                  .error()};
    }
    if (state.askedFor[sound]) {
        return {};
    }
    state.askedFor[sound] = true;
    const std::vector<audio::Variant>& variants = state.declared[sound].second.variants;
    for (std::size_t variant = 0; variant < variants.size(); ++variant) {
        const content::ResourceRef kReference{.id = content::ResourceId{variants[variant].resource}, .type = kClipType};
        RAWFRAME_TRY_ASSIGN(const assets::RequesterId kRequester, state.clips->request(kReference));
        state.demanded.push_back(Wanted{.sound = sound, .variant = variant, .requester = kRequester, .asked = true});
    }
    return {};
}

Arrivals SoundLoader::arrivals(std::uint64_t tick) {
    State& state = *state_;
    Arrivals made;
    for (Wanted& wanted : state.demanded) {
        if (wanted.reported || state.failed[wanted.sound]) {
            continue;
        }
        const assets::Readiness kReadiness = state.clips->readiness(wanted.requester);
        if (kReadiness == assets::Readiness::Failed) {
            state.failed[wanted.sound] = true;
            made.failed.emplace_back(wanted.sound, state.clips->failure(wanted.requester)->clone());
            continue;
        }
        if (kReadiness != assets::Readiness::Ready) {
            continue;
        }
        const std::optional<assets::AssetHandle> kHandle = state.clips->handle(wanted.requester);
        auto clip = assets::Assets<audio::Clip>{*state.clips}.share(*kHandle, tick);
        if (!clip.has_value()) {
            state.failed[wanted.sound] = true;
            made.failed.emplace_back(wanted.sound, std::move(clip).error());
            continue;
        }
        wanted.reported = true;
        made.arrived.push_back(Arrival{.sound = wanted.sound, .variant = wanted.variant, .clip = std::move(*clip)});
    }
    return made;
}

assets::AssetStatistics SoundLoader::clipStatistics() const noexcept {
    return state_->clips->statistics();
}

void SoundLoader::release(std::size_t sound) noexcept {
    State& state = *state_;
    if (sound >= state.declared.size() || !state.askedFor[sound]) {
        return;
    }
    state.askedFor[sound] = false;
    std::erase_if(state.demanded, [&state, sound](const Wanted& wanted) {
        if (wanted.sound != sound) {
            return false;
        }
        state.clips->release(wanted.requester);
        return true;
    });
}

Served SoundLoader::serve(audio::Sounds& into, std::uint64_t tick) {
    State& state = *state_;
    Served served{.unread = std::exchange(state.unread, {}), .reloaded = {}, .notReloaded = {}};
    for (const std::size_t kSound : into.takeIdle()) {
        release(kSound);
    }
    for (const std::size_t kSound : into.takeWanted()) {
        if (state.failed[kSound]) {
            continue;
        }
        if (auto asked = demand(kSound); !asked.has_value()) {
            served.unread.emplace_back(kSound, std::move(asked).error());
        }
    }
    Arrivals made = arrivals(tick);
    for (Arrival& each : made.arrived) {
        if (auto supplied = into.supply(each.sound, each.variant, std::move(each.clip)); !supplied.has_value()) {
            served.unread.emplace_back(each.sound, std::move(supplied).error());
        }
    }
    std::ranges::move(made.failed, std::back_inserter(served.unread));

    // Reloads: every variant of a published resource takes its new form,
    // which its requester now names; a failed one keeps its old form.
    std::vector<assets::ReloadEvent> events = state.clips->takeReloadEvents();
    std::ranges::move(state.cooked->takeReloadEvents(), std::back_inserter(events));
    const auto kNamed = [&state](const Wanted& wanted, const content::ResourceId& id) {
        return content::ResourceId{state.declared[wanted.sound].second.variants[wanted.variant].resource} == id;
    };
    for (const assets::ReloadEvent& event : events) {
        for (const std::vector<Wanted>* list : {&state.wanted, &state.demanded}) {
            for (const Wanted& wanted : *list) {
                if (!kNamed(wanted, event.id)) {
                    continue;
                }
                // An on-demand variant not yet supplied arrives as it is.
                if (list == &state.demanded && !wanted.reported) {
                    continue;
                }
                if (event.outcome == assets::ReloadOutcome::Failed) {
                    served.notReloaded.emplace_back(wanted.sound, event.failure->clone());
                    continue;
                }
                const assets::AssetSet& set = wanted.streamed ? *state.cooked : *state.clips;
                const std::optional<assets::AssetHandle> kHandle = set.handle(wanted.requester);
                if (!kHandle.has_value()) {
                    continue;
                }
                result::Status supplied;
                if (wanted.streamed) {
                    auto bytes = assets::Assets<std::vector<std::byte>>{*state.cooked}.share(*kHandle, tick);
                    supplied = bytes.has_value()
                                   ? into.supplyCooked(wanted.sound, wanted.variant, std::move(*bytes))
                                   : result::Status{std::unexpected<result::Error>{std::move(bytes).error()}};
                } else {
                    auto clip = assets::Assets<audio::Clip>{*state.clips}.share(*kHandle, tick);
                    supplied = clip.has_value()
                                   ? into.supply(wanted.sound, wanted.variant, std::move(*clip))
                                   : result::Status{std::unexpected<result::Error>{std::move(clip).error()}};
                }
                if (supplied.has_value()) {
                    served.reloaded.push_back(wanted.sound);
                } else {
                    served.notReloaded.emplace_back(wanted.sound, std::move(supplied).error());
                }
            }
        }
    }
    return served;
}

} // namespace rawframe::world_audio
