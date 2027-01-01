// Coverage-guided fuzzing of what a checkpoint keeps of the mods' fuel:
// whatever is taken gives its own bytes again, and goes on from tick to tick.

#include "rawframe/schema/registry.h"
#include "rawframe/world_kest/mod_fuel.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const world::World kWorld{*schema::RegistryBuilder{}.freeze()};
    static const world_snapshot::PartWriter::Places kPlaces;
    const std::array<std::shared_ptr<world_kest::SharedFuel>, 2> kFuel = {
        std::make_shared<world_kest::SharedFuel>(100, 3), std::make_shared<world_kest::SharedFuel>(100)};
    world_kest::ModFuelPart part;
    part.add("a/b", kFuel[0]);
    part.add("c/d", kFuel[1]);
    const std::span<const std::byte> kBytes = std::as_bytes(std::span{data, size});
    world_snapshot::PartReader reader{kBytes, {}};
    if (!part.restorePart(kWorld, reader).value_or(false)) {
        return 0;
    }
    world_snapshot::PartWriter again{kPlaces};
    if (!part.capturePart(kWorld, again).has_value() || !std::ranges::equal(again.data(), kBytes)) {
        std::abort();
    }
    for (const auto& kEach : kFuel) {
        const bool kWasAside = kEach->aside();
        const std::uint64_t kNext = kEach->state().tick.value_or(0) + 1;
        if (kEach->left(kNext) != (kEach->aside() ? 0U : 100U) || (kWasAside && !kEach->aside())) {
            std::abort();
        }
    }
    return 0;
}
