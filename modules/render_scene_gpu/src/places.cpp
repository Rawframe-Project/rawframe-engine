#include "places.h"

#include "rawframe/base/half.h"
#include "tables.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <maul-rhi/encoder.h>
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

/// The axis the box of `half` sides is longest along.
std::size_t longestOf(const Vector3& half) noexcept {
    return static_cast<std::size_t>(std::ranges::max_element(half) - half.begin());
}

/// How many points along a room's box ask the rooms it stands in: no farther
/// apart than its own places, since more would tell it nothing new, and by
/// itself alone, so that nothing of its light steps with what else is seen. So
/// a cart has two and a long ship many.
std::size_t pointsOf(const light_volume::Volume& own) noexcept {
    constexpr std::uint32_t kMostPoints = 32;
    return std::clamp(own.count[longestOf(own.half)], 2U, kMostPoints);
}

/// A box in the World, relative to the eye.
struct Box {
    Vector3 middle{};
    Vector3 half{};
    std::array<Vector3, 3> axes{};
};

/// How much of `thing` lies in `room`, by what each takes along the room's
/// axes: nought where they only touch.
float within(const Box& thing, const Box& room) noexcept {
    const Vector3 kFrom =
        into(room.axes,
             {thing.middle[0] - room.middle[0], thing.middle[1] - room.middle[1], thing.middle[2] - room.middle[2]});
    std::array<Vector3, 3> sides{};
    for (std::size_t side = 0; side < 3; ++side) {
        sides[side] = into(room.axes, thing.axes[side]);
    }
    float share = 1;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kReach = (std::abs(sides[0][axis]) * thing.half[0]) + (std::abs(sides[1][axis]) * thing.half[1]) +
                             (std::abs(sides[2][axis]) * thing.half[2]);
        const float kFirst = std::max(kFrom[axis] - kReach, -room.half[axis]);
        const float kLast = std::min(kFrom[axis] + kReach, room.half[axis]);
        share *= std::max(kLast - kFirst, 0.0F) / std::max(2 * kReach, 1e-6F);
    }
    return share;
}

/// Shares a thing out among the rooms after `first`, the smaller before the
/// larger, by how much of it `held` says each holds and never more than is
/// left, so they add up to one with what is left to the open sky.
template <typename Held> std::vector<float> sharedOut(std::size_t first, std::size_t rooms, const Held& held) {
    std::vector<float> shares(rooms, 0);
    float left = 1;
    for (std::size_t room = first; room < rooms && left > 0; ++room) {
        shares[room] = std::min(held(room), left);
        left -= shares[room];
    }
    return shares;
}

/// What each way of the box `to` has of the ways of the box `from`, in shares
/// that sum to one: of those within some thirty degrees, the nearer the more,
/// so nothing steps as one box turns in the other.
struct Turned {
    struct Part {
        std::uint8_t way = 0;
        float share = 0;
    };
    std::vector<Part> parts;
    /// Where each way's parts begin, and the last's end.
    std::array<std::uint16_t, kWays + 1> begins{};
};

