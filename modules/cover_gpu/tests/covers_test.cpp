// The clumps the device grows are those the plain code has: as many in each
// draw, each where, as high and turned as it says, on two terrains twelve
// kilometers from the origin; held to the room a draw has; and none on a
// ground whose textures are not there. A machine with no adapter skips,
// unless RAWFRAME_REQUIRE_GPU is set.

#include "fields.h"
#include "rawframe/cover/placement.h"
#include "rawframe/cover_gpu/covers.h"
#include "rawframe/render/device.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/textures.h"
#include "rawframe/render/uploads.h"
#include "rawframe/terrain/pictures.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <memory>
#include <optional>
#include <vector>

using namespace rawframe;
using namespace rawframe::cover_gpu;

namespace {

constexpr std::uint64_t kFrameWait = 60'000'000'000;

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

mrhiAccess wholeOf(std::uint64_t key, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resourceOf(key),
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

/// Grows a plan and reads back what it made.
class Grower final : public render::FrameRecorder {
public:
    explicit Grower(render::Device& device)
        : device_(&device), textures_(*render::DeviceTextures::create(device)), covers_(*Covers::create(device)) {
    }

    /// The grounds, whose textures are uploaded the first time.
    void on(std::span<const terrain::Pictures> pictures) {
        images_.clear();
        for (const terrain::Pictures& each : pictures) {
            std::vector<std::shared_ptr<const texture::Texture>>& images = images_.emplace_back();
            images.push_back(std::make_shared<const texture::Texture>(each.height));
            for (const texture::Texture& weights : each.weights) {
                images.push_back(std::make_shared<const texture::Texture>(weights));
            }
        }
    }

    void grow(const Plan& plan) {
        plan_ = &plan;
        grown_ = false;
    }

    /// Alone in its frames, it shares them with nobody.
    void plan(render::UploadBudget& /*uploads*/) override {
    }

    result::Status declare(render::Frame& frame) override {
        mrhiDevice* native = device_->native();
        share_ = render::UploadShare{std::uint64_t{1} << 26U};
        textures_->begin(share_);
        std::vector<std::vector<std::uint64_t>> held;
        std::uint64_t id = 1;
        for (const auto& images : images_) {
            for (const auto& image : images) {
                RAWFRAME_EXPECT(textures_->choose(id++, image));
            }
        }
        RAWFRAME_TRY(textures_->import());
        std::vector<mrhiAccess> writes;
        for (const std::uint64_t kEach : textures_->uploading()) {
            writes.push_back(wholeOf(kEach, mrhi_accessCopyDestination));
        }
        upload_.reset();
        if (!writes.empty()) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.passClass = mrhi_passTransfer;
            def.accesses = writes.data();
            def.accessCount = static_cast<std::uint32_t>(writes.size());
            mrhiPassId made{};
            RAWFRAME_EXPECT(mrhiAddPass(native, &def, &made) == mrhi_success);
            upload_ = made;
        }
        std::vector<GroundTextures> grounds;
        id = 1;
        for (const auto& images : images_) {
            GroundTextures& ground = grounds.emplace_back();
            ground.height = textures_->resource(id++);
            for (std::size_t each = 1; each < images.size(); ++each) {
                ground.weights[each - 1] = textures_->resource(id++);
            }
        }
        const std::vector<Indices> kIndices(plan_->ranges.size(), Indices{.count = 12, .first = 6});
        const std::vector<std::uint8_t> kUsable(images_.size(), 1);
        RAWFRAME_TRY(covers_->declare(*plan_, kIndices, kUsable));
        RAWFRAME_TRY(covers_->addPasses(frame, grounds));
        if (!covers_->enabled()) {
            return {};
        }
        const std::array<mrhiAccess, 2> kReads = {wholeOf(covers_->instances(), mrhi_accessCopySource),
                                                  wholeOf(covers_->arguments(), mrhi_accessCopySource)};
        mrhiPassDef def = mrhiDefaultPassDef();
        def.passClass = mrhi_passTransfer;
        def.accesses = kReads.data();
        def.accessCount = kReads.size();
        def.neverCull = true;
        RAWFRAME_EXPECT(mrhiAddPass(native, &def, &read_) == mrhi_success);
        return {};
    }

    result::Status record(render::Frame& /*frame*/) override {
        mrhiDevice* native = device_->native();
        if (upload_.has_value()) {
            RAWFRAME_EXPECT(mrhiPass_Begin(native, *upload_) == mrhi_success);
            RAWFRAME_TRY(textures_->write(render::requestKey(upload_->index1, upload_->generation)));
            RAWFRAME_EXPECT(mrhiPass_End(native, *upload_) == mrhi_success);
        }
        if (!covers_->enabled()) {
            return {};
        }
        RAWFRAME_TRY(covers_->record());
        RAWFRAME_EXPECT(mrhiPass_Begin(native, read_) == mrhi_success);
        RAWFRAME_EXPECT(mrhiPass_ReadBuffer(native,
                                            read_,
                                            resourceOf(covers_->instances()),
                                            0,
                                            std::uint64_t{plan_->instances} * kInstanceBytes,
                                            &instancesRead_) == mrhi_success);
        RAWFRAME_EXPECT(mrhiPass_ReadBuffer(native,
                                            read_,
                                            resourceOf(covers_->arguments()),
                                            0,
                                            std::uint64_t{plan_->ranges.size()} * kArgumentBytes,
                                            &argumentsRead_) == mrhi_success);
        RAWFRAME_EXPECT(mrhiPass_End(native, read_) == mrhi_success);
        grown_ = true;
        return {};
    }

    void ended(bool submitted) noexcept override {
        textures_->ended(submitted);
    }

    [[nodiscard]] bool grown() const noexcept {
        return grown_;
    }

    [[nodiscard]] std::vector<float> instances() {
        return taken<float>(instancesRead_, std::size_t{plan_->instances} * kInstanceBytes);
    }

    [[nodiscard]] std::vector<std::uint32_t> arguments() {
        return taken<std::uint32_t>(argumentsRead_, plan_->ranges.size() * kArgumentBytes);
    }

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
    render::UploadShare share_{0};
    std::unique_ptr<render::DeviceTextures> textures_;
    std::unique_ptr<Covers> covers_;
    std::vector<std::vector<std::shared_ptr<const texture::Texture>>> images_;
    const Plan* plan_ = nullptr;
    std::optional<mrhiPassId> upload_;
    mrhiPassId read_{};
    mrhiRequestId instancesRead_{};
    mrhiRequestId argumentsRead_{};
    bool grown_ = false;
};

/// Frames made until the plan is grown; whether it was.
bool grown(render::Framer& framer, Grower& grower, const Plan& plan, int attempts = 1000) {
    const std::array<render::FrameRecorder*, 1> kRecorders = {&grower};
    grower.grow(plan);
    for (int attempt = 0; attempt < attempts && !grower.grown(); ++attempt) {
        RAWFRAME_EXPECT(framer.finish(kFrameWait).has_value());
        const auto kMade = framer.make(kRecorders, {.width = 16, .height = 16, .timed = true});
        RAWFRAME_EXPECT(kMade.has_value());
        if (!kMade.has_value()) {
            std::printf("%s\n", std::string{kMade.error().description()}.c_str());
            for (const auto& each : kMade.error().context()) {
                std::printf("  %s: %s\n", std::string{each.key}.c_str(), std::string{each.value}.c_str());
            }
            return false;
        }
    }
    RAWFRAME_EXPECT(framer.finish(kFrameWait).has_value() && framer.done().has_value());
    return grower.grown();
}

constexpr std::size_t kWords = kInstanceBytes / 4;

} // namespace

