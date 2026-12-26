#pragma once

// A game's sounds read by resource identity: every
// declared variant asked of the content store once, as a decoded clip for a
// preloaded or on-demand sound or as its cooked bytes for a streamed one,
// and held while the loader lives, so nothing a mixer plays is ever evicted
// under it. An on-demand sound's variants are asked for only when it is
// first wanted.

#include "rawframe/assets/assets.h"
#include "rawframe/audio/sounds.h"
#include "rawframe/content/store.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace rawframe::world_audio {

/// An on-demand sound's variant, decoded.
struct Arrival {
    /// The sound by its place in the declared list.
    std::size_t sound = 0;
    std::size_t variant = 0;
    std::shared_ptr<const audio::Clip> clip;
};

/// What on-demand sounds brought since last asked: the variants that
/// arrived, and the sounds that cannot be read, by their place, with why.
struct Arrivals {
    std::vector<Arrival> arrived;
    std::vector<std::pair<std::size_t, result::Error>> failed;
};

/// What one frame's serving did, each sound by its place.
struct Served {
    /// Sounds that cannot be read, or that their budget has no room for: they
    /// go unheard, each told once, and the others play.
    std::vector<std::pair<std::size_t, result::Error>> unread;
    /// Sounds with a variant a reload replaced.
    std::vector<std::size_t> reloaded;
    /// Sounds with a variant a reload could not replace: the old one
    /// plays on.
    std::vector<std::pair<std::size_t, result::Error>> notReloaded;
};

/// The two representations a cooked sound clip may have, both admitted
/// wherever sounds are read.
[[nodiscard]] std::vector<content::AdmittedRepresentation> soundRepresentations();

class SoundLoader {
public:
    /// Asks for every variant of `declared` at once but the on-demand ones,
    /// decoding on `cpu` as `owner`. Refuses what a request refuses: a variant the
    /// catalog does not hold, or holds as another type. What is held decoded
    /// shares `heldBytes`: the sounds take their room in their declared order, by
    /// their sizes, before any is decoded, so which finds none is the same at
    /// every start, and no more is held at any time.
    [[nodiscard]] static result::Result<std::unique_ptr<SoundLoader>>
    create(content::ContentStore& store,
           execution::Executor& cpu,
           execution::OwnerId owner,
           execution::CancellationScope& parent,
           const execution::MonotonicSource& clock,
           std::vector<std::pair<std::uint64_t, audio::SoundDeclaration>> declared,
           std::uint64_t heldBytes = audio::kHeldSoundBytes);

    SoundLoader(const SoundLoader&) = delete;
    SoundLoader& operator=(const SoundLoader&) = delete;
    ~SoundLoader();

    /// Once a frame: true when every variant of a sound not on demand is
    /// ready or its sound has failed.
    [[nodiscard]] bool update(std::uint64_t tick);

    /// Once ready: each declared sound with its variants, in declaration
    /// order, the clips of an on-demand sound and of one that failed null.
    /// Their clips and bytes stay held while this loader lives.
    [[nodiscard]] result::Result<std::vector<std::pair<std::uint64_t, audio::LoadedSound>>> sounds(std::uint64_t tick);

    /// Once ready: gives `into` each declared sound, in declaration order, and
    /// returns their identities in it. One that it refuses, a streamed clip that is
    /// not Opus or a loop past its wave's end, goes unheard as one that cannot be
    /// read does.
    [[nodiscard]] result::Result<std::vector<std::pair<std::uint64_t, std::size_t>>> addTo(audio::Sounds& into,
                                                                                           std::uint64_t tick);

    /// Asks for the variants of on-demand sound `sound`, by its place in
    /// the declared list; asking again does nothing. Refused for a sound
    /// that is not on demand, and as a request is refused.
    [[nodiscard]] result::Status demand(std::size_t sound);
    /// After `update`: the on-demand variants that became ready, and the
    /// sounds that failed, each reported once.
    [[nodiscard]] Arrivals arrivals(std::uint64_t tick);
    /// Lets on-demand sound `sound`'s variants go: their forms become
    /// evictable, and a later `demand` asks for them anew.
    void release(std::size_t sound) noexcept;

    /// The decoded clips' set: loads, residency, and reloads.
    [[nodiscard]] assets::AssetStatistics clipStatistics() const noexcept;
    /// After `update`, once a frame, for the sounds `sounds(tick)` made,
    /// added to `into` in declaration order: asks for the on-demand sounds
    /// it wanted since the last frame, supplies what arrived, lets go the
    /// ones it let go for playing nothing, and, when the
    /// store's catalog was replaced, supplies each variant's new revision
    /// once it is published.
    [[nodiscard]] Served serve(audio::Sounds& into, std::uint64_t tick);

    struct State;

private:
    explicit SoundLoader(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::world_audio