/// `to` is the one box's axes as the other has them.
Turned turnedWays(const std::array<Vector3, 3>& to) {
    constexpr float kEnds = 0.866F;
    Turned turned;
    turned.parts.reserve(kWays * 8);
    for (std::size_t way = 0; way < kWays; ++way) {
        const Vector3 kToward = outOf(to, light_volume::ways()[way].toward);
        const std::size_t kFirst = turned.parts.size();
        float whole = 0;
        for (std::size_t each = 0; each < kWays; ++each) {
            const light_volume::Way& kEach = light_volume::ways()[each];
            const float kNear = (kToward[0] * kEach.toward[0]) + (kToward[1] * kEach.toward[1]) +
                                (kToward[2] * kEach.toward[2]) - kEnds;
            if (kNear > 0) {
                turned.parts.push_back({.way = static_cast<std::uint8_t>(each), .share = kNear * kNear * kEach.share});
                whole += turned.parts.back().share;
            }
        }
        for (std::size_t part = kFirst; part < turned.parts.size(); ++part) {
            turned.parts[part].share /= whole;
        }
        turned.begins[way + 1] = static_cast<std::uint16_t>(turned.parts.size());
    }
    return turned;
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

/// How the boxes of one frame stand in each other: a tunnel's rooms stand
/// alike, and share one telling.
struct DevicePlaces::Turns {
    std::vector<std::pair<std::array<Vector3, 3>, Turned>> each;
};

std::vector<DevicePlaces::Around> DevicePlaces::aroundOf(const render_scene::SceneFrame& frame,
                                                         std::span<const ProbeBlock> blocks,
                                                         std::span<const std::array<Vector3, 3>> axes,
                                                         std::size_t at,
                                                         Turns& turns) const {
    const std::size_t kRooms = blocks.size();
    const auto kPlacesOf = [&](std::size_t room) {
        const auto kHeld = held_.find(frame.probes[room].places.get());
        return kHeld != held_.end() ? kHeld->second.source.get() : nullptr;
    };
    const auto kBoxOf = [&](std::size_t room) {
        const ProbeBlock& kBlock = blocks[room];
        return Box{.middle = {kBlock.place[0], kBlock.place[1], kBlock.place[2]},
                   .half = {kBlock.extent[0], kBlock.extent[1], kBlock.extent[2]},
                   .axes = axes[room]};
    };
    // A room without a picture and without places says nothing of its light.
    const auto kTells = [&](std::size_t room) {
        return blocks[room].extent[3] >= 0.5F || kPlacesOf(room) != nullptr;
    };
    // The points stand for a stretch of the thing each, halfway to the next.
    const Vector3& kHalf = frame.probes[at].places->half;
    const std::size_t kLong = longestOf(kHalf);
    const std::size_t kPoints = pointsOf(*frame.probes[at].places);
    const float kApart = 2 * kHalf[kLong] / static_cast<float>(kPoints - 1);
    const Box kThing = kBoxOf(at);
    std::vector<std::vector<float>> shares(kPoints);
    std::vector<Vector3> stands(kPoints);
    std::vector<bool> asked(kRooms, false);
    std::vector<bool> reaches(kRooms, false);
    for (std::size_t room = at + 1; room < kRooms; ++room) {
        reaches[room] = kTells(room) && within(kThing, kBoxOf(room)) > 0;
    }
    for (std::size_t point = 0; point < kPoints; ++point) {
        const float kOn = (static_cast<float>(point) * kApart) - kHalf[kLong];
        const float kFirst = std::max(kOn - (kApart / 2), -kHalf[kLong]);
        const float kLast = std::min(kOn + (kApart / 2), kHalf[kLong]);
        const auto kAlong = [&](float on) {
            Vector3 along{};
            along[kLong] = on;
            const Vector3 kOut = outOf(axes[at], along);
            return Vector3{kThing.middle[0] + kOut[0], kThing.middle[1] + kOut[1], kThing.middle[2] + kOut[2]};
        };
        stands[point] = kAlong(kOn);
        Box stretch{.middle = kAlong((kFirst + kLast) / 2), .half = kHalf, .axes = axes[at]};
        stretch.half[kLong] = (kLast - kFirst) / 2;
        shares[point] = sharedOut(at + 1, kRooms, [&](std::size_t room) {
            return reaches[room] ? within(stretch, kBoxOf(room)) : 0.0F;
        });
        for (std::size_t room = at + 1; room < kRooms; ++room) {
            asked[room] = asked[room] || shares[point][room] > 0;
        }
    }
    // What a room lets through goes on into those that hold it, as far as more
    // than half of its box is in theirs: two of a tunnel that overlap a little
    // do not stand in each other.
    std::vector<std::vector<float>> beyond(kRooms);
    std::vector<std::size_t> turnOf(kRooms, 0);
    std::vector<std::array<Vector3, kWays>> shows(kRooms);
    for (std::size_t room = at + 1; room < kRooms; ++room) {
        if (!asked[room]) {
            continue;
        }
        beyond[room] = sharedOut(room + 1, kRooms, [&](std::size_t holder) {
            return kTells(holder) ? std::clamp((2 * within(kBoxOf(room), kBoxOf(holder))) - 1, 0.0F, 1.0F) : 0.0F;
        });
        for (std::size_t holder = room + 1; holder < kRooms; ++holder) {
            asked[holder] = asked[holder] || beyond[room][holder] > 0;
        }
        const std::array<Vector3, 3> kTurn = {
            into(axes[room], axes[at][0]), into(axes[room], axes[at][1]), into(axes[room], axes[at][2])};
        const auto kFound = std::ranges::find(turns.each, kTurn, &std::pair<std::array<Vector3, 3>, Turned>::first);
        turnOf[room] = static_cast<std::size_t>(kFound - turns.each.begin());
        if (kFound == turns.each.end()) {
            turns.each.emplace_back(kTurn, turnedWays(kTurn));
        }
        const light_volume::Terms kTerms = light_volume::comingOf(termsOf(blocks[room].irradiance));
        for (std::size_t way = 0; way < kWays && frame.probes[room].environment != 0; ++way) {
            shows[room][way] =
                light_volume::along(kTerms, into(axes[room], outOf(axes[at], light_volume::ways()[way].toward)));
            for (std::size_t channel = 0; channel < 3; ++channel) {
                shows[room][way][channel] *= blocks[room].light[channel];
            }
        }
    }
    // The light and the share of the open sky that `parts` of the rooms after
    // `first` give, each way.
    std::vector<Around> comes(kRooms);
    const auto kTogether = [&](std::size_t first, const std::vector<float>& parts) {
        Around sum{};
        float left = 1;
        for (std::size_t room = first; room < kRooms; ++room) {
            if (parts[room] <= 0) {
                continue;
            }
            left -= parts[room];
            for (std::size_t way = 0; way < kWays; ++way) {
                for (std::size_t part = 0; part < 4; ++part) {
                    sum[way][part] += parts[room] * comes[room][way][part];
                }
            }
        }
        for (std::array<float, 4>& way : sum) {
            way[3] += std::max(left, 0.0F);
        }
        return sum;
    };
    std::vector<Around> around(kPoints);
    for (std::size_t point = 0; point < kPoints; ++point) {
        // The rooms the point stands in, and those that hold them.
        std::vector<bool> needed(kRooms, false);
        for (std::size_t room = at + 1; room < kRooms; ++room) {
            needed[room] = needed[room] || shares[point][room] > 0;
            for (std::size_t holder = room + 1; needed[room] && holder < kRooms; ++holder) {
                needed[holder] = needed[holder] || beyond[room][holder] > 0;
            }
        }
        // The largest first, since each asks those that hold it.
        for (std::size_t room = kRooms; room-- > at + 1;) {
            if (!needed[room]) {
                continue;
            }
            // How much of the outside the places round the point see, by the
            // room's own ways.
            std::array<float, kWays> open{};
            if (const light_volume::Volume* const kVolume = kPlacesOf(room); kVolume != nullptr) {
                const Box kRoom = kBoxOf(room);
                const light_volume::Round kRound = light_volume::roundOf(*kVolume,
                                                                         into(axes[room],
                                                                              {stands[point][0] - kRoom.middle[0],
                                                                               stands[point][1] - kRoom.middle[1],
                                                                               stands[point][2] - kRoom.middle[2]}));
                for (std::size_t corner = 0; corner < kRound.at.size(); ++corner) {
                    const light_volume::Seen& kSeen = kVolume->seen[kRound.at[corner]];
                    for (std::size_t way = 0; way < kWays; ++way) {
                        open[way] += kRound.share[corner] * static_cast<float>(kSeen.outside[way]) / 255;
                    }
                }
            }
            const Around kBeyond = kTogether(room + 1, beyond[room]);
            const Turned& kTurned = turns.each[turnOf[room]].second;
            for (std::size_t way = 0; way < kWays; ++way) {
                float through = 0;
                for (std::size_t part = kTurned.begins[way]; part < kTurned.begins[way + 1]; ++part) {
                    through += kTurned.parts[part].share * open[kTurned.parts[part].way];
                }
                // Light below nought beside one far brighter side, as nine terms
                // tell a picture, stays: cut off here, the sum of all ways would
                // be too bright.
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    comes[room][way][channel] =
                        ((1 - through) * shows[room][way][channel]) + (through * kBeyond[way][channel]);
                }
                comes[room][way][3] = through * kBeyond[way][3];
            }
        }
        around[point] = kTogether(at + 1, shares[point]);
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
    Turns turns;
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
        const std::vector<Around> kAround = aroundOf(frame, blocks, axes, kAt, turns);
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
            points += pointsOf(*frame.probes[at].places);
        }
    }
    return rooms == 0 ? 0
                      : render::bufferUploadBytes(rooms * kStride) +
                            render::bufferUploadBytes(points * kWays * 2 * sizeof(std::uint32_t));
}

} // namespace rawframe::render_scene_gpu
