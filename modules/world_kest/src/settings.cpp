#include "rawframe/world_kest/settings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <system_error>

namespace rawframe::world_kest {

namespace {

/// A key a game may set: one of `words`, or without them a whole number from
/// `least` to `most`. A game may come from a stranger, so its most is what a
/// machine that is not the maker's bears, below what a person may set on their
/// own; each value is checked again where it is read, by who reads it.
struct Allowed {
    std::string_view key;
    std::uint64_t least = 0;
    std::uint64_t most = 0;
    std::string_view why;
    std::array<std::string_view, 6> words{};
};

constexpr std::uint64_t kKiB = 1024;
constexpr std::uint64_t kMiB = kKiB * kKiB;
/// The server is the game's own, and what it takes there its log and its ticks
/// tell: two hundred times what a system has by default, a second and more.
constexpr std::uint64_t kMostFuel = 100'000'000;
constexpr std::uint64_t kMostHeap = 1024 * kMiB;
/// A sample is on the way to a picture, on the player's machine: ten times the
/// default is some 70 ms of a loop that does nothing else.
constexpr std::uint64_t kMostSampleFuel = 10'000'000;
/// Whoever knocks has the admission run, before they are let in: ten times the
/// default, some 7 ms each.
constexpr std::uint64_t kMostAdmissionFuel = 1'000'000;
/// Sixteen times the defaults, of which only what is used is taken.
constexpr std::uint64_t kMostSmallHeap = 16 * kMiB;
constexpr std::uint64_t kMostPredictionHeap = 64 * kMiB;
/// In main memory, as much on the graphics device, and as many again for each
/// picture the World names: what a computer of 16 GiB still bears.
constexpr std::uint64_t kMostTextureMib = 4096;

// No path, address, key or port; nothing of what a mod's code may use, which a
// game must not widen; and nothing the host pays for, as how much a player is
// sent.
constexpr std::array kAllowed = {
    Allowed{"kest.admission_fuel", 1000, kMostAdmissionFuel, "a game's kest.admission_fuel is 1000 to 1000000 steps"},
    Allowed{"kest.admission_heap_bytes",
            64 * kKiB,
            kMostSmallHeap,
            "a game's kest.admission_heap_bytes is 65536 to 16777216"},
    Allowed{"kest.fuel_per_system", 1000, kMostFuel, "a game's kest.fuel_per_system is 1000 to 100000000 steps"},
    Allowed{"kest.heap_bytes", 64 * kKiB, kMostHeap, "a game's kest.heap_bytes is 65536 to 1073741824"},
    Allowed{"kest.prediction_heap_bytes",
            64 * kKiB,
            kMostPredictionHeap,
            "a game's kest.prediction_heap_bytes is 65536 to 67108864"},
    Allowed{"kest.sample_fuel", 1000, kMostSampleFuel, "a game's kest.sample_fuel is 1000 to 10000000 steps"},
    Allowed{
        "kest.sample_heap_bytes", 64 * kKiB, kMostSmallHeap, "a game's kest.sample_heap_bytes is 65536 to 16777216"},
    Allowed{"replication.compensated_lag_ms", 0, 1000, "replication.compensated_lag_ms is 0 to 1000"},
    Allowed{"replication.state_rate", 0, 1'000'000, "replication.state_rate is 0 to 1000000"},
    Allowed{
        "scene.anti_aliasing", 0, 0, "scene.anti_aliasing is taa, fxaa, msaa, or off", {"taa", "fxaa", "msaa", "off"}},
    Allowed{"scene.light_shadow_side",
            0,
            0,
            "scene.light_shadow_side is 0, 512, 1024, 2048, 4096, or 8192 texels",
            {"0", "512", "1024", "2048", "4096", "8192"}},
    Allowed{"scene.msaa_samples", 0, 0, "scene.msaa_samples is 2 or 4", {"2", "4"}},
    Allowed{"scene.shadow_cascades", 0, 4, "scene.shadow_cascades is 0 to 4"},
    Allowed{"scene.shadow_filter",
            0,
            0,
            "scene.shadow_filter is hardware, soft, or contact_hardening",
            {"hardware", "soft", "contact_hardening"}},
    Allowed{"scene.shadow_side", 64, 4096, "scene.shadow_side is 64 to 4096 texels"},
    Allowed{
        "scene.texture_budget_mib", 16, kMostTextureMib, "a game's scene.texture_budget_mib is 16 to 4096 megabytes"},
};

/// Written the one way: with noughts before it a number could be of any length.
std::optional<std::uint64_t> numberOf(std::string_view text) noexcept {
    std::uint64_t value = 0;
    const auto [kEnd, kError] = std::from_chars(text.data(), text.data() + text.size(), value);
    const bool kOneWay = text.size() == 1 || !text.starts_with('0');
    return kError == std::errc{} && kEnd == text.data() + text.size() && kOneWay ? std::optional{value} : std::nullopt;
}

} // namespace

std::optional<std::string_view> settingRefused(std::string_view key, std::string_view value) noexcept {
    const auto kFound = std::ranges::find(kAllowed, key, &Allowed::key);
    if (kFound == kAllowed.end()) {
        return "a game does not set this key: it is the host's or the player's, or no key at all";
    }
    const std::optional<std::uint64_t> kNumber = numberOf(value);
    const bool kFits = kFound->words[0].empty()
                           ? kNumber.has_value() && *kNumber >= kFound->least && *kNumber <= kFound->most
                           : !value.empty() && std::ranges::contains(kFound->words, value);
    return kFits ? std::nullopt : std::optional{kFound->why};
}

std::optional<std::string_view> Settings::text(std::string_view key) const {
    if (const auto kOver = configuration_->text(key); kOver.has_value()) {
        return kOver;
    }
    const auto kFound = std::ranges::find(game_, key, &GameSetting::key);
    return kFound != game_.end() ? std::optional<std::string_view>{kFound->value} : std::nullopt;
}

result::Result<std::uint64_t> Settings::unsignedInteger(std::string_view key, std::uint64_t fallback) const {
    // The game's own was a number as its line was read.
    const auto kFound = std::ranges::find(game_, key, &GameSetting::key);
    return configuration_->unsignedInteger(
        key, kFound != game_.end() ? numberOf(kFound->value).value_or(fallback) : fallback);
}

} // namespace rawframe::world_kest
