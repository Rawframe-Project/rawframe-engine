// The plants the device chooses are those the plain code does: in each
// view's draws as many, each where, as high, turned and colored as the
// stand says, twelve kilometers from the origin; a shadow's by the one
// level that casts; a stand uploaded over several frames is chosen from
// once it is whole; and past the most a frame may hold the farthest chunks
// are left out and counted. A machine with no adapter skips, unless
// RAWFRAME_REQUIRE_GPU is set.

#include "rawframe/cover_gpu/stands.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/stand/packed.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <memory>
#include <vector>

using namespace rawframe;
using namespace rawframe::cover_gpu;

namespace {

constexpr std::uint64_t kFrameWait = 60'000'000'000;
constexpr std::size_t kWords = kInstanceBytes / 4;

std::unique_ptr<render::Device> opened() {
    auto device = render::Device::request({.adapters = render::Adapters::Any});
    RAWFRAME_EXPECT(device.has_value());
    for (int poll = 0; device.has_value() && poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value()) {
            const char* kRequired = std::getenv("RAWFRAME_REQUIRE_GPU");
            RAWFRAME_EXPECT(kRequired == nullptr || kRequired[0] == '\0');
            std::puts("skip: no adapter");
            return nullptr;
        }
        if (*kOpen) {
            return std::move(*device);
        }
    }
    RAWFRAME_EXPECT(false);
    return nullptr;
}

mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