namespace {

/// How far `clump` is inside a view, as the shader asks: by its middle, and
/// as far outside as it is high, and a cell.
double insideOf(const View& view, const cover::Clump& clump, double cell) {
    double inside = 1e9;
    for (std::uint32_t plane = 0; plane < view.planeCount; ++plane) {
        const std::array<float, 4>& kPlane = view.planes.at(plane);
        inside =
            std::min(inside,
                     (static_cast<double>(kPlane[0]) * (clump.x - view.eye[0])) +
                         (static_cast<double>(kPlane[1]) *
                          (static_cast<double>(clump.y) + (static_cast<double>(clump.height) / 2) - view.eye[1])) +
                         (static_cast<double>(kPlane[2]) * (clump.z - view.eye[2])) + static_cast<double>(kPlane[3]) +
                         static_cast<double>(clump.height) + (cell * std::max(1.0, static_cast<double>(clump.width))));
    }
    return inside;
}

/// The model's rows undone by the normals': their product is one.
bool undoes(const float* instance) {
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            float made = 0;
            for (std::size_t each = 0; each < 3; ++each) {
                made += instance[12 + (row * 3) + each] * instance[(each * 4) + column];
            }
            if (std::abs(made - (row == column ? 1.0F : 0.0F)) > 0.001F) {
                return false;
            }
        }
    }
    return true;
}

