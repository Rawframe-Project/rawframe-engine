#include "places.h"

#include "rawframe/base/half.h"
#include "tables.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <maul-rhi/encoder.h>
#include <numbers>
#include <optional>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

using light_volume::kWays;
using light_volume::Vector3;

/// The stride between uniform blocks: no device asks offsets aligned past
/// 256 bytes.
constexpr std::uint64_t kStride = 512;
static_assert(kStride >= sizeof(PlacingBlock) && kStride % 256 == 0);
/// The words a place's sight takes on the device, and the places one
/// workgroup lights, as the shader's entry says.
constexpr std::size_t kSeenWords = 56;
constexpr std::uint32_t kGroup = 64;

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}};
}

/// `way` along the box's axes as the World has it, and back.
Vector3 outOf(const std::array<Vector3, 3>& axes, const Vector3& way) noexcept {
    Vector3 out{};
    for (std::size_t along = 0; along < 3; ++along) {
        out[along] = (axes[0][along] * way[0]) + (axes[1][along] * way[1]) + (axes[2][along] * way[2]);
    }
    return out;
}
Vector3 into(const std::array<Vector3, 3>& axes, const Vector3& way) noexcept {
    Vector3 in{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        in[axis] = (axes[axis][0] * way[0]) + (axes[axis][1] * way[1]) + (axes[axis][2] * way[2]);
    }
    return in;
}

light_volume::Terms termsOf(const std::array<std::array<float, 4>, 9>& given) noexcept {
    light_volume::Terms terms{};
    for (std::size_t term = 0; term < 9; ++term) {
        terms[term] = {given[term][0], given[term][1], given[term][2]};
    }
    return terms;
}

/// How much of `point`, relative to the eye, a probe's box holds, as the lit
/// pass has it.
float holds(const ProbeBlock& probe, const std::array<Vector3, 3>& axes, const Vector3& point) noexcept {
    const Vector3 kFrom = into(axes, {point[0] - probe.place[0], point[1] - probe.place[1], point[2] - probe.place[2]});
    float held = 1;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        held = std::min(held, 1 - ((std::abs(kFrom[axis]) - probe.extent[axis]) / (0.1F * probe.extent[axis])));
    }
    return std::clamp(held, 0.0F, 1.0F);
}

/// The axis the box of `half` sides is longest along.
std::size_t longestOf(const Vector3& half) noexcept {
    return static_cast<std::size_t>(std::ranges::max_element(half) - half.begin());
}

float sizeOf(const render_scene::SceneProbe& probe) noexcept {
    return probe.half[0] * probe.half[1] * probe.half[2];
}

/// How many points along a room's box ask the rooms it may stand in: no farther
/// apart than those rooms' places or its own, whichever are fewer, since more
/// would tell nothing new. So a cart has two and a long ship many.
std::size_t pointsOf(std::span<const render_scene::SceneProbe> probes, std::size_t at) noexcept {
    constexpr float kMostPoints = 32;
    const light_volume::Volume& kOwn = *probes[at].places;
    const std::size_t kLong = longestOf(kOwn.half);
    const float kLength = 2 * kOwn.half[kLong];
    float apart = kLength;
    for (std::size_t outer = at + 1; outer < probes.size(); ++outer) {
        if (probes[outer].places != nullptr) {
            // The farthest of a volume lies two cells' diagonals off.
            apart =
                std::min(apart, light_volume::farthestOf(*probes[outer].places) / (2 * std::numbers::sqrt3_v<float>));
        }
    }
    apart = std::max(apart, kLength / static_cast<float>(kOwn.count[kLong] - 1));
    return static_cast<std::size_t>(std::clamp(std::ceil(kLength / apart), 1.0F, kMostPoints - 1)) + 1;
}

