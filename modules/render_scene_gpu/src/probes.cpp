#include "probes.h"

#include "environment.h"
#include "particles.h"
#include "rawframe/texture/environment.h"
#include "tables.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <maul-rhi/encoder.h>
#include <span>
#include <vector>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}};
}

/// What the first of an irradiance's terms is the mean of all ways by.
constexpr float kEven = 0.282095F;

/// The light of all ways that comes into the room of `probe` by its windows, on
/// the mean.
std::array<float, 3> throughWindows(const ProbeBlock& probe) noexcept {
    const float kSeen = probe.light[2] > 0.5F ? 1 - std::min(probe.irradiance[0][3] * kEven, 1.0F) : 0.0F;
    return {kSeen * probe.through[0], kSeen * probe.through[1], kSeen * probe.through[2]};
}

} // namespace

ProbeAtlas::ProbeAtlas(mrhiDevice* native) noexcept : native_(native) {
}

ProbeAtlas::~ProbeAtlas() {
    // Maul RHI retires what a frame still uses once the frame is done.
    if (native_ != nullptr && texture_.index1 != 0) {
        static_cast<void>(mrhiDestroyTexture(native_, texture_));
    }
}

result::Status ProbeAtlas::make() {
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.format = kProbeFormat;
    def.width = kSide;
    def.height = kSide;
    def.kind = mrhi_textureCubeArray;
    def.depthOrLayers = 6 * kCubes;
    def.mipLevels = kLevels;
    def.usage = mrhi_textureSampled | mrhi_textureRenderTarget;
    if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, &texture_); kMade != mrhi_success) {
        return failed("the reflection probes' atlas could not be made", kMade);
    }
    return {};
}

bool ProbeAtlas::knows(std::uint64_t picture) const noexcept {
    return learned_.contains(picture);
}

void ProbeAtlas::learn(std::uint64_t picture, const texture::Texture& texture) {
    learned_[picture] = texture.irradiance.has_value() ? *texture.irradiance : texture::irradianceOf(texture);
    outlooks_[picture] = outlookOf(texture);
}

bool ProbeAtlas::hasCube(std::uint64_t picture) const noexcept {
    // A free cube is of picture nought, as a probe without one is.
    return picture != 0 && std::ranges::find(cubes_, picture, &Cube::picture) != cubes_.end();
}

ShownPicture ProbeAtlas::shownOf(const render_scene::SceneProbe& probe) const {
    const ShownPicture kNew{.picture = probe.environment, .intensity = probe.intensity};
    const auto kLast = shown_.find(probe.entity);
    if (probe.environment == 0 || probe.entity == 0 || kLast == shown_.end() || !knows(kLast->second.picture)) {
        return kNew;
    }
    // One that is to have a cube is waited for while the last has one, but not for
    // ever: its light is there.
    const bool kWaits = kLast->second.waited < kMostWaited &&
                        std::ranges::find(wanted_, probe.environment) != wanted_.end() && !hasCube(probe.environment) &&
                        hasCube(kLast->second.picture);
    if (knows(probe.environment) && !kWaits) {
        return kNew;
    }
    ShownPicture last = kLast->second;
    last.waited += knows(probe.environment) ? 1 : 0;
    return last;
}

std::vector<std::uint64_t> ProbeAtlas::nearest(const render_scene::SceneFrame& frame) const {
    std::vector<const render_scene::SceneProbe*> probes;
    for (const render_scene::SceneProbe& kProbe : frame.probes) {
        probes.push_back(&kProbe);
    }
    std::ranges::stable_sort(probes, {}, [](const render_scene::SceneProbe* probe) {
        return render_scene::awayFrom(*probe);
    });
    std::vector<std::uint64_t> pictures;
    const auto kAdd = [&pictures](std::uint64_t picture) {
        if (pictures.size() < kCubes && std::ranges::find(pictures, picture) == pictures.end()) {
            pictures.push_back(picture);
        }
    };
    for (const render_scene::SceneProbe* probe : probes) {
        if (knows(probe->environment)) {
            kAdd(probe->environment);
        }
    }
    // A last picture takes no cube that a new one is to have.
    for (const render_scene::SceneProbe* probe : probes) {
        const auto kLast = shown_.find(probe->entity);
        if (kLast != shown_.end() && hasCube(kLast->second.picture)) {
            kAdd(kLast->second.picture);
        }
    }
    return pictures;
}

