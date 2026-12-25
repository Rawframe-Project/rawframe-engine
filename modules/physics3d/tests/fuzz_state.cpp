// Coverage-guided fuzzing of the physics' part of a checkpoint. The input is
// a run of edits, each an offset and a byte, made to a true state's bytes.
// Whatever is taken must step, and give its own state again.

#include "busy.h"

#include <cstdint>

using namespace rawframe;
using namespace rawframe::physics3d_busy;

namespace {

struct Taken {
    std::vector<std::byte> state;
    std::vector<std::byte> world;

    Taken() {
        Busy busy;
        busy.fill();
        world = busy.capture();
        // As restored, where every entity's place is its handle's.
        Busy again;
        world_snapshot::StatePart* const kPart = again.physics.get();
        must(world_snapshot::restore(world, projection(), {}, {}, again.world, std::span{&kPart, 1}).has_value());
        world_snapshot::PartWriter writer{placesOf(again)};
        must(again.physics->capturePart(again.world, writer).has_value());
        state = std::move(writer.data());
    }

    static const world_snapshot::PartWriter::Places& placesOf(const Busy& of) {
        static world_snapshot::PartWriter::Places places;
        for (const world::EntityHandle kEach : handlesOf(of)) {
            places.emplace(kEach, places.size() + 1);
        }
        return places;
    }
    static std::vector<world::EntityHandle> handlesOf(const Busy& of) {
        std::vector<world::EntityHandle> handles;
        for (const auto& kArchetype : of.world.archetypes()) {
            handles.insert(handles.end(), kArchetype->entities().begin(), kArchetype->entities().end());
        }
        std::ranges::sort(handles);
        return handles;
    }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const Taken kTaken;
    std::vector<std::byte> damaged = kTaken.state;
    // Half of the edits before the library's snapshot, which is most of it.
    constexpr std::size_t kOwn = 4096;
    for (std::size_t at = 0; at + 4 <= size && at < 4 * 32; at += 4) {
        const std::size_t kOffset =
            (static_cast<std::size_t>(data[at]) << 16U) | (static_cast<std::size_t>(data[at + 1]) << 8U) | data[at + 2];
        damaged[kOffset % ((data[at] & 0x80U) != 0 ? damaged.size() : std::min(kOwn, damaged.size()))] =
            static_cast<std::byte>(data[at + 3]);
    }
    Busy busy;
    must(world_snapshot::restore(kTaken.world, projection(), {}, {}, busy.world).has_value());
    const std::vector<world::EntityHandle> kHandles = Taken::handlesOf(busy);
    world_snapshot::PartReader reader{damaged, kHandles};
    const auto kRead = busy.physics->restorePart(busy.world, reader);
    if (kRead.has_value()) {
        busy.run(2);
        static_cast<void>(busy.capture());
    }
    return 0;
}