/// How much each way of the box `from` has of each of the box `to`, in rows by
/// `to`'s ways that sum to one: by the ways within some thirty degrees, the
/// nearer the more, so nothing steps as one box turns in the other.
std::array<std::array<float, kWays>, kWays> turnedWays(const std::array<Vector3, 3>& to,
                                                       const std::array<Vector3, 3>& from) noexcept {
    constexpr float kEnds = 0.866F;
    std::array<std::array<float, kWays>, kWays> shares{};
    for (std::size_t way = 0; way < kWays; ++way) {
        const Vector3 kToward = into(from, outOf(to, light_volume::ways()[way].toward));
        float whole = 0;
        for (std::size_t each = 0; each < kWays; ++each) {
            const light_volume::Way& kEach = light_volume::ways()[each];
            const float kNear = std::max((kToward[0] * kEach.toward[0]) + (kToward[1] * kEach.toward[1]) +
                                             (kToward[2] * kEach.toward[2]) - kEnds,
                                         0.0F);
            shares[way][each] = kNear * kNear * kEach.share;
            whole += shares[way][each];
        }
        for (float& share : shares[way]) {
            share /= whole;
        }
    }
    return shares;
}

/// Two numbers as halves in one word, the first low, as unpackHalf2x16 reads
/// them.
std::uint32_t halves(float low, float high) noexcept {
    return base::halfOf(low) | (std::uint32_t{base::halfOf(high)} << 16U);
}

std::vector<std::uint32_t> wordsOf(const light_volume::Volume& volume) {
    std::vector<std::uint32_t> words(volume.seen.size() * kSeenWords, 0);
    for (std::size_t at = 0; at < volume.seen.size(); ++at) {
        const light_volume::Seen& kSeen = volume.seen[at];
        std::uint32_t* const kInto = words.data() + (at * kSeenWords);
        std::memcpy(kInto, kSeen.outside.data(), kWays);
        std::memcpy(kInto + (kWays / 4), kSeen.from.data(), kWays);
        std::memcpy(kInto + (kWays / 2), kSeen.distance.data(), kWays);
        kInto[(3 * kWays) / 4] = kSeen.backs;
    }
    return words;
}

} // namespace

DevicePlaces::DevicePlaces(mrhiDevice* native) noexcept : native_(native) {
}

DevicePlaces::~DevicePlaces() {
    for (const auto& [kSource, kHeld] : held_) {
        static_cast<void>(mrhiDestroyBuffer(native_, kHeld.buffer));
    }
}

result::Status DevicePlaces::hold(const render_scene::SceneFrame& frame, render::UploadShare& share) {
    waits_ = false;
    for (auto& [source, each] : held_) {
        each.shown = false;
        each.writing = each.written;
        each.resource = {};
    }
    for (const render_scene::SceneProbe& kProbe : frame.probes) {
        if (kProbe.places == nullptr) {
            continue;
        }
        auto found = held_.find(kProbe.places.get());
        if (found == held_.end()) {
            Held made{.source = kProbe.places, .words = wordsOf(*kProbe.places)};
            made.bytes = made.words.size() * sizeof(std::uint32_t);
            // A place inside a wall is not in the room, as the surfaces have it
            // (places.slang): it counts only where all are.
            const auto kInside = [](const light_volume::Seen& seen) {
                return seen.backs > 64;
            };
            const std::vector<light_volume::Seen>& kAll = kProbe.places->seen;
            const auto kBuried = static_cast<std::size_t>(std::ranges::count_if(kAll, kInside));
            const std::size_t kCounted = kBuried == kAll.size() ? kAll.size() : kAll.size() - kBuried;
            for (const light_volume::Seen& kSeen : kAll) {
                for (std::size_t way = 0; way < kWays && (kCounted == kAll.size() || !kInside(kSeen)); ++way) {
                    made.open[way] += static_cast<float>(kSeen.outside[way]) / 255 / static_cast<float>(kCounted);
                }
            }
            mrhiBufferDef def = mrhiDefaultBufferDef();
            def.size = made.bytes;
            def.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
            if (const mrhiResult kMade = mrhiCreateBuffer(native_, &def, &made.buffer); kMade != mrhi_success) {
                return failed("what a light volume's places see could not be given a buffer", kMade);
            }
            found = held_.emplace(kProbe.places.get(), std::move(made)).first;
        }
        Held& each = found->second;
        if (!each.shown && each.written < each.bytes) {
            const std::uint64_t kEnds = render::bufferUploadBytes(1);
            const std::uint64_t kLeft = share.left();
            const std::uint64_t kTaken = std::min(each.bytes - each.written, (kLeft - std::min(kLeft, kEnds)) / 4 * 4);
            if (kTaken > 0) {
                share.take(std::min(kLeft, kTaken + kEnds));
                each.writing = each.written + kTaken;
            }
            if (each.writing < each.bytes) {
                share.waits();
                waits_ = true;
            }
        }
        each.shown = true;
    }
    // Maul RHI retires what a frame still uses once the frame is done.
    std::erase_if(held_, [this](const auto& each) {
        if (each.second.shown) {
            return false;
        }
        static_cast<void>(mrhiDestroyBuffer(native_, each.second.buffer));
        return true;
    });
    return {};
}

