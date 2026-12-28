#pragma once

// The HRTF set a game offers its players on headphones, read and made ready for
// a mixer when a player first asks for it and never before: a client whose player
// listens over loudspeakers spends nothing on it.

#include "rawframe/audio/hrtf.h"
#include "rawframe/audio/mixer.h"
#include "rawframe/content/catalog.h"
#include "rawframe/content/store.h"
#include "rawframe/execution/executor.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <memory>

namespace rawframe::world_audio {

/// The form of a cooked HRTF set, for the content to admit.
[[nodiscard]] content::AdmittedRepresentation hrtfRepresentation();

class Headphones {
public:
    /// The set `resource` in `store`, read and resampled on `cpu` as `owner`
    /// (admitted there) under `parent`'s cancellation.
    [[nodiscard]] static result::Result<std::unique_ptr<Headphones>> create(content::ContentStore& store,
                                                                            execution::Executor& cpu,
                                                                            execution::OwnerId owner,
                                                                            execution::CancellationScope& parent,
                                                                            const execution::MonotonicSource& clock,
                                                                            base::Bits128 resource);
    Headphones(const Headphones&) = delete;
    Headphones& operator=(const Headphones&) = delete;
    ~Headphones();

    /// Once a frame: has `mixer` heard through the set, or not, as `on` says. The
    /// set is asked for the first time it is on, and `mixer`, always the same, is
    /// given it when it is ready. An error once, when it cannot be: every voice then
    /// stays panned.
    [[nodiscard]] result::Status update(audio::Mixer& mixer, bool on, std::uint64_t tick);

private:
    struct State;
    explicit Headphones(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::world_audio
