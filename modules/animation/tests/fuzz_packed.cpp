// Coverage-guided fuzzing of a cooked clip, which a mod's Build can hold: one that reads
// plays on the skeleton it is for, or is refused. Its samples' hashes are set right first,
// or all that is changed in them would end there.

#include "rawframe/animation/packed.h"
#include "sealed.h"

#include <cstdlib>
#include <span>
#include <vector>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto* const kFrom = reinterpret_cast<const std::byte*>(data);
    std::vector<std::byte> bytes{kFrom, kFrom + size};
    animation::sealSamples(bytes);
    const auto kRead = animation::readPackedClip(bytes);
    if (!kRead.has_value()) {
        return 0;
    }
    const animation::Skeleton kRig{
        .bones = {animation::Bone{.target = {1, 1}, .name = "root", .parent = std::nullopt, .bind = {}},
                  animation::Bone{.target = {1, 2},
                                  .name = "arm",
                                  .parent = animation::BoneIndex{0},
                                  .bind = {.translation = {1, 0, 0}}}}};
    auto pose = animation::bindPose(kRig);
    if (!pose.has_value()) {
        std::abort();
    }
    // A clip's keys would have samples made of them, which takes too long for each input.
    if (kRead->samples == nullptr) {
        return 0;
    }
    const auto kBound = animation::BoundClip::bind(std::make_shared<const animation::Clip>(kRead->clip),
                                                   kRig,
                                                   kRead->clip.skeleton.value_or(base::Bits128{}),
                                                   *pose,
                                                   kRead->samples);
    if (kBound.has_value()) {
        for (const double kTime : {0.0, 0.3, 1.9, 2.0}) {
            kBound->sample(kTime, *pose);
        }
    }
    return 0;
}
