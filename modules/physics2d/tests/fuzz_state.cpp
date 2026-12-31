// Coverage-guided fuzzing of the physics' part of a checkpoint. The input is
// a run of edits, made to a true state's bytes or to the components of the
// World beside it.
// Whatever is taken must step, and give its own state again.

#include "busy.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

using namespace rawframe;
using namespace rawframe::physics2d_busy;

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

/// Writes one field of one of `entity`'s components, as a checkpoint could
/// have it: any value but another entity.
void write(Busy& of, world::EntityHandle entity, std::uint8_t which, std::uint8_t field, std::uint8_t value) {
    const schema::ComponentLayout& layout = componentLayouts()[which % componentLayouts().size()];
    const schema::ComponentField& kField = layout.fields[field % layout.fields.size()];
    const auto kId = of.world.registry().find(layout.id);
    auto* const kInto = static_cast<std::byte*>(of.world.writeErased(entity, *kId));
    if (kInto == nullptr || kField.name.ends_with(".slot") || kField.name.ends_with(".generation")) {
        return;
    }
    constexpr std::array<double, 8> kReals = {
        0, -1, 0.3, 40, 1e-30, 1e30, HUGE_VAL, std::numeric_limits<double>::quiet_NaN()};
    const auto kPut = [&](const auto& made) {
        std::memcpy(kInto + kField.offset, &made, sizeof made);
    };
    switch (kField.type) {
    case schema::FieldType::U8:
    case schema::FieldType::I8:
        kPut(value);
        break;
    case schema::FieldType::Bool:
        kPut((value & 1U) != 0);
        break;
    case schema::FieldType::U32:
        kPut(std::uint32_t{value});
        break;
    case schema::FieldType::U64:
        kPut(std::uint64_t{value});
        break;
    case schema::FieldType::F32:
        kPut(static_cast<float>(kReals[value % kReals.size()]));
        break;
    case schema::FieldType::F64:
        kPut(kReals[value % kReals.size()]);
        break;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const Taken kTaken;
    std::vector<std::byte> damaged = kTaken.state;
    // Half of the edits before the library's snapshot, which is most of it.
    constexpr std::size_t kOwn = 4096;
    for (std::size_t at = 0; at + 4 <= size && at < 4 * 32; at += 4) {
        if ((data[at] & 0x40U) != 0) {
            continue;
        }
        const std::size_t kOffset = (static_cast<std::size_t>(data[at] & 0x3FU) << 16U) |
                                    (static_cast<std::size_t>(data[at + 1]) << 8U) | data[at + 2];
        damaged[kOffset % ((data[at] & 0x80U) != 0 ? damaged.size() : std::min(kOwn, damaged.size()))] =
            static_cast<std::byte>(data[at + 3]);
    }
    Busy busy;
    busy.mayRefuse = true;
    must(world_snapshot::restore(kTaken.world, projection(), {}, {}, busy.world).has_value());
    const std::vector<world::EntityHandle> kHandles = Taken::handlesOf(busy);
    for (std::size_t at = 0; at + 4 <= size && at < 4 * 32; at += 4) {
        if ((data[at] & 0x40U) != 0) {
            write(busy, kHandles[data[at] % kHandles.size()], data[at + 1], data[at + 2], data[at + 3]);
        }
    }
    world_snapshot::PartReader reader{damaged, kHandles};
    const auto kRead = busy.physics->restorePart(busy.world, reader);
    if (kRead.has_value()) {
        busy.run(2);
        static_cast<void>(busy.capture());
    }
    return 0;
}