std::vector<std::uint64_t> ProbeAtlas::lacks(const render_scene::SceneFrame& frame) const {
    std::vector<std::uint64_t> pictures = nearest(frame);
    std::erase_if(pictures, [this](std::uint64_t picture) {
        return hasCube(picture);
    });
    return pictures;
}

result::Status ProbeAtlas::declare(const render_scene::SceneFrame& frame,
                                   bool made,
                                   const render::DeviceTextures& textures,
                                   const FrameBlock& sky) {
    ++frame_;
    fills_.clear();
    waits_ = false;
    drawn_ = 0;
    behind_ = 0;
    atlas_ = {};
    wanted_.clear();
    // The atlas joins only a frame with probes to draw: a frame without
    // leaves its every face and mip out of the frame's tracking.
    if (made && !frame.probes.empty()) {
        if (const mrhiResult kImported = mrhiImportTexture(native_, texture_, &atlas_); kImported != mrhi_success) {
            return failed("the reflection probes' atlas could not join the frame", kImported);
        }
        wanted_ = nearest(frame);
        for (Cube& cube : cubes_) {
            if (std::ranges::find(wanted_, cube.picture) != wanted_.end()) {
                cube.used = frame_;
            }
        }
        for (const std::uint64_t kPicture : wanted_) {
            const std::uint64_t kSource = textures.resource(kPicture);
            if (hasCube(kPicture) || kSource == 0 || !textures.cube(kPicture)) {
                continue;
            }
            if (fills_.size() == kMostFills) {
                waits_ = true;
                break;
            }
            // A free cube, else the least lately drawn: there are as many as
            // are nearest, so one is not of them.
            const auto kTaken = std::ranges::min_element(cubes_, {}, &Cube::used);
            *kTaken = Cube{.picture = kPicture, .used = frame_};
            fills_.push_back(
                Fill{.cube = static_cast<std::uint32_t>(kTaken - cubes_.begin()), .source = resourceOf(kSource)});
        }
    }
    joined_ = atlas_.index1 != 0;
    mayAsk_ = kMostAsked;
    blocks_ = blocksOf(frame, sky);
    const auto kHasCube = [](const ProbeBlock& block) {
        return block.place[3] >= 0;
    };
    drawn_ = static_cast<std::size_t>(std::ranges::count_if(blocks_, kHasCube));
    own_ = blocks_.size();
    std::map<std::uint64_t, ShownPicture> shown;
    const auto kKeep = [&](const render_scene::SceneFrame& of) {
        for (const render_scene::SceneProbe& kProbe : of.probes) {
            if (kProbe.entity != 0) {
                shown.try_emplace(kProbe.entity, shownOf(kProbe));
            }
        }
    };
    kKeep(frame);
    if (frame.mirror.has_value() && frame.mirror->frame != nullptr) {
        const std::vector<ProbeBlock> kShown = blocksOf(*frame.mirror->frame, sky);
        blocks_.insert(blocks_.end(), kShown.begin(), kShown.end());
        kKeep(*frame.mirror->frame);
    }
    shown_ = std::move(shown);
    std::erase_if(asked_, [this](const auto& each) {
        return each.second.drawn != frame_;
    });
    // Without a cube to read its faces may never have been drawn into.
    read_ = std::ranges::any_of(blocks_, kHasCube);
    if (learned_.size() > kMostLearned) {
        std::erase_if(learned_, [&](const auto& each) {
            return std::ranges::find(frame.probes, each.first, &render_scene::SceneProbe::environment) ==
                       frame.probes.end() &&
                   std::ranges::none_of(shown_, [&each](const auto& last) {
                       return last.second.picture == each.first;
                   });
        });
        std::erase_if(outlooks_, [this](const auto& each) {
            return !learned_.contains(each.first);
        });
    }
    return {};
}

