#include "rawframe/world_kest/frame_doors.h"

#include <array>

namespace rawframe::world_kest {

namespace {

constexpr std::array<kest::Parameter, 1> kSecondsGives = {kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 1> kTickGives = {kest::Parameter{kest::Slot::F64}};

/// The frame's time, or null once the call has been failed.
const FrameDoorContext* framing(kest::DoorCall& call, void* context) noexcept {
    const auto* const kContext = static_cast<const FrameDoorContext*>(context);
    if (kContext == nullptr || !kContext->framing) {
        call.fail("only a frame system asks for the frame's time: a tick is world.tick()'s");
        return nullptr;
    }
    return kContext;
}

void secondsDoor(kest::DoorCall& call, void* context) noexcept {
    if (const FrameDoorContext* const kFrame = framing(call, context)) {
        call.answerReal(kFrame->seconds);
    }
}

void tickDoor(kest::DoorCall& call, void* context) noexcept {
    if (const FrameDoorContext* const kFrame = framing(call, context)) {
        call.answerReal(kFrame->tick);
    }
}

void onceDoor(kest::DoorCall& call, void* context) noexcept {
    const auto& kKept = *static_cast<const OncePerTickDoors::Kept*>(context);
    if (kKept.context->framing) {
        call.fail("a frame system does nothing that happens once: this is a present system's to do");
        return;
    }
    kKept.door.function(call, kKept.door.context);
}

} // namespace

result::Status addFrameDoors(kest::DoorTable& doors, const FrameDoorContext* context) {
    void* const kContext = const_cast<FrameDoorContext*>(context);
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Frame.seconds",
                                      .function = &secondsDoor,
                                      .context = kContext,
                                      .gives = kSecondsGives,
                                      .safeForUntrusted = true}));
    return doors.add(kest::Door{.name = "Frame.tick",
                                .function = &tickDoor,
                                .context = kContext,
                                .gives = kTickGives,
                                .safeForUntrusted = true});
}

result::Status
OncePerTickDoors::addTo(kest::DoorTable& into, const kest::DoorTable& from, const FrameDoorContext& context) {
    kept_.clear();
    for (const kest::Door& door : from.doors()) {
        Kept& kept = kept_.emplace_back(Kept{.door = door, .context = &context});
        kest::Door guarded = door;
        guarded.function = &onceDoor;
        guarded.context = &kept;
        RAWFRAME_TRY(into.add(guarded));
    }
    return {};
}

} // namespace rawframe::world_kest