mrhiAccess copied(std::uint64_t key) noexcept {
    return mrhiAccess{
        .resource = resourceOf(key),
        .kind = mrhi_accessCopySource,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

/// A wood of two kinds over a kilometer, `count` plants, each of a color of
/// its own.
std::shared_ptr<const stand::Packed> wood(std::uint32_t count) {
    stand::Stand made;
    made.kinds.push_back({.name = "oak",
                          .height = 14,
                          .reach = 6.5,
                          .levels = {{52, 6, 0x01, 0xA1}, {174, 16, 0x02, 0xA1}, {600, 80, 0x03, 0xA2}},
                          .shadow = stand::Shadow{1, 330}});
    made.kinds.push_back({.name = "bush", .height = 1.5, .reach = 1, .levels = {{240, 60, 0x04, 0xA2}}, .shadow = {}});
    std::uint32_t state = 11;
    const auto kDrawn = [&state] {
        state = (state * 1664525U) + 1013904223U;
        return static_cast<double>(state >> 8U) / 16777216.0;
    };
    for (std::uint32_t each = 0; each < count; ++each) {
        const double kX = kDrawn() * 1000;
        made.plants.push_back({.kind = each % 4 == 0 ? 1U : 0U,
                               .at = {kX, 12 * std::sin(kX / 60), kDrawn() * 1000},
                               .turn = kDrawn() * 359,
                               .high = 0.4 + kDrawn(),
                               .wide = 0.4 + kDrawn(),
                               .color = each});
    }
    return std::make_shared<const stand::Packed>(stand::packed(made));
}

/// Four planes round `forward`, whose inside is within about 40 degrees of
/// it, across and up.
View seen(const std::array<double, 3>& eye) {
    const auto kWide = static_cast<float>(std::sin(0.7));
    const auto kDeep = static_cast<float>(std::cos(0.7));
    return {.eye = eye,
            .planes = {{{kDeep, 0, kWide, 0}, {-kDeep, 0, kWide, 0}, {0, kDeep, kWide, 0}, {0, -kDeep, kWide, 0}}},
            .planeCount = 4};
}

float linear(std::uint32_t eight) {
    const float kWritten = static_cast<float>(eight) / 255;
    return kWritten <= 0.04045F ? kWritten / 12.92F : std::pow((kWritten + 0.055F) / 1.055F, 2.4F);
}

/// Chooses from one stand as a plan made each frame says, and reads back
/// what it chose.
class Chooser final : public render::FrameRecorder {
public:
    Chooser(render::Device& device,
            std::shared_ptr<const stand::Packed> stand,
            std::vector<StandView> views,
            std::uint64_t bytes = std::uint64_t{1} << 30U)
        : device_(&device), stands_(*Stands::create(device)), stand_(std::move(stand)), views_(std::move(views)),
          bytes_(bytes) {
    }

    StandPlan planned;
    /// Frames that had not all of the stand.
    int waited = 0;
    bool chosen = false;

    /// Alone in its frames, it shares them with nobody.
    void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
    }

    result::Status declare(render::Frame& frame) override {
        chosen = false;
        render::UploadShare share{bytes_};
        const std::array<std::shared_ptr<const stand::Packed>, 1> kShown = {stand_};
        const bool kWhole = stands_->whole(*stand_);
        const std::array<StandAt, 1> kAt = {StandAt{.position = kPlace, .stand = stand_.get()}};
        waited += kWhole ? 0 : 1;
        planned = standsPlanned(
            kAt,
            kWhole ? std::span<const StandView>{views_} : std::span<const StandView>{},
            [](std::uint64_t material) {
                return material == 0xA1 ? 5U : 6U;
            },
            1U << 20U);
        const std::vector<Indices> kIndices(planned.ranges.size(), Indices{.count = 12, .first = 6});
        RAWFRAME_TRY(stands_->hold(kShown, share));
        RAWFRAME_TRY(stands_->declare(planned, kIndices));
        RAWFRAME_TRY(stands_->addPasses(frame));
        if (!stands_->enabled()) {
            return {};
        }
        const std::array<mrhiAccess, 2> kReads = {copied(stands_->instances()), copied(stands_->arguments())};
        mrhiPassDef def = mrhiDefaultPassDef();
        def.passClass = mrhi_passTransfer;
        def.accesses = kReads.data();
        def.accessCount = kReads.size();
        def.neverCull = true;
        RAWFRAME_EXPECT(mrhiAddPass(device_->native(), &def, &read_) == mrhi_success);
        return {};
    }

    result::Status record(render::Frame& /*frame*/) override {
        RAWFRAME_TRY(stands_->record());
        if (!stands_->enabled()) {
            return {};
        }
        mrhiDevice* native = device_->native();
        RAWFRAME_EXPECT(mrhiPass_Begin(native, read_) == mrhi_success);
        RAWFRAME_EXPECT(mrhiPass_ReadBuffer(native,
                                            read_,
                                            resourceOf(stands_->instances()),
                                            0,
                                            std::uint64_t{planned.instances} * kInstanceBytes,
                                            &instancesRead_) == mrhi_success);
        RAWFRAME_EXPECT(mrhiPass_ReadBuffer(native,
                                            read_,
                                            resourceOf(stands_->arguments()),
                                            0,
                                            std::uint64_t{planned.ranges.size()} * kArgumentBytes,
                                            &argumentsRead_) == mrhi_success);
        RAWFRAME_EXPECT(mrhiPass_End(native, read_) == mrhi_success);
        chosen = true;
        return {};
    }

    void ended(bool submitted) noexcept override {
        stands_->ended(submitted);
    }

    [[nodiscard]] std::vector<float> instances() {
        return taken<float>(instancesRead_, std::size_t{planned.instances} * kInstanceBytes);
    }
    [[nodiscard]] std::vector<std::uint32_t> arguments() {
        return taken<std::uint32_t>(argumentsRead_, planned.ranges.size() * kArgumentBytes);
    }

    static constexpr std::array<double, 3> kPlace = {12'000, 30, -8'000};

private:
    template <typename Word> std::vector<Word> taken(mrhiRequestId request, std::size_t bytes) {
        device_->pump();
        RAWFRAME_EXPECT(device_->answer(render::requestKey(request.index1, request.generation)).has_value());
        std::vector<Word> made(bytes / sizeof(Word));
        std::size_t read = 0;
        RAWFRAME_EXPECT(mrhiRequest_TakeReadback(device_->native(), request, made.data(), bytes, &read) ==
                            mrhi_success &&
                        read == bytes);
        return made;
    }

    render::Device* device_;
    std::unique_ptr<Stands> stands_;
    std::shared_ptr<const stand::Packed> stand_;
    std::vector<StandView> views_;
    std::uint64_t bytes_;
    mrhiPassId read_{};
    mrhiRequestId instancesRead_{};
    mrhiRequestId argumentsRead_{};
};

/// Frames made until one chose; whether one did.
bool chose(render::Device& device, Chooser& chooser) {
    auto framer = render::Framer::create(device);
    RAWFRAME_EXPECT(framer.has_value());
    const std::array<render::FrameRecorder*, 1> kRecorders = {&chooser};
    for (int attempt = 0; attempt < 1000 && !chooser.chosen; ++attempt) {
        RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value());
        const auto kMade = (*framer)->make(kRecorders, {.width = 16, .height = 16, .timed = true});
        RAWFRAME_EXPECT(kMade.has_value());
        if (!kMade.has_value()) {
            std::printf("%s\n", std::string{kMade.error().description()}.c_str());
            for (const auto& each : kMade.error().context()) {
                std::printf("  %s: %s\n", std::string{each.key}.c_str(), std::string{each.value}.c_str());
            }
            return false;
        }
    }
    RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value() && (*framer)->done().has_value());
    return chooser.chosen;
}

