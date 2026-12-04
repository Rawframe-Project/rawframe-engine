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

void snapshotDoor(kest::DoorCall& call, void* context) noexcept {
    send(call, context, true);
}

void releaseDoor(kest::DoorCall& call, void* context) noexcept {
    send(call, context, false);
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
    return doors.add(kest::Door{.name = "Sound.release",
                                .function = &releaseDoor,
                                .context = const_cast<SoundDoorContext*>(context),
                                .takes = kSnapshotTakes,
                                .safeForUntrusted = true});
}

} // namespace rawframe::world_kest