std::span<ProbeBlock> ProbeAtlas::rooms() noexcept {
    return std::span{blocks_}.first(own_);
}

std::size_t ProbeAtlas::mirrored() const noexcept {
    return own_;
}

void ProbeAtlas::shareRooms(const render_scene::SceneFrame& frame) noexcept {
    if (own_ == blocks_.size()) {
        return;
    }
    const render_scene::SceneFrame& kShown = *frame.mirror->frame;
    for (std::size_t at = 0; at < kShown.probes.size(); ++at) {
        const render_scene::SceneProbe& kProbe = kShown.probes[at];
        const auto kSame = std::ranges::find_if(frame.probes, [&](const render_scene::SceneProbe& probe) {
            double apart = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                apart = std::max(
                    apart,
                    std::abs((frame.eye[axis] + probe.position[axis]) - (kShown.eye[axis] + kProbe.position[axis])));
            }
            return probe.places != nullptr && probe.places == kProbe.places && probe.turn == kProbe.turn &&
                   probe.environment == kProbe.environment && apart < 0.01;
        });
        if (kSame == frame.probes.end()) {
            continue;
        }
        const std::array<float, 4> kPlace = blocks_[own_ + at].place;
        blocks_[own_ + at] = blocks_[static_cast<std::size_t>(kSame - frame.probes.begin())];
        blocks_[own_ + at].place = kPlace;
    }
}

result::Status ProbeAtlas::declareBlocks(std::uint64_t behind, std::vector<mrhiAccess>& writes) {
    behind_ = behind;
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = blockBytes();
    if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, &blocksResource_); kOutcome != mrhi_success) {
        return failed("the reflection probes could not be declared", kOutcome);
    }
    writes.push_back(wholeOf(blocksResource_, mrhi_accessCopyDestination));
    return {};
}

std::vector<PastWays> ProbeAtlas::waysOf(const render_scene::SceneFrame& frame, std::span<const ShownPicture> shown) {
    std::vector<PastWays> made(frame.probes.size());
    std::vector<std::pair<std::uint64_t, std::size_t>> rows;
    for (std::size_t at = 0; at < frame.probes.size(); ++at) {
        const auto kLearned = learned_.find(shown[at].picture);
        const auto kOutlook = outlooks_.find(shown[at].picture);
        // One without windows has no way past them.
        if (kLearned == learned_.end() || kOutlook == outlooks_.end() ||
            kLearned->second[0][3] * kEven >= 0.9999F * static_cast<float>(kOutlook->second.rooms)) {
            continue;
        }
        if (frame.probes[at].entity == 0) {
            // Nothing tells it apart in the next frame.
            askOn(frame, shown, at, outlooks_, made[at], 1);
            if (made[at].rowed) {
                askOn(frame, shown, at, outlooks_, made[at], kAskedWays);
            }
            continue;
        }
        Asked& kept = asked_[frame.probes[at].entity];
        kept.drawn = frame_;
        if (kept.ways.rowed && kept.ways.picture == shown[at].picture) {
            rows.emplace_back(kept.whole, at);
        } else {
            askOn(frame, shown, at, outlooks_, kept.ways, 1);
            kept.whole = 0;
        }
    }
    std::ranges::sort(rows);
    for (const auto& [kSince, kRow] : rows) {
        if (mayAsk_ == 0) {
            break;
        }
        Asked& kept = asked_[frame.probes[kRow].entity];
        mayAsk_ -= std::min(askOn(frame, shown, kRow, outlooks_, kept.ways, mayAsk_), mayAsk_);
        kept.whole = kept.ways.whole ? frame_ : kept.whole;
    }
    for (std::size_t at = 0; at < made.size(); ++at) {
        const auto kOfIt = asked_.find(frame.probes[at].entity);
        if (kOfIt != asked_.end() && kOfIt->second.drawn == frame_) {
            made[at] = kOfIt->second.ways;
        }
    }
    return made;
}