/// Grows the fixture's field as `kView` sees it, and holds every clump of
/// every draw to the plain code's; how many were out of view.
std::size_t holdToPlain(render::Device& device, const View& kView) {
    const cover::Cover kCover = cover_fixture::field();
    const std::array<terrain::Terrain, 2> kTerrains = {cover_fixture::hills(0, 33, 2, true),
                                                       cover_fixture::hills(64, 33, 2, false)};
    const std::array<terrain::Pictures, 2> kPictures = {terrain::picturesOf({.terrain = kTerrains[0], .seams = {}}),
                                                        terrain::picturesOf({.terrain = kTerrains[1], .seams = {}})};
    const std::array<GroundAt, 2> kGrounds = {GroundAt{.position = {12'000, 30, -40}, .terrain = &kTerrains[0]},
                                              GroundAt{.position = {12'064, 30, -40}, .terrain = &kTerrains[1]}};
    const std::vector<cover::Cleared> kLines = {
        {.points = {{12'000, -20}, {12'050, -14}, {12'128, -20}}, .meters = 3.55}};
    const std::array<Shown, 1> kShown = {Shown{.cover = &kCover, .lines = kLines}};
    const Plan kPlan = planned(
        kShown,
        kGrounds,
        kView,
        [](std::uint64_t material) {
            return material == 0xA1 ? 5U : 6U;
        },
        1U << 18U);
    auto framer = render::Framer::create(device);
    RAWFRAME_EXPECT(framer.has_value());
    Grower grower{device};
    grower.on(kPictures);
    if (!grown(**framer, grower, kPlan)) {
        RAWFRAME_EXPECT(false);
        return 0;
    }
    const std::vector<float> kInstances = grower.instances();
    const std::vector<std::uint32_t> kArguments = grower.arguments();
    const cover_fixture::TerrainGround kGround{kGrounds, cover::layersOf(kCover)};
    // Each range: its ring, its kind, and its material's place.
    struct Of {
        std::uint32_t ring;
        std::uint32_t kind;
        float material;
    };
    const std::array<Of, 5> kOf = {{{0, 0, 5}, {0, 0, 6}, {0, 1, 6}, {1, 0, 5}, {1, 2, 6}}};
    std::size_t hidden = 0;
    for (std::size_t range = 0; range < kOf.size(); ++range) {
        const double kCell = kCover.rings[kOf[range].ring].cell;
        std::vector<const cover::Clump*> expected;
        const std::vector<cover::Clump> kClumps =
            cover::clumpsAround(kCover, kOf[range].ring, kView.eye, kGround, kLines);
        for (const cover::Clump& clump : kClumps) {
            if (clump.kind != kOf[range].kind) {
                continue;
            }
            // Within a millimeter of the edge it may fall either way.
            if (insideOf(kView, clump, kCell) >= -0.001) {
                expected.push_back(&clump);
            } else {
                ++hidden;
            }
        }
        const std::uint32_t kCount = kArguments[(range * 5) + 1];
        RAWFRAME_EXPECT(kArguments[range * 5] == 12 && kArguments[(range * 5) + 2] == 6 &&
                        kArguments[(range * 5) + 3] == 0 && kArguments[(range * 5) + 4] == 0);
        // What is on the very edge of a rule may fall either way.
        const auto kApart = static_cast<std::int64_t>(expected.size() / 500) + 1;
        RAWFRAME_EXPECT(expected.size() > 20 && kCount <= kPlan.ranges[range].room);
        RAWFRAME_EXPECT(std::abs(static_cast<std::int64_t>(kCount) - static_cast<std::int64_t>(expected.size())) <=
                        kApart);
        std::int64_t strays = 0;
        double furthest = 0;
        for (std::uint32_t at = 0; at < std::min(kCount, kPlan.ranges[range].room); ++at) {
            const float* instance = &kInstances[(std::size_t{kPlan.ranges[range].first} + at) * kWords];
            const double kX = instance[3] + kView.eye[0];
            const double kY = instance[7] + kView.eye[1];
            const double kZ = instance[11] + kView.eye[2];
            const cover::Clump* same = nullptr;
            double nearest = 0.01;
            for (const cover::Clump* clump : expected) {
                const double kOff = std::hypot(clump->x - kX, clump->z - kZ);
                if (kOff < nearest) {
                    nearest = kOff;
                    same = clump;
                }
            }
            if (same == nullptr) {
                ++strays;
                continue;
            }
            furthest = std::max({furthest, nearest, std::abs(same->y - kY)});
            // As high, and turned as the plain code turns it.
            const auto kWide = static_cast<double>(same->width);
            RAWFRAME_EXPECT(std::abs(instance[5] - same->height) < 0.001);
            RAWFRAME_EXPECT(std::abs(instance[0] - (std::cos(same->yaw) * kWide)) < 0.002 &&
                            std::abs(instance[2] - (std::sin(same->yaw) * kWide)) < 0.002);
            RAWFRAME_EXPECT(instance[37] == kOf[range].material && instance[21] == 1 && instance[25] == instance[0] &&
                            instance[36] == instance[11]);
            // Slid along the ground, by its height and not its width.
            const std::array<double, 2> kSlope = kGround.slopeAt(same->x, same->z);
            RAWFRAME_EXPECT(std::abs(instance[4] - ((kSlope[0] * instance[0]) + (kSlope[1] * instance[8]))) < 0.001 &&
                            std::abs(instance[6] - ((kSlope[0] * instance[2]) + (kSlope[1] * instance[10]))) < 0.001 &&
                            undoes(instance));
        }
        std::printf("range %zu: %u grown, %zu expected, %d strays, %.6f m off at most\n",
                    range,
                    kCount,
                    expected.size(),
                    static_cast<int>(strays),
                    furthest);
        RAWFRAME_EXPECT(strays <= kApart && furthest < 0.002);
    }
    return hidden;
}

} // namespace

RAWFRAME_TEST(TheDeviceGrowsTheClumpsThePlainCodeHas) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    View view{.eye = {12'055.25, 36, -10.5}};
    RAWFRAME_EXPECT(holdToPlain(*kDevice, view) == 0);
    // Seen between two planes and from above a third: those the shader
    // itself takes away are the ones the plain rule does, and no others.
    const auto kWide = static_cast<float>(std::sin(0.8));
    const auto kDeep = static_cast<float>(std::cos(0.8));
    view.planes = {{{kDeep, 0, kWide, 0}, {-kDeep, 0, kWide, 0}, {0, 1, 0, 4.5F}}};
    view.planeCount = 3;
    RAWFRAME_EXPECT(holdToPlain(*kDevice, view) > 1000);
}

RAWFRAME_TEST(ADrawIsHeldToItsRoomAndAGroundWithoutTexturesGrowsNothing) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    const cover::Cover kCover = cover_fixture::field();
    const terrain::Terrain kHills = cover_fixture::hills(0, 65, 2, false);
    const std::array<terrain::Pictures, 1> kPictures = {terrain::picturesOf({.terrain = kHills, .seams = {}})};
    const std::array<GroundAt, 1> kGrounds = {GroundAt{.terrain = &kHills}};
    const std::array<Shown, 1> kShown = {Shown{.cover = &kCover, .lines = {}}};
    const View kView{.eye = {64, 6, 64}};
    // Less room than the plan gives, as chance might need once.
    Plan plan = planned(kShown, kGrounds, kView, {}, 1U << 18U);
    for (std::size_t range = 0; range < plan.ranges.size(); ++range) {
        plan.ranges[range].room = range == 0 ? 100 : 0;
        plan.words[(range * 4) + 1] = plan.ranges[range].room;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    Grower grower{*kDevice};
    grower.on(kPictures);
    RAWFRAME_EXPECT(grown(**framer, grower, plan));
    const std::vector<std::uint32_t> kArguments = grower.arguments();
    RAWFRAME_EXPECT(kArguments[1] == 100 && kArguments[6] == 0 && kArguments[11] == 0);
    static_cast<void>(grower.instances());
    grower.on({});
    RAWFRAME_EXPECT(!grown(**framer, grower, plan, 3));
}
