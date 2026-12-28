#pragma once

// A head-related transfer function set: how a sound from each direction
// reaches each ear, which a mixer renders its placed mono voices through
// for headphones. Loaded from the bytes of a .maudhrtf file, which are
// treated as hostile, at the rate of the mixer that uses it.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace rawframe::audio {

/// A cooked set's type and form: a `.maudhrtf` file's bytes as they are.
inline constexpr base::Bits128 kHrtfType = base::parseBits128Hex("e025a03d556cfe81a30dc368860d7f75").value;
inline constexpr std::string_view kHrtfRepresentation = "rawframe.audio.hrtf";

class Hrtf {
public:
    /// Reads a set from a .maudhrtf file's bytes, its responses and delays
    /// resampled to `rate` (8,000 to 384,000). Refuses (`BadHrtf`) bytes
    /// that are not a well-formed set, one of another format version, one
    /// of more than 65,536 directions or 1,024 taps a response at that
    /// rate, and a rate out of range.
    [[nodiscard]] static result::Result<std::shared_ptr<const Hrtf>> load(std::span<const std::byte> bytes,
                                                                          std::uint32_t rate);

    Hrtf(const Hrtf&) = delete;
    Hrtf& operator=(const Hrtf&) = delete;
    ~Hrtf();

    /// The frames a second it was loaded for.
    [[nodiscard]] std::uint32_t rate() const noexcept;
    /// The directions it was measured from.
    [[nodiscard]] std::uint32_t directions() const noexcept;
    /// Its dataset and subject, and its license and attribution, as the
    /// file gives them.
    [[nodiscard]] std::string_view name() const noexcept;
    [[nodiscard]] std::string_view license() const noexcept;

private:
    friend class Mixer;
    struct State;
    explicit Hrtf(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::audio