std::vector<ProbeBlock> ProbeAtlas::blocksOf(const render_scene::SceneFrame& frame, const FrameBlock& sky) {
    std::vector<ProbeBlock> made;
    std::vector<ShownPicture> shown;
    for (const render_scene::SceneProbe& kProbe : frame.probes) {
        shown.push_back(shownOf(kProbe));
    }
    const std::vector<PastWays> kWays = waysOf(frame, shown);
    for (std::size_t at = 0; at < frame.probes.size(); ++at) {
        const render_scene::SceneProbe& kProbe = frame.probes[at];
        ProbeBlock& block =
            made.emplace_back(ProbeBlock{.place = {kProbe.position[0], kProbe.position[1], kProbe.position[2], -1},
                                         .extent = {kProbe.half[0], kProbe.half[1], kProbe.half[2], 0},
                                         .turn = kProbe.turn,
                                         .light = {shown[at].intensity, 0, 0, 0}});
        const auto kLearned = learned_.find(shown[at].picture);
        if (kLearned == learned_.end()) {
            continue;
        }
        block.extent[3] = 1;
        block.irradiance = kLearned->second;
        // Its alpha counts the rooms it was taken in.
        const auto kOutlook = outlooks_.find(shown[at].picture);
        const float kOwn =
            1 / static_cast<float>(kOutlook != outlooks_.end() ? kOutlook->second.rooms : std::uint32_t{1});
        for (std::array<float, 4>& term : block.irradiance) {
            term[3] *= kOwn;
        }
        block.light[1] = kOwn;
        // The mean of its alpha short of one: it has windows.
        if (block.irradiance[0][3] * kEven < 0.9999F) {
            const PastWindows kPast = pastWindows(frame, at, kWays[at], sky);
            block.light[2] = 1;
            block.windows = {kPast.rooms[0], kPast.rooms[1], kPast.rooms[2], kPast.open};
            block.through = {kPast.all[0], kPast.all[1], kPast.all[2], 0};
        }
        const auto kHeld = std::ranges::find(cubes_, shown[at].picture, &Cube::picture);
        if (joined_ && kHeld != cubes_.end()) {
            block.place[3] = static_cast<float>(kHeld - cubes_.begin());
        }
    }
    if (made.empty()) {
        made.push_back(ProbeBlock{.place = {0, 0, 0, -1}});
    }
    return made;
}

mrhiResourceId ProbeAtlas::atlas() const noexcept {
    return read_ ? atlas_ : mrhiResourceId{};
}

mrhiResourceId ProbeAtlas::blocks() const noexcept {
    return blocksResource_;
}

std::uint64_t ProbeAtlas::blockBytes() const noexcept {
    return (blocks_.size() * sizeof(ProbeBlock)) + behind_;
}

namespace {

/// A room of the air's before it is laid down: the box it is, relative to the
/// eye, and how far from that.
struct RoomGiven {
    render::AirRoom room;
    std::array<float, 4> ball{};
    std::array<std::array<float, 3>, 3> axes{};
    float away = 0;
};

float along(const std::array<float, 3>& axis, const std::array<float, 3>& way) noexcept {
    return (axis[0] * way[0]) + (axis[1] * way[1]) + (axis[2] * way[2]);
}

/// Whether `outer` holds all of `inner`.
bool holds(const RoomGiven& outer, const RoomGiven& inner) noexcept {
    const std::array<float, 3> kApart = {
        inner.ball[0] - outer.ball[0], inner.ball[1] - outer.ball[1], inner.ball[2] - outer.ball[2]};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        float reaches = std::abs(along(outer.axes[axis], kApart));
        for (std::size_t side = 0; side < 3; ++side) {
            reaches += std::abs(along(outer.axes[axis], inner.axes[side])) * inner.room.extent[side];
        }
        if (reaches > outer.room.extent[axis]) {
            return false;
        }
    }
    return true;
}