std::vector<DevicePlaces::Around> DevicePlaces::aroundOf(const render_scene::SceneFrame& frame,
                                                         std::span<const ProbeBlock> blocks,
                                                         std::span<const std::array<Vector3, 3>> axes,
                                                         std::size_t at) const {
    Around all;
    all.fill({0, 0, 0, 1});
    std::vector<Around> around(pointsOf(frame.probes, at), all);
    const Vector3& kHalf = frame.probes[at].places->half;
    const std::size_t kLong = longestOf(kHalf);
    const Vector3 kMiddle = {blocks[at].place[0], blocks[at].place[1], blocks[at].place[2]};
    // Rooms of about one size lie beside each other, as a tunnel's do, and
    // share a point as they share a surface's. One twice as large holds those,
    // so what comes through them is what it lets through.
    float size = 0;
    std::vector<float> covered;
    std::vector<Around> beyond;
    for (std::size_t outer = at + 1; outer < blocks.size(); ++outer) {
        const ProbeBlock& kOuter = blocks[outer];
        const auto kHeld = held_.find(frame.probes[outer].places.get());
        if (kOuter.extent[3] < 0.5F && kHeld == held_.end()) {
            continue;
        }
        const float kSize = sizeOf(frame.probes[outer]);
        // One of its own size it stands in only by its middle: the ends of a
        // tunnel's room reach into the next.
        const bool kLarger = kSize >= 2 * sizeOf(frame.probes[at]);
        const float kMost = kLarger ? 1 : holds(kOuter, axes[outer], kMiddle);
        std::optional<std::array<std::array<float, kWays>, kWays>> turns;
        std::array<Vector3, kWays> shows{};
        for (std::size_t point = 0; point < around.size() && kMost > 0; ++point) {
            Vector3 along{};
            along[kLong] = kHalf[kLong] * ((2 * static_cast<float>(point) / static_cast<float>(around.size() - 1)) - 1);
            const Vector3 kOut = outOf(axes[at], along);
            const Vector3 kStands = {kMiddle[0] + kOut[0], kMiddle[1] + kOut[1], kMiddle[2] + kOut[2]};
            const float kHolds = std::min(kMost, holds(kOuter, axes[outer], kStands));
            if (kHolds <= 0) {
                continue;
            }
            if (kSize >= 2 * size) {
                size = kSize;
                covered.assign(around.size(), 0);
                beyond = around;
            }
            const float kShare = kHolds * (1 - covered[point]);
            covered[point] += kShare;
            // How much of the outside the places round it see, by the outer
            // box's ways.
            std::array<float, kWays> open{};
            if (kHeld != held_.end()) {
                const light_volume::Volume& kVolume = *kHeld->second.source;
                const light_volume::Round kRound = light_volume::roundOf(
                    kVolume,
                    into(axes[outer],
                         {kStands[0] - kOuter.place[0], kStands[1] - kOuter.place[1], kStands[2] - kOuter.place[2]}));
                for (std::size_t corner = 0; corner < kRound.at.size(); ++corner) {
                    const light_volume::Seen& kSeen = kVolume.seen[kRound.at[corner]];
                    for (std::size_t way = 0; way < kWays; ++way) {
                        open[way] += kRound.share[corner] * static_cast<float>(kSeen.outside[way]) / 255;
                    }
                }
            }
            if (!turns.has_value()) {
                turns = turnedWays(axes[at], axes[outer]);
                const light_volume::Terms kTerms = light_volume::comingOf(termsOf(kOuter.irradiance));
                for (std::size_t way = 0; way < kWays && frame.probes[outer].environment != 0; ++way) {
                    shows[way] = light_volume::along(
                        kTerms, into(axes[outer], outOf(axes[at], light_volume::ways()[way].toward)));
                }
            }
            for (std::size_t way = 0; way < kWays; ++way) {
                float through = 0;
                for (std::size_t each = 0; each < kWays; ++each) {
                    through += (*turns)[way][each] * open[each];
                }
                // Below nought beside one far brighter side, as nine terms tell a
                // picture: cut off here, the sum of all ways would be too bright.
                std::array<float, 4>& comes = around[point][way];
                const float kWalls = beyond[point][way][3] * kShare * (1 - through);
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    comes[channel] += kWalls * kOuter.light[channel] * shows[way][channel];
                }
                comes[3] = std::max(comes[3] - kWalls, 0.0F);
            }
        }
    }
    return around;
}

