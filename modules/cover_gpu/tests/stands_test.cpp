// The plants the device chooses are those the plain code does: in each
// view's draws as many, each where, as high, turned and colored as the
// stand says, twelve kilometers from the origin; a shadow's by the one
// level that casts; a stand uploaded over several frames is chosen from
// once it is whole; past the most a frame may hold the farthest chunks
// are left out and counted; and into a shadow map go those whose shadow a
// visible place may lie in, and few besides. A machine with no adapter skips, unless
// RAWFRAME_REQUIRE_GPU is set.

#include "rawframe/cover_gpu/asked.h"
#include "rawframe/cover_gpu/stands.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/stand/packed.h"
#include "rawframe/test/device.h"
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
#include <optional>
#include <vector>

using namespace rawframe;
using namespace rawframe::cover_gpu;

namespace {

constexpr std::uint64_t kFrameWait = 60'000'000'000;
constexpr std::size_t kWords = kInstanceBytes / 4;

using test::opened;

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
                          .shadows = {{100, 0x02, 0xA1, false}, {330, 0x03, 0xA2, true}},
                          .solid = {}});
    made.kinds.push_back(
        {.name = "bush", .height = 1.5, .reach = 1, .levels = {{240, 60, 0x04, 0xA2}}, .shadows = {}, .solid = {}});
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
        : device_(&device), stands_(*Stands::create(device)), asked_(*Asked::create(device)), stand_(std::move(stand)),
          views_(std::move(views)), bytes_(bytes) {
    }

    /// A view whose every place is so deep, and which asks the map that is the
    /// stand's last view.
    struct Asking {
        AskingView view;
        float depth = 0;
        AskedMap map;
        /// Whether that view is one beside another, which sees the sky alone.
        bool beside = false;
    };
    std::optional<Asking> asking;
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
        std::vector<AskedMap> maps;
        if (asking.has_value()) {
            RAWFRAME_TRY(asked_->declare(asking->view, {}));
            if (asking->beside) {
                RAWFRAME_TRY(asked_->declareBeside(asking->view));
            }
            maps.push_back(asking->map);
        }
        asks_ = asked_->enabled();
        RAWFRAME_TRY(stands_->declare(planned, kIndices, maps));
        RAWFRAME_TRY(stands_->addPasses(frame));
        if (!stands_->enabled() || asks_ != asking.has_value()) {
            return {};
        }
        if (asks_) {
            RAWFRAME_TRY(see(frame));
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
        if (!stands_->enabled() || asks_ != asking.has_value()) {
            return {};
        }
        mrhiDevice* native = device_->native();
        if (asks_) {
            for (const mrhiPassId kSeen : std::span{seen_}.first(asking->beside ? 2 : 1)) {
                RAWFRAME_EXPECT(mrhiPass_Begin(native, kSeen) == mrhi_success &&
                                mrhiPass_End(native, kSeen) == mrhi_success);
            }
            RAWFRAME_TRY(asked_->record());
            RAWFRAME_TRY(stands_->recordAsked());
        }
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
    /// The views' depths, cleared, and what is asked and chosen by them.
    result::Status see(render::Frame& frame) {
        std::array<std::uint64_t, 2> depths = {cleared(asking->beside ? 0 : asking->depth, seen_[0]), 0};
        if (asking->beside) {
            depths[1] = cleared(asking->depth, seen_[1]);
        }
        RAWFRAME_TRY(asked_->addPasses(frame, std::span{depths}.first(asking->beside ? 2 : 1)));
        return stands_->addAsked(frame, asked_->grids());
    }

    /// A depth as large as the view, `deep` all over, and the pass that clears it.
    std::uint64_t cleared(float deep, mrhiPassId& pass) {
        mrhiTextureDef depthDef = mrhiDefaultTextureDef();
        depthDef.format = mrhi_formatDepth32Float;
        depthDef.width = asking->view.width;
        depthDef.height = asking->view.height;
        mrhiResourceId depth{};
        RAWFRAME_EXPECT(mrhiDeclareTexture(device_->native(), &depthDef, &depth) == mrhi_success);
        mrhiPassDef def = mrhiDefaultPassDef();
        def.depthTarget = mrhiDepthTarget{.resource = depth,
                                          .mip = 0,
                                          .layer = 0,
                                          .depthLoad = mrhi_loadClear,
                                          .depthStore = mrhi_storeKeep,
                                          .clearDepth = deep,
                                          .stencilLoad = mrhi_loadKeep,
                                          .stencilStore = mrhi_storeKeep,
                                          .clearStencil = 0,
                                          .readOnly = false};
        RAWFRAME_EXPECT(mrhiAddPass(device_->native(), &def, &pass) == mrhi_success);
        return render::requestKey(depth.index1, depth.generation);
    }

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
    std::unique_ptr<Asked> asked_;
    bool asks_ = false;
    std::array<mrhiPassId, 2> seen_{};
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
                const stand::PackedShadow* const kCast = stand::castAt(kKind, view.falls);
                if (kCast != nullptr && meters < static_cast<double>(kKind.shadows.back().to)) {
                    meshes[kCast->mesh] = 0;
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
    // The one map takes the outline, whose shadows fall far off.
    const std::vector<StandView> kViews = {
        {.view = seen(kEye), .larger = 1.25F},
        {.view = shadows, .shadow = true, .falls = 300, .toLight = {-0.48F, 0.6F, 0.64F}}};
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
                // An outline's flat side is toward the light.
                const float kCosine = kViews[view].shadow ? 0.8F : std::cos(kStanding.turn);
                const float kSine = kViews[view].shadow ? -0.6F : std::sin(kStanding.turn);
                RAWFRAME_EXPECT(std::abs(instance[0] - (kCosine * kStanding.wide)) < 0.001F &&
                                std::abs(instance[2] - (kSine * kStanding.wide)) < 0.001F &&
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

RAWFRAME_TEST(AMapTakesThePlantsWhoseShadowIsSeen) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    const auto kWood = wood(20'000);
    // A view along +Z of a wall 80 meters off, 134 wide, in a map 480 meters
    // wide whose sun stands behind the eye.
    constexpr std::uint32_t kSide = 64;
    constexpr float kFar = 80;
    constexpr float kHalf = 240;
    constexpr float kDeep = 1200;
    const float kWide = std::tan(0.7F);
    const std::array<double, 3> kEye = {12'500, 38, -7'500};
    const std::array<double, 3> kToSun = {0.36, 0.48, -0.8};
    const std::array<double, 3> kAcross = {0.8, 0.0, 0.36};
    const double kLong = std::hypot(kAcross[0], kAcross[2]);
    const std::array<double, 3> kRight = {kAcross[0] / kLong, 0, kAcross[2] / kLong};
    const std::array<double, 3> kUp = {(kToSun[1] * kRight[2]) - (kToSun[2] * kRight[1]),
                                       (kToSun[2] * kRight[0]) - (kToSun[0] * kRight[2]),
                                       (kToSun[0] * kRight[1]) - (kToSun[1] * kRight[0])};
    const auto kAlong = [](const std::array<double, 3>& way, const std::array<double, 3>& place) {
        return (way[0] * place[0]) + (way[1] * place[1]) + (way[2] * place[2]);
    };
    Chooser::Asking asking{.view = {.count = 1,
                                    .forward = {0, 0, 1},
                                    .ends = {500, 0, 0, 0},
                                    .distance = 500,
                                    .width = kSide,
                                    .height = kSide},
                           .depth = 0.1F / kFar};
    // Clip space's x is the World's, for an eye that looks along +Z as here; its
    // depth is a tenth of a meter over how far ahead a place is.
    asking.view.toPoint = {kWide, 0, 0, 0, 0, kWide, 0, 0, 0, 0, 0, 10, 0, 0, 1, 0};
    std::array<float, 16>& map = asking.map.toMap;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        map.at(axis * 4) = static_cast<float>(kRight.at(axis)) / kHalf;
        map.at((axis * 4) + 1) = static_cast<float>(kUp.at(axis)) / kHalf;
        map.at((axis * 4) + 2) = static_cast<float>(kToSun.at(axis)) / kDeep;
    }
    map[14] = 0.5F;
    map[15] = 1;
    asking.view.maps[0] = map;
    const std::vector<StandView> kViews = {{.view = {.eye = kEye}, .shadow = true}};
    Chooser chooser{*kDevice, kWood, kViews};
    chooser.asking = asking;
    if (!chose(*kDevice, chooser)) {
        RAWFRAME_EXPECT(false);
        return;
    }
    const std::vector<float> kInstances = chooser.instances();
    const std::vector<std::uint32_t> kArguments = chooser.arguments();
    std::map<std::uint32_t, int> found;
    for (std::size_t range = 0; range < chooser.planned.ranges.size(); ++range) {
        for (std::uint32_t at = 0; at < kArguments[(range * 5) + 1]; ++at) {
            const float* instance = &kInstances[(std::size_t{chooser.planned.ranges[range].first} + at) * kWords];
            const auto kByte = [](float light) {
                const float kWritten =
                    light <= 0.0031308F ? light * 12.92F : (1.055F * std::pow(light, 1 / 2.4F)) - 0.055F;
                return static_cast<std::uint32_t>(std::lround(kWritten * 255));
            };
            ++found[(kByte(instance[12]) << 16U) | (kByte(instance[13]) << 8U) | kByte(instance[14])];
        }
    }
    // A plant that stands between the sun and any place of the wall is there.
    const std::map<std::uint32_t, Expected> kAll = expected(*kWood, kViews[0]);
    std::size_t shading = 0;
    std::size_t missing = 0;
    for (const auto& [kColor, kOf] : kAll) {
        const stand::PackedKind& kKind = kWood->kinds[kOf.standing.kind];
        const double kHigh = static_cast<double>(kKind.height * kOf.standing.high);
        const double kBound = std::hypot(static_cast<double>(kKind.reach * kOf.standing.wide), kHigh / 2);
        bool shades = false;
        for (std::uint32_t pixel = 0; pixel < kSide * kSide && !shades; ++pixel) {
            const auto kOn = [](std::uint32_t at) {
                return (((2 * static_cast<double>(at)) + 1) / kSide) - 1;
            };
            const std::array<double, 3> kFrom = {kOf.at[0] - (kOn(pixel % kSide) * static_cast<double>(kWide) * kFar),
                                                 kOf.at[1] + (kHigh / 2) +
                                                     (kOn(pixel / kSide) * static_cast<double>(kWide) * kFar),
                                                 kOf.at[2] - static_cast<double>(kFar)};
            shades = std::hypot(kAlong(kRight, kFrom), kAlong(kUp, kFrom)) < kBound && kAlong(kToSun, kFrom) > -kBound;
        }
        shading += shades ? 1 : 0;
        missing += shades && !kOf.edge && !kOf.meshes.empty() && !found.contains(kColor) ? 1 : 0;
    }
    std::printf(
        "of %zu plants %zu shade what is seen, %zu are drawn, %zu miss\n", kAll.size(), shading, found.size(), missing);
    RAWFRAME_EXPECT(shading > 100 && missing == 0 && found.size() < 3 * shading && found.size() * 3 < kAll.size());
    // As a mirror asks for what it shows, beside a view that sees none of it.
    Chooser mirrored{*kDevice, kWood, kViews};
    mirrored.asking = asking;
    mirrored.asking->beside = true;
    RAWFRAME_EXPECT(chose(*kDevice, mirrored) && mirrored.arguments() == kArguments);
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
    // Of two eyes in one plan each has its own chunks.
    const std::array<StandView, 2> kBoth = {kFar[0], kViews[0]};
    const StandPlan kTwo = standsPlanned(kAt, kBoth, {}, 1U << 20U);
    RAWFRAME_EXPECT(kTwo.batches.size() == 1 && kTwo.batches.at(0).chunks == kFull.chunks);
}