/// How much light a way sees more or less at the most where the air in
/// `given[at]` has the light of the rooms it stands in, which have it where this
/// one does not. Endless for a room that stands whole in none.
float airOwn(const render::AirBlock& air, std::span<const RoomGiven> given, std::size_t at) noexcept {
    constexpr float kEndless = 1e30F;
    const RoomGiven& kRoom = given[at];
    const float kReach = std::sqrt(kRoom.ball[3]);
    // As much as the longest way through it scatters, where its air is thickest.
    float thick = 0;
    for (std::size_t layer = 0; layer < 2; ++layer) {
        const float kLow = air.eye[0] + kRoom.ball[1] - kReach;
        thick += air.layers[layer] * std::exp(std::min(-kLow * air.layers[layer + 2], 2.0F));
    }
    float apart = 0;
    for (const RoomGiven& other : given.subspan(at + 1)) {
        const bool kHeld = holds(other, kRoom);
        const std::array<float, 3> kApart = {
            other.ball[0] - kRoom.ball[0], other.ball[1] - kRoom.ball[1], other.ball[2] - kRoom.ball[2]};
        if (!kHeld && std::sqrt(along(kApart, kApart)) >= kReach + std::sqrt(other.ball[3])) {
            continue;
        }
        for (std::size_t channel = 0; channel < 3; ++channel) {
            apart = std::max(apart, std::abs(kRoom.room.light[channel] - other.room.light[channel]));
        }
        if (kHeld) {
            return std::min(thick * 2 * kReach, 1.0F) * apart;
        }
    }
    return kEndless;
}

} // namespace

void ProbeAtlas::giveRooms(render::AirBlock& air, const render_scene::SceneFrame& frame) const {
    if (air.around[3] < 0.5F) {
        return;
    }
    std::vector<RoomGiven> given;
    for (std::size_t at = 0; at < frame.probes.size() && given.size() < air.rooms.size(); ++at) {
        const ProbeBlock& kProbe = blocks_[at];
        if (kProbe.extent[3] < 0.5F) {
            continue;
        }
        const std::array<float, 3> kEye = render_scene::eyeIn(frame.probes[at]);
        render::AirRoom room{.eye = {kEye[0], kEye[1], kEye[2], 0}, .extent = kProbe.extent, .turn = kProbe.turn};
        const std::array<float, 3> kThrough = throughWindows(kProbe);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            // The irradiance's first term is the mean of all ways.
            room.light[channel] =
                std::max(frame.air.albedo[channel] *
                             ((kProbe.light[0] * kProbe.irradiance[0][channel] * kEven) + kThrough[channel]),
                         0.0F);
        }
        if (!given.empty()) {
            const render::AirRoom& kBefore = given.back().room;
            room.eye[3] = kBefore.eye[3] + (room.light == kBefore.light ? 0.0F : 1.0F);
        }
        given.push_back({.room = room,
                         .ball = {kProbe.place[0],
                                  kProbe.place[1],
                                  kProbe.place[2],
                                  (kProbe.extent[0] * kProbe.extent[0]) + (kProbe.extent[1] * kProbe.extent[1]) +
                                      (kProbe.extent[2] * kProbe.extent[2])},
                         .axes = render_scene::axesOf(frame.probes[at]),
                         .away = render_scene::awayFrom(frame.probes[at])});
    }
    // Within a row the nearest first, so each a way goes through meets the
    // one before it.
    std::ranges::stable_sort(given, {}, [](const RoomGiven& each) {
        return std::pair{each.room.eye[3], each.away};
    });
    float sum = 0;
    for (std::size_t at = 0; at < given.size(); ++at) {
        air.rooms[at] = given[at].room;
        sum += airOwn(air, given, at);
        air.rooms[at].extent[3] = sum;
        air.balls[at] = given[at].ball;
    }
    air.eye[1] = static_cast<float>(given.size());
    // The first that holds the eye: a way that ends in it need look no further.
    const auto kHolds = std::ranges::find_if(given, [](const RoomGiven& each) {
        return each.away <= 0;
    });
    air.eye[2] = kHolds != given.end() ? static_cast<float>(kHolds - given.begin() + 1) : 0.0F;
}