result::Status DevicePlaces::declare(const render_scene::SceneFrame& frame,
                                     bool made,
                                     const FrameBlock& view,
                                     std::span<ProbeBlock> blocks,
                                     std::uint64_t before,
                                     std::vector<mrhiAccess>& writes) {
    rooms_.clear();
    placings_.clear();
    around_.clear();
    lit_ = 0;
    std::vector<std::size_t> asked;
    for (std::size_t at = 0; at < std::min(frame.probes.size(), blocks.size()); ++at) {
        const render_scene::SceneProbe& kProbe = frame.probes[at];
        const auto kHeld = held_.find(kProbe.places.get());
        // A probe's picture shows a room's walls only once it has a cube.
        if (made && kHeld != held_.end() && kHeld->second.writing == kHeld->second.bytes &&
            (kProbe.environment == 0 || blocks[at].place[3] >= 0)) {
            asked.push_back(at);
        }
    }
    // What the sky and the ground give, most of all: the light is told in it.
    float unit = 1e-6F;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const float kSky = view.sky[channel] * std::max(1.0F, view.irradiance[0][channel] * 0.282095F);
        unit = std::max({unit, kSky + view.above[channel], view.ground[channel] + view.below[channel]});
        for (std::size_t at = 0; at < blocks.size(); ++at) {
            unit = std::max(unit, blocks[at].light[channel] * blocks[at].irradiance[0][channel] * 0.282095F);
        }
    }
    std::vector<std::array<Vector3, 3>> axes;
    for (const render_scene::SceneProbe& kProbe : frame.probes) {
        axes.push_back(render_scene::axesOf(kProbe));
    }
    std::uint64_t first = before / 16;
    std::size_t places = 0;
    for (const std::size_t kAt : asked) {
        const render_scene::SceneProbe& kProbe = frame.probes[kAt];
        const Held& kHeld = held_.at(kProbe.places.get());
        const light_volume::Volume& kVolume = *kProbe.places;
        places += kVolume.seen.size();
        ProbeBlock& room = blocks[kAt];
        PlacingBlock placing{
            .turn = room.turn,
            .extent = {kVolume.half[0], kVolume.half[1], kVolume.half[2], 0},
            .walls = {kProbe.environment != 0 ? room.place[3] : -1, room.light[0], 0, 0},
            .sky = {view.sky[0], view.sky[1], view.sky[2], view.environment[3]},
            .ground = view.ground,
            .above = view.above,
            .below = {view.below[0], view.below[1], view.below[2], 1 / unit},
            .what = {static_cast<std::uint32_t>(kVolume.seen.size()), 0, static_cast<std::uint32_t>(first), 0},
            .count = {kVolume.count[0], kVolume.count[1], kVolume.count[2], 0}};
        for (std::size_t way = 0; way < kWays; ++way) {
            placing.shares[way / 4][way % 4] = light_volume::ways()[way].share;
        }
        const std::vector<Around> kAround = aroundOf(frame, blocks, axes, kAt);
        placing.round = {static_cast<std::uint32_t>(around_.size() / 2),
                         static_cast<std::uint32_t>(kAround.size()),
                         static_cast<std::uint32_t>(longestOf(kVolume.half)),
                         0};
        for (const Around& kPoint : kAround) {
            for (const std::array<float, 4>& kComes : kPoint) {
                around_.push_back({halves(kComes[0] / unit, kComes[1] / unit), halves(kComes[2] / unit, kComes[3])});
            }
        }
        if (kProbe.environment == 0) {
            // What such a room gives the air and what drifts in it: its light
            // on the mean. A surface asks the places, mirrored light too.
            light_volume::Seen mean;
            for (std::size_t way = 0; way < kWays; ++way) {
                mean.outside[way] = static_cast<std::uint8_t>(std::lround(kHeld.open[way] * 255));
                mean.from[way] = 0x88;
            }
            const light_volume::Terms kSky = light_volume::comingOf(termsOf(view.irradiance));
            const light_volume::Terms kMean = light_volume::litBy(mean, [&](const Vector3& way) {
                const Vector3 kWay = outOf(axes[kAt], way);
                const float kUp = kWay[1] > 0 ? 1.0F : 0.0F;
                const Vector3 kPicture = light_volume::along(kSky, kWay);
                const std::size_t kIn = light_volume::wayOf(way);
                Vector3 light{};
                float leaves = 0;
                for (const Around& kPoint : kAround) {
                    for (std::size_t channel = 0; channel < 3; ++channel) {
                        light[channel] += kPoint[kIn][channel] / static_cast<float>(kAround.size());
                    }
                    leaves += kPoint[kIn][3] / static_cast<float>(kAround.size());
                }
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    const float kLooks = view.environment[3] > 0.5F
                                             ? view.sky[channel] * kPicture[channel]
                                             : std::lerp(view.ground[channel], view.sky[channel], kUp);
                    light[channel] += leaves * (kLooks + std::lerp(view.below[channel], view.above[channel], kUp));
                }
                return light;
            });
            for (std::size_t term = 0; term < 9; ++term) {
                room.irradiance[term] = {kMean[term][0], kMean[term][1], kMean[term][2], 0};
            }
            room.light = {1, 1, 1, 0};
            room.extent[3] = 1;
        }
        room.within = {kVolume.half[0], kVolume.half[1], kVolume.half[2], unit};
        room.places = {kVolume.count[0], kVolume.count[1], kVolume.count[2], static_cast<std::uint32_t>(first)};
        first += kVolume.seen.size() * kLitBytes / 16;
        rooms_.push_back({.volume = &kVolume, .places = static_cast<std::uint32_t>(kVolume.seen.size())});
        placings_.resize(rooms_.size() * kStride);
        std::memcpy(placings_.data() + ((rooms_.size() - 1) * kStride), &placing, sizeof(placing));
    }
    lit_ = places * kLitBytes;
    for (auto& [source, each] : held_) {
        const bool kRead = std::ranges::contains(rooms_, source, &Room::volume);
        if (each.writing == each.written && !kRead) {
            continue;
        }
        if (const mrhiResult kImported = mrhiImportBuffer(native_, each.buffer, &each.resource);
            kImported != mrhi_success) {
            return failed("what a light volume's places see could not join the frame", kImported);
        }
        if (each.writing > each.written) {
            writes.push_back(wholeOf(each.resource, mrhi_accessCopyDestination));
        }
    }
    if (rooms_.empty()) {
        return {};
    }
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = placings_.size();
    if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, &placingsResource_); kOutcome != mrhi_success) {
        return failed("the light volumes could not be declared", kOutcome);
    }
    writes.push_back(wholeOf(placingsResource_, mrhi_accessCopyDestination));
    def.size = around_.size() * sizeof(around_[0]);
    if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, &aroundResource_); kOutcome != mrhi_success) {
        return failed("what comes from the rooms round one could not be declared", kOutcome);
    }
    writes.push_back(wholeOf(aroundResource_, mrhi_accessCopyDestination));
    return {};
}