/// A plant as the plain code draws it in a view, by its color: each mesh it
/// has, with the pixels of 64 that are its own or, from 64 on, are not; and
/// whether it is so near a rule's edge that it may fall either way.
struct Expected {
    stand::Standing standing;
    std::array<double, 3> at{};
    std::map<std::uint64_t, float> meshes;
    bool edge = false;
};

std::map<std::uint32_t, Expected> expected(const stand::Packed& packed, const StandView& view) {
    std::map<std::uint32_t, Expected> made;
    for (std::size_t each = 0; each < packed.plants.size(); ++each) {
        const stand::Standing kStanding =
            stand::standingOf(packed.chunks[each / stand::kChunkPlants], packed.plants[each]);
        const stand::PackedKind& kKind = packed.kinds[kStanding.kind];
        std::array<double, 3> at{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            at.at(axis) =
                static_cast<double>(kStanding.at.at(axis)) + Chooser::kPlace.at(axis) - view.view.eye.at(axis);
        }
        const double kAway = std::hypot(at[0], at[1], at[2]);
        const auto kMeshes = [&](double meters) {
            std::map<std::uint64_t, float> meshes;
            if (view.shadow) {
                if (kKind.shadowLevel.has_value() && meters < static_cast<double>(kKind.shadowTo)) {
                    meshes[kKind.levels[*kKind.shadowLevel].mesh] = 0;
                }
                return meshes;
            }
            const auto kShown = stand::shownAt(kKind, static_cast<float>(meters) / view.larger);
            if (!kShown.has_value()) {
                return meshes;
            }
            const float kPixels = kShown->share < 1 ? std::min(std::floor(kShown->share * 63) + 1, 63.0F) : 0;
            meshes[kKind.levels[kShown->level].mesh] = kPixels;
            if (kPixels > 0 && kShown->level + 1 < kKind.levels.size()) {
                meshes[kKind.levels[kShown->level + 1].mesh] = kPixels + 64;
            }
            return meshes;
        };
        const auto kHere = kMeshes(kAway);
        const double kHigh = static_cast<double>(kKind.height * kStanding.high);
        const double kBound = std::hypot(static_cast<double>(kKind.reach * kStanding.wide), kHigh / 2);
        double inside = kBound;
        for (std::uint32_t plane = 0; plane < view.view.planeCount; ++plane) {
            const auto& kPlane = view.view.planes.at(plane);
            inside = std::min(inside,
                              (static_cast<double>(kPlane[0]) * at[0]) +
                                  (static_cast<double>(kPlane[1]) * (at[1] + (kHigh / 2))) +
                                  (static_cast<double>(kPlane[2]) * at[2]) + static_cast<double>(kPlane[3]) + kBound);
        }
        const bool kEdge = std::abs(inside) < 0.01 || kMeshes(kAway - 0.01) != kMeshes(kAway + 0.01);
        if ((!kHere.empty() && inside >= 0) || kEdge) {
            made.emplace(kStanding.color, Expected{.standing = kStanding, .at = at, .meshes = kHere, .edge = kEdge});
        }
    }
    return made;
}

} // namespace