void ProbeAtlas::giveRooms(particles_gpu::LightBlock& light, const render_scene::SceneFrame& frame) const {
    std::size_t given = 0;
    for (std::size_t at = 0; at < frame.probes.size() && given < light.rooms.size(); ++at) {
        const ProbeBlock& kProbe = blocks_[at];
        if (kProbe.extent[3] < 0.5F) {
            continue;
        }
        particles_gpu::RoomBlock& room = light.rooms[given++];
        room.place = {kProbe.place[0], kProbe.place[1], kProbe.place[2], 0};
        room.extent = kProbe.extent;
        room.turn = kProbe.turn;
        room.around = aroundOf(kProbe.irradiance, {kProbe.light[0], kProbe.light[0], kProbe.light[0]});
        const std::array<float, 3> kThrough = throughWindows(kProbe);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            room.around[0][channel] += kThrough[channel];
        }
        // What comes from one side turns with the room.
        const std::array<std::array<float, 3>, 3> kAxes = render_scene::axesOf(frame.probes[at]);
        const std::array<std::array<float, 4>, 4> kOwn = room.around;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                room.around[axis + 1][channel] = (kAxes[0][axis] * kOwn[1][channel]) +
                                                 (kAxes[1][axis] * kOwn[2][channel]) +
                                                 (kAxes[2][axis] * kOwn[3][channel]);
            }
        }
    }
    light.around[0][3] = static_cast<float>(given);
}

std::size_t ProbeAtlas::drawn() const noexcept {
    return drawn_;
}

result::Status ProbeAtlas::addPasses() {
    for (Fill& fill : fills_) {
        const mrhiAccess kSource = wholeOf(fill.source, mrhi_accessSampled);
        for (std::uint32_t face = 0; face < 6; ++face) {
            for (std::uint32_t level = 0; level < kLevels; ++level) {
                mrhiPassDef def = mrhiDefaultPassDef();
                def.colorTargets[0].resource = atlas_;
                def.colorTargets[0].mip = level;
                def.colorTargets[0].layer = (fill.cube * 6) + face;
                def.colorTargets[0].load = mrhi_loadDiscard;
                def.colorTargets[0].store = mrhi_storeKeep;
                def.colorTargetCount = 1;
                def.accesses = &kSource;
                def.accessCount = 1;
                if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &fill.passes[(face * kLevels) + level]);
                    kAdded != mrhi_success) {
                    return failed("the reflection probes' atlas could not be drawn into", kAdded);
                }
            }
        }
    }
    return {};
}

result::Status ProbeAtlas::write(mrhiPassId upload) {
    if (const mrhiResult kOutcome = mrhiPass_WriteBuffer(
            native_, upload, blocksResource_, 0, blocks_.data(), blocks_.size() * sizeof(ProbeBlock));
        kOutcome != mrhi_success) {
        return failed("the reflection probes could not be written", kOutcome);
    }
    return {};
}

result::Status ProbeAtlas::record(const Pipelines& pipelines) {
    for (const Fill& kFill : fills_) {
        const std::array<mrhiBinding, 2> kBindings = {
            cubeAt(0, kFill.source),
            samplerAt(1, pipelines.materialSamplers[samplerOf(material::Filter::Linear, material::Address::Clamp)])};
        // The face and the mip each pass draws, as its first instance.
        for (std::uint32_t at = 0; at < kFill.passes.size(); ++at) {
            const mrhiPassId kPass = kFill.passes[at];
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_Begin(native_, kPass)) != mrhi_success ||
                (outcome = mrhiPass_SetGraphicsPipeline(native_, kPass, pipelines.probeFill.pipeline)) !=
                    mrhi_success ||
                (outcome = mrhiPass_SetBindings(native_, kPass, 0, kBindings.data(), kBindings.size())) !=
                    mrhi_success ||
                (outcome = mrhiPass_Draw(native_, kPass, 3, 1, 0, at)) != mrhi_success ||
                (outcome = mrhiPass_End(native_, kPass)) != mrhi_success) {
                return failed("a reflection probe's picture could not be drawn into the atlas", outcome);
            }
        }
    }
    return {};
}

void ProbeAtlas::ended(bool submitted) noexcept {
    if (!submitted) {
        for (const Fill& kFill : fills_) {
            cubes_[kFill.cube] = Cube{};
        }
    }
    fills_.clear();
}

} // namespace rawframe::render_scene_gpu