std::uint64_t DevicePlaces::litBytes() const noexcept {
    return lit_;
}

std::size_t DevicePlaces::rooms() const noexcept {
    return rooms_.size();
}

result::Status DevicePlaces::addPass(mrhiResourceId environment, mrhiResourceId pictures, mrhiResourceId blocks) {
    if (rooms_.empty()) {
        return {};
    }
    environment_ = environment;
    pictures_ = pictures;
    blocks_ = blocks;
    std::vector<mrhiAccess> accesses = {wholeOf(placingsResource_, mrhi_accessUniform),
                                        wholeOf(aroundResource_, mrhi_accessStorageRead),
                                        wholeOf(environment_, mrhi_accessSampled),
                                        wholeOf(blocks_, mrhi_accessStorageReadWrite)};
    if (pictures_.index1 != environment_.index1) {
        accesses.push_back(wholeOf(pictures_, mrhi_accessSampled));
    }
    for (const auto& [kSource, kHeld] : held_) {
        if (std::ranges::contains(rooms_, kSource, &Room::volume)) {
            accesses.push_back(wholeOf(kHeld.resource, mrhi_accessStorageRead));
        }
    }
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = accesses.data();
    def.accessCount = static_cast<std::uint32_t>(accesses.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &pass_); kAdded != mrhi_success) {
        return failed("the light volumes' pass could not be added", kAdded);
    }
    return {};
}

