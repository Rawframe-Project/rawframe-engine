#include "rawframe/world_kest/sound_doors.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace rawframe::world_kest {

namespace {

constexpr std::array<kest::Parameter, 2> kTakes = {kest::Parameter{kest::Slot::U32}, kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 2> kSnapshotTakes = {kest::Parameter{kest::Slot::Text},
                                                           kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 2> kMusicTakes = {kest::Parameter{kest::Slot::Text},
                                                        kest::Parameter{kest::Slot::U64}};
constexpr std::array<kest::Parameter, 1> kSilenceTakes = {kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 1> kHeadphonesTakes = {kest::Parameter{kest::Slot::Bool}};
constexpr std::array<kest::Parameter, 3> kStemTakes = {
    kest::Parameter{kest::Slot::Text}, kest::Parameter{kest::Slot::F32}, kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 1> kBusTakes = {kest::Parameter{kest::Slot::Text}};
constexpr std::array<kest::Parameter, 2> kBandTakes = {kest::Parameter{kest::Slot::Text},
                                                       kest::Parameter{kest::Slot::U32}};
constexpr std::array<kest::Parameter, 1> kGivesDecibels = {kest::Parameter{kest::Slot::F32}};

void volumeDoor(kest::DoorCall& call, void* context) noexcept {
    const auto* const kContext = static_cast<const SoundDoorContext*>(context);
    if (kContext == nullptr || kContext->volumes == nullptr) {
        return;
    }
    PresentedVolumes& volumes = *kContext->volumes;
    const auto kRole = static_cast<std::size_t>(call.integer(0));
    const auto kDecibels = static_cast<float>(call.real(1));
    // The master's and the other roles', never none's.
    if (kRole == 0 || kRole >= volumes.decibels.size() || !std::isfinite(kDecibels) ||
        volumes.decibels[kRole] == kDecibels) {
        return;
    }
    volumes.decibels[kRole] = kDecibels;
    ++volumes.revision;
}

/// Sends snapshot `name` in or out over `seconds`.
void send(kest::DoorCall& call, void* context, bool active) noexcept {
    const auto* const kContext = static_cast<const SoundDoorContext*>(context);
    if (kContext == nullptr || kContext->volumes == nullptr) {
        return;
    }
    PresentedVolumes& volumes = *kContext->volumes;
    const std::string_view kName = call.text(0);
    const auto kSeconds = static_cast<float>(call.real(1));
    if (kName.empty() || kName.size() > kLongestSnapshotName || !std::isfinite(kSeconds) || kSeconds < 0) {
        return;
    }
    auto found = std::ranges::find(volumes.snapshots, kName, &PresentedSnapshot::name);
    if (found == volumes.snapshots.end()) {
        if (volumes.snapshots.size() >= kMostPresentedSnapshots) {
            return;
        }
        volumes.snapshots.push_back(PresentedSnapshot{.name = std::string{kName}});
        found = volumes.snapshots.end() - 1;
    } else if (found->active == active && found->seconds == kSeconds) {
        // Sent each frame the same, it changes nothing: a fade under way
        // goes on.
        return;
    }
    found->active = active;
    found->seconds = kSeconds;
    found->revision = ++volumes.revision;
}

/// Sets control `name` to `value`.
void controlDoor(kest::DoorCall& call, void* context) noexcept {
    const auto* const kContext = static_cast<const SoundDoorContext*>(context);
    if (kContext == nullptr || kContext->volumes == nullptr) {
        return;
    }
    PresentedVolumes& volumes = *kContext->volumes;
    const std::string_view kName = call.text(0);
    const auto kValue = static_cast<float>(call.real(1));
    if (kName.empty() || kName.size() > kLongestControlName || !std::isfinite(kValue)) {
        return;
    }
    auto found = std::ranges::find(volumes.controls, kName, &PresentedControl::name);
    if (found == volumes.controls.end()) {
        if (volumes.controls.size() >= kMostPresentedControls) {
            return;
        }
        volumes.controls.push_back(PresentedControl{.name = std::string{kName}});
        found = volumes.controls.end() - 1;
    } else if (found->value == kValue) {
        // Set each frame the same, it changes nothing: a glide under way
        // goes on.
        return;
    }
    found->value = kValue;
    found->revision = ++volumes.revision;
}

void snapshotDoor(kest::DoorCall& call, void* context) noexcept {
    send(call, context, true);
}

void releaseDoor(kest::DoorCall& call, void* context) noexcept {
    send(call, context, false);
}

PresentedVolumes* volumesOf(void* context) noexcept {
    const auto* const kContext = static_cast<const SoundDoorContext*>(context);
    return kContext != nullptr ? kContext->volumes : nullptr;
}

/// `Sound.music(name, from)`.
void musicDoor(kest::DoorCall& call, void* context) noexcept {
    PresentedVolumes* const kVolumes = volumesOf(context);
    const std::string_view kName = call.text(0);
    if (kVolumes == nullptr || kName.empty() || kName.size() > kLongestMusicName) {
        return;
    }
    const auto kFrom = static_cast<std::uint64_t>(call.integer(1));
    PresentedMusic& music = kVolumes->music;
    // Asked each frame the same, it changes nothing.
    if (music.revision != 0 && music.name == kName && music.from == kFrom) {
        return;
    }
    music = PresentedMusic{.name = std::string{kName}, .from = kFrom, .seconds = 0, .revision = ++kVolumes->revision};
}

/// `Sound.silence(seconds)`.
void silenceDoor(kest::DoorCall& call, void* context) noexcept {
    PresentedVolumes* const kVolumes = volumesOf(context);
    const auto kSeconds = static_cast<float>(call.real(0));
    if (kVolumes == nullptr || !std::isfinite(kSeconds) || kSeconds < 0 ||
        (kVolumes->music.revision != 0 && kVolumes->music.name.empty())) {
        return;
    }
    kVolumes->music = PresentedMusic{.seconds = kSeconds, .revision = ++kVolumes->revision};
}

/// `Sound.stem(name, decibels, seconds)`.
void stemDoor(kest::DoorCall& call, void* context) noexcept {
    PresentedVolumes* const kVolumes = volumesOf(context);
    const std::string_view kName = call.text(0);
    const auto kDecibels = static_cast<float>(call.real(1));
    const auto kSeconds = static_cast<float>(call.real(2));
    if (kVolumes == nullptr || kName.empty() || kName.size() > kLongestMusicName || !std::isfinite(kDecibels) ||
        !std::isfinite(kSeconds) || kSeconds < 0) {
        return;
    }
    auto found = std::ranges::find(kVolumes->stems, kName, &PresentedStem::name);
    if (found == kVolumes->stems.end()) {
        if (kVolumes->stems.size() >= kMostPresentedStems) {
            return;
        }
        kVolumes->stems.push_back(PresentedStem{.name = std::string{kName}});
        found = kVolumes->stems.end() - 1;
    } else if (found->decibels == kDecibels && found->seconds == kSeconds) {
        return;
    }
    found->decibels = kDecibels;
    found->seconds = kSeconds;
    found->revision = ++kVolumes->revision;
}

/// `Sound.headphones(on)`.
void headphonesDoor(kest::DoorCall& call, void* context) noexcept {
    PresentedVolumes* const kVolumes = volumesOf(context);
    const bool kOn = call.integer(0) != 0;
    if (kVolumes == nullptr || kVolumes->headphones == kOn) {
        return;
    }
    kVolumes->headphones = kOn;
    ++kVolumes->revision;
}

/// The bus named by the call's first argument, none for no levels or a
/// name no bus has.
HeardBus* heardBus(kest::DoorCall& call, void* context) noexcept {
    const auto* const kContext = static_cast<const SoundDoorContext*>(context);
    if (kContext == nullptr || kContext->heard == nullptr) {
        return nullptr;
    }
    const auto kFound = std::ranges::find(kContext->heard->buses, call.text(0), &HeardBus::name);
    return kFound != kContext->heard->buses.end() ? &*kFound : nullptr;
}

/// `Sound.peak(bus)`.
void peakDoor(kest::DoorCall& call, void* context) noexcept {
    const HeardBus* const kBus = heardBus(call, context);
    call.answerReal(kBus != nullptr ? kBus->peak : kHeardSilence);
}

/// `Sound.rms(bus)`.
void rmsDoor(kest::DoorCall& call, void* context) noexcept {
    const HeardBus* const kBus = heardBus(call, context);
    call.answerReal(kBus != nullptr ? kBus->rms : kHeardSilence);
}

/// `Sound.band(bus, band)`.
void bandDoor(kest::DoorCall& call, void* context) noexcept {
    HeardBus* const kBus = heardBus(call, context);
    const auto kBand = static_cast<std::uint64_t>(call.integer(1));
    if (kBus == nullptr || kBand >= kHeardBands) {
        call.answerReal(kHeardSilence);
        return;
    }
    kBus->banded = true;
    call.answerReal(kBus->bands[kBand]);
}

} // namespace

result::Status addSoundDoors(kest::DoorTable& doors, const SoundDoorContext* context) {
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.volume",
                                      .function = &volumeDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.snapshot",
                                      .function = &snapshotDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kSnapshotTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.release",
                                      .function = &releaseDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kSnapshotTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.music",
                                      .function = &musicDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kMusicTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.silence",
                                      .function = &silenceDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kSilenceTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.headphones",
                                      .function = &headphonesDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kHeadphonesTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.stem",
                                      .function = &stemDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kStemTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.control",
                                      .function = &controlDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kSnapshotTakes,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.peak",
                                      .function = &peakDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kBusTakes,
                                      .gives = kGivesDecibels,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.rms",
                                      .function = &rmsDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kBusTakes,
                                      .gives = kGivesDecibels,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Sound.band",
                                      .function = &bandDoor,
                                      .context = const_cast<SoundDoorContext*>(context),
                                      .takes = kBandTakes,
                                      .gives = kGivesDecibels,
                                      .safeForUntrusted = true}));
    return {};
}

} // namespace rawframe::world_kest