RAWFRAME_TEST(TheDeviceChoosesThePlantsThePlainCodeDoes) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    const auto kWood = wood(20'000);
    const std::array<double, 3> kEye = {12'480, 38, -7'600};
    // The camera's view; and a shadow's, from the other side.
    View shadows = seen(kEye);
    for (std::uint32_t each = 0; each < shadows.planeCount; ++each) {
        shadows.planes.at(each)[2] = -shadows.planes.at(each)[2];
        shadows.planes.at(each)[3] = 40;
    }
    // Through a lens a little longer than what the distances are for.
    const std::vector<StandView> kViews = {{.view = seen(kEye), .larger = 1.25F}, {.view = shadows, .shadow = true}};
    // A tenth of the plants' bytes a frame.
    Chooser chooser{*kDevice, kWood, kViews, 32 * 1024};
    if (!chose(*kDevice, chooser)) {
        RAWFRAME_EXPECT(false);
        return;
    }
    RAWFRAME_EXPECT(chooser.waited >= 9 && chooser.planned.leftOut == 0);
    const std::vector<float> kInstances = chooser.instances();
    const std::vector<std::uint32_t> kArguments = chooser.arguments();
    // Four levels in the camera's view, whole and changing, and one in the
    // shadow's.
    RAWFRAME_EXPECT(chooser.planned.ranges.size() == 9);
    for (std::uint32_t view = 0; view < kViews.size(); ++view) {
        const std::map<std::uint32_t, Expected> kExpected = expected(*kWood, kViews[view]);
        std::map<std::uint32_t, int> found;
        double furthest = 0;
        for (std::size_t range = 0; range < chooser.planned.ranges.size(); ++range) {
            const StandRange& kRange = chooser.planned.ranges[range];
            if (kRange.view != view) {
                continue;
            }
            const std::uint32_t kCount = kArguments[(range * 5) + 1];
            RAWFRAME_EXPECT(kArguments[range * 5] == 12 && kArguments[(range * 5) + 2] == 6 && kCount <= kRange.room &&
                            kCount > 5);
            std::printf("view %u mesh %llu: %u of %u\n",
                        view,
                        static_cast<unsigned long long>(kRange.mesh),
                        kCount,
                        kRange.room);
            for (std::uint32_t at = 0; at < std::min(kCount, kRange.room); ++at) {
                const float* instance = &kInstances[(std::size_t{kRange.first} + at) * kWords];
                // The color is the plant's number, but in linear light.
                const auto kByte = [](float light) {
                    const float kWritten =
                        light <= 0.0031308F ? light * 12.92F : (1.055F * std::pow(light, 1 / 2.4F)) - 0.055F;
                    return static_cast<std::uint32_t>(std::lround(kWritten * 255));
                };
                const std::uint32_t kColor =
                    (kByte(instance[12]) << 16U) | (kByte(instance[13]) << 8U) | kByte(instance[14]);
                const auto kSame = kExpected.find(kColor);
                RAWFRAME_EXPECT(kSame != kExpected.end());
                if (kSame == kExpected.end()) {
                    continue;
                }
                ++found[kColor];
                const Expected& kOf = kSame->second;
                const auto kMesh = kOf.meshes.find(kRange.mesh);
                const float kPixels = kMesh == kOf.meshes.end() ? -1 : kMesh->second;
                const float kPlace = std::floor(instance[28]);
                RAWFRAME_EXPECT(kOf.edge ||
                                (kPixels == (instance[28] - kPlace) * 128 && kRange.shared == (kPixels > 0)));
                furthest = std::max({furthest,
                                     std::abs(static_cast<double>(instance[3]) - kOf.at[0]),
                                     std::abs(static_cast<double>(instance[7]) - kOf.at[1]),
                                     std::abs(static_cast<double>(instance[11]) - kOf.at[2])});
                const stand::Standing& kStanding = kOf.standing;
                RAWFRAME_EXPECT(std::abs(instance[0] - (std::cos(kStanding.turn) * kStanding.wide)) < 0.001F &&
                                std::abs(instance[2] - (std::sin(kStanding.turn) * kStanding.wide)) < 0.001F &&
                                std::abs(instance[5] - kStanding.high) < 0.001F);
                RAWFRAME_EXPECT(std::abs(instance[14] - linear(kColor & 0xFFU)) < 0.001F &&
                                kPlace == (kRange.material == 0xA1 ? 5.0F : 6.0F));
            }
        }
        // Each once for each of its meshes, but for one on a rule's very edge.
        std::size_t wrong = 0;
        for (const auto& [kColor, kOf] : kExpected) {
            wrong += !kOf.edge && found[kColor] != static_cast<int>(kOf.meshes.size()) ? 1 : 0;
        }
        RAWFRAME_EXPECT(wrong == 0 && furthest < 0.002);
        std::printf("view %u: %zu chosen, %.6f m off at most\n", view, found.size(), furthest);
    }
}

RAWFRAME_TEST(PastTheMostAFrameHoldsTheFarthestPlantsAreLeftOut) {
    const auto kWood = wood(20'000);
    const std::array<StandAt, 1> kAt = {StandAt{.position = Chooser::kPlace, .stand = kWood.get()}};
    const std::array<StandView, 1> kViews = {StandView{.view = {.eye = {12'480, 38, -7'600}}}};
    const StandPlan kAll = standsPlanned(kAt, kViews, {}, 1U << 20U);
    const StandPlan kSome = standsPlanned(kAt, kViews, {}, 2'000);
    RAWFRAME_EXPECT(kAll.leftOut == 0 && kAll.instances > 4'000 && kSome.instances <= 2'000 &&
                    kSome.instances > 1'800 && kSome.leftOut > 2'000);
    // What is kept is the front of what there was, in the same order.
    const StandBatch& kFull = kAll.batches.at(0);
    const StandBatch& kHeld = kSome.batches.at(0);
    RAWFRAME_EXPECT(kHeld.chunks < kFull.chunks);
    for (std::uint32_t word = 0; word < kHeld.chunks * 6; ++word) {
        RAWFRAME_EXPECT(kSome.words[kHeld.choosing.what[0] + word] == kAll.words[kFull.choosing.what[0] + word]);
    }
    // Far from it all, nothing is asked for.
    const std::array<StandView, 1> kFar = {StandView{.view = {.eye = {20'000, 38, -7'600}}}};
    RAWFRAME_EXPECT(standsPlanned(kAt, kFar, {}, 1U << 20U).batches.empty());
}
