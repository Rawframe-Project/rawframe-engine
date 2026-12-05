#include "rawframe/audio/hrtf.h"

#include "hrtf_state.h"
#include "rawframe/audio/errors.h"

namespace rawframe::audio {

namespace {

constexpr std::uint32_t kLowestRate = 8'000;
constexpr std::uint32_t kHighestRate = 384'000;

std::unexpected<result::Error> refuse(std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kAudioDomain, code(AudioError::BadHrtf), why).error()};
}

} // namespace

Hrtf::Hrtf(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Hrtf::~Hrtf() = default;

result::Result<std::shared_ptr<const Hrtf>> Hrtf::load(std::span<const std::byte> bytes, std::uint32_t rate) {
    if (rate < kLowestRate || rate > kHighestRate) {
        return refuse("an HRTF set is loaded at 8,000 to 384,000 frames a second");
    }
    // The default limits: 65,536 directions and 1,024 taps a response.
    maudHrtfDef def = maudDefaultHrtfDef();
    def.bytes = bytes.data();
    def.byteCount = bytes.size();
    def.sampleRate = rate;
    auto state = std::make_unique<State>();
    switch (maudLoadHrtf(&def, &state->set)) {
    case maud_success:
        break;
    case maud_errorVersion:
        return refuse("an HRTF set of another format version");
    case maud_errorCapacity:
        return refuse("an HRTF set of more than 65,536 directions or 1,024 taps a response");
    default:
        return refuse("bytes that are not an HRTF set");
    }
    if (maudHrtf_GetInfo(state->set, &state->info) != maud_success) {
        return refuse("an HRTF set Maul Audio cannot describe");
    }
    return std::shared_ptr<const Hrtf>{new Hrtf{std::move(state)}};
}

std::uint32_t Hrtf::rate() const noexcept {
    return state_->info.sampleRate;
}

std::uint32_t Hrtf::directions() const noexcept {
    return state_->info.directionCount;
}

std::string_view Hrtf::name() const noexcept {
    return {state_->info.name, state_->info.nameLength};
}

std::string_view Hrtf::license() const noexcept {
    return {state_->info.license, state_->info.licenseLength};
}

} // namespace rawframe::audio