result::Status DevicePlaces::write(mrhiPassId upload) {
    const auto kWrite = [&](mrhiResourceId into, std::uint64_t at, const void* from, std::uint64_t bytes) {
        const mrhiResult kWritten = mrhiPass_WriteBuffer(native_, upload, into, at, from, bytes);
        return kWritten == mrhi_success ? result::Status{} : failed("the light volumes could not be written", kWritten);
    };
    for (const auto& [kSource, kHeld] : held_) {
        if (kHeld.writing > kHeld.written) {
            RAWFRAME_TRY(kWrite(kHeld.resource,
                                kHeld.written,
                                kHeld.words.data() + (kHeld.written / sizeof(std::uint32_t)),
                                kHeld.writing - kHeld.written));
        }
    }
    if (rooms_.empty()) {
        return {};
    }
    RAWFRAME_TRY(kWrite(aroundResource_, 0, around_.data(), around_.size() * sizeof(around_[0])));
    return kWrite(placingsResource_, 0, placings_.data(), placings_.size());
}

result::Status DevicePlaces::record(const Pipelines& pipelines, std::uint64_t blockBytes) {
    if (rooms_.empty()) {
        return {};
    }
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, pass_)) != mrhi_success ||
        (outcome = mrhiPass_SetComputePipeline(native_, pass_, pipelines.places.compute)) != mrhi_success) {
        return failed("the light volumes' pass could not be recorded", outcome);
    }
    for (std::size_t at = 0; at < rooms_.size(); ++at) {
        const Held& kHeld = held_.at(rooms_[at].volume);
        mrhiBinding placing = bufferAt(0, placingsResource_, sizeof(PlacingBlock));
        placing.offset = at * kStride;
        const std::array<mrhiBinding, 7> kBindings = {
            placing,
            bufferAt(1, kHeld.resource, kHeld.bytes),
            cubeAt(2, environment_),
            samplerAt(3, pipelines.materialSamplers[samplerOf(material::Filter::Linear, material::Address::Clamp)]),
            cubesAt(4, pictures_),
            bufferAt(5, blocks_, blockBytes),
            bufferAt(6, aroundResource_, around_.size() * sizeof(around_[0]))};
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_SetBindings(native_, pass_, 0, kBindings.data(), kBindings.size())) != mrhi_success ||
            (outcome = mrhiPass_Dispatch(native_, pass_, (rooms_[at].places + kGroup - 1) / kGroup, 1, 1)) !=
                mrhi_success) {
            return failed("a light volume could not be lit", outcome);
        }
    }
    if (const mrhiResult kOutcome = mrhiPass_End(native_, pass_); kOutcome != mrhi_success) {
        return failed("the light volumes' pass could not be recorded", kOutcome);
    }
    return {};
}

void DevicePlaces::ended(bool submitted) noexcept {
    for (auto& [source, each] : held_) {
        each.written = submitted ? each.writing : each.written;
        each.writing = each.written;
        if (each.written == each.bytes) {
            each.words = {};
        }
    }
}

std::uint64_t placedBytesOf(const render_scene::SceneFrame& frame) noexcept {
    std::uint64_t rooms = 0;
    std::uint64_t points = 0;
    for (std::size_t at = 0; at < frame.probes.size(); ++at) {
        if (frame.probes[at].places != nullptr) {
            ++rooms;
            points += pointsOf(frame.probes, at);
        }
    }
    return rooms == 0 ? 0
                      : render::bufferUploadBytes(rooms * kStride) +
                            render::bufferUploadBytes(points * kWays * 2 * sizeof(std::uint32_t));
}

} // namespace rawframe::render_scene_gpu
