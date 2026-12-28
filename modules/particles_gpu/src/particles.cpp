#include "rawframe/particles_gpu/particles.h"

#include "emitter_block.h"
#include "programs.h"
#include "rawframe/render/timing.h"
#include "rawframe/render/uploads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <limits>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::particles_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

mrhiBinding bufferAt(std::uint32_t slot, mrhiResourceId resource, std::uint64_t bytes) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = resource,
                       .offset = 0,
                       .size = bytes,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = {}};
}

mrhiBinding depthAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    return mrhiBinding{
        .slot = slot,
        .resource = resource,
        .offset = 0,
        .size = 0,
        .viewKind = mrhi_texture2d,
        .viewFormat = mrhi_formatNone,
        .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = mrhi_aspectDepthOnly},
        .sampler = {}};
}

mrhiBinding textureAt(std::uint32_t slot) noexcept {
    return mrhiBinding{
        .slot = slot,
        .resource = {},
        .offset = 0,
        .size = 0,
        .viewKind = mrhi_texture2d,
        .viewFormat = mrhi_formatNone,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}},
        .sampler = {}};
}

mrhiBinding samplerAt(std::uint32_t slot) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = {},
                       .offset = 0,
                       .size = 0,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = {}};
}

/// The stride between emitters', ribbons', or materials' blocks: no device
/// asks uniform offsets aligned past 256 bytes (Vulkan's and WebGPU's
/// bound).
constexpr std::uint64_t kBlockStride = 256;

/// A ribbon's point as the ribbons' shader reads it (std430): where
/// it is relative to the eye and its width; its color; and its texture's
/// coordinate along the ribbon.
constexpr std::uint64_t kPointBytes = 48;
/// The least there is of each buffer of the lamps: a square of their shadows, a
/// lamp, a cluster and an index.
constexpr std::array<std::uint64_t, 4> kLampBytes = {80, 80, 16, 4};

/// The land's maps that `with` names, or, for none, a texture that is held anyway,
/// which the shader then does not read.
LandMaps landOf(const Drawing& with, std::span<const Material> materials) noexcept {
    const std::uint64_t kAny = materials.front().color.texture;
    return with.land.value_or(LandMaps{.reaches = kAny, .heights = kAny});
}

/// A resource or sampler of the open frame from the key the host names it
/// by.
mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

mrhiSamplerId samplerOf(std::uint64_t key) noexcept {
    return mrhiSamplerId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                         .generation = static_cast<std::uint32_t>(key)};
}

/// An emitter the open frame draws: the first of the frame's records it draws,
/// and how many; and how it is drawn.
struct Drawn {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t material = 0;
    std::uint32_t corners = 6;
    /// Whether it is lit by how thick all that are so together are.
    bool hazy = false;
    /// Whether it is a part of a body that the sun shines on; and whether it lies in
    /// the shade of one, that may be out of the view.
    bool sunned = false;
    bool shaded = false;
    /// Whether it is put together with all of its body, in any order; and its
    /// body's channel.
    bool weighed = false;
    std::uint32_t channel = 0;
    /// How much of its large ones is drawn at half the side.
    float halves = 0;
};

/// Particles the open frame draws together, one after another in its records:
/// of one material, with as many corners each, and those that are hazy of one body
/// (`channel`); and whether any of them is hazy or sunned. Of a lit body's, how many
/// of the first are drawn into the whole picture, and of the last into the half one:
/// some between are in both.
struct Together {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t material = 0;
    std::uint32_t corners = 6;
    bool hazy = false;
    bool sunned = false;
    std::uint32_t channel = 0;
    std::uint32_t inWhole = 0;
    std::uint32_t inHalf = 0;
};

/// What one pass over the host's picture draws, farthest first: a lit body, put
/// together before it in a pass of its own (none in the first), then what lies in
/// its reach or before it. Both name some of the frame's `Together`.
struct Layer {
    std::uint32_t firstWeighed = 0;
    std::uint32_t weighed = 0;
    std::uint32_t firstPlain = 0;
    std::uint32_t plain = 0;
    /// The part of the picture the body is seen in: left, top, width, height.
    std::array<std::uint32_t, 4> seen{};
    /// Its channel, and whether any of it is drawn at half the side.
    std::uint32_t channel = 0;
    bool halves = false;
    std::optional<mrhiPassId> weighing;
    std::optional<mrhiPassId> weighingHalf;
    std::optional<mrhiPassId> drawing;
};

/// How high a lit body's particle is, in pixels, from which on some of it is drawn at
/// half the side, and from which on all of it is, as the shader has it.
constexpr std::array<float, 2> kInHalf = {128, 256};
/// How many times a body's large particles cover the picture, from which on some of
/// each is drawn so, and from which on all: for less the second picture costs what it
/// saves.
constexpr std::array<float, 2> kWorthHalf = {1, 2.5F};

/// Nought up to the first of `between`, one from the second on, and evenly bent
/// from the one to the other.
float smoothly(const std::array<float, 2>& between, float value) noexcept {
    const float kInto = std::clamp((value - between[0]) / (between[1] - between[0]), 0.0F, 1.0F);
    return kInto * kInto * (3 - (2 * kInto));
}

/// The most emitters of a frame, and cells of a flipbook: a record's word has
/// both.
constexpr std::uint32_t kMostInHalf = 0x10000;

static_assert(particles::kBodyChannels == 4, "a view names where each of four bodies begins and ends");

/// The two pictures of the lit bodies as the eye sees them, how thick they are and
/// where they begin and end: a square of so many cells across and down for each,
/// whatever the view's, two by two as the shader has it.
constexpr std::uint32_t kThickBodies = 2;
constexpr std::array<std::uint32_t, 2> kThickCells = {384, 216};
constexpr std::array<std::uint32_t, 2> kEndsCells = {64, 36};

/// The picture of the lit bodies as the sun sees them: 128 texels a side for
/// each of four, two by two, as the shader has it.
constexpr std::uint32_t kSunSide = 2 * particles::kSunTexels;

/// A streak's corners: eight quads, as the shaders cut it.
constexpr std::uint32_t kStreakCorners = 8 * 6;

/// What of a frame's particles and ribbons is uploaded: how many of each
/// emitter's, whether the ribbons are, and what it takes of the frame's
/// uploads.
struct Fitting {
    std::vector<std::uint32_t> counts;
    std::vector<std::uint32_t> unseen;
    bool ribbons = false;
    std::uint64_t bytes = 0;
};

Fitting fittingOf(const particles::Frame& frame, std::uint64_t most) {
    Fitting made{.counts = std::vector<std::uint32_t>(frame.emitters.size()),
                 .unseen = std::vector<std::uint32_t>(frame.unseen.size())};
    if (!frame.ribbons.empty()) {
        const std::uint64_t kRibbons =
            render::bufferUploadBytes(std::uint64_t{frame.ribbonPoints.size()} * kPointBytes) +
            render::bufferUploadBytes(std::uint64_t{frame.ribbons.size()} * kBlockStride);
        made.ribbons = kRibbons <= most;
        made.bytes = made.ribbons ? kRibbons : 0;
    }
    if (frame.emitters.empty()) {
        return made;
    }
    // Every emitter's block, then the records in what whole writes leave.
    const std::uint64_t kBeside =
        made.bytes +
        render::bufferUploadBytes(std::uint64_t{frame.emitters.size() + frame.unseen.size()} * kBlockStride);
    const std::uint64_t kStep = render::bufferUploadBytes(1);
    const std::uint64_t kLeft = most > kBeside ? (most - kBeside) / kStep * kStep : 0;
    std::uint64_t room = kLeft / sizeof(particles::ParticleRecord);
    std::uint64_t taken = 0;
    // Drawn farthest first: the last is the nearest. What only shades comes
    // after all that is drawn.
    const auto kFit = [&](std::span<const particles::EmitterDraw> emitters, std::vector<std::uint32_t>& counts) {
        for (std::size_t at = emitters.size(); at-- > 0;) {
            const particles::EmitterDraw& kEmitter = emitters[at];
            // What the frame does not hold is not drawn.
            if (kEmitter.first > frame.records.size() || kEmitter.count > frame.records.size() - kEmitter.first) {
                continue;
            }
            counts[at] = static_cast<std::uint32_t>(std::min<std::uint64_t>(kEmitter.count, room));
            room -= counts[at];
            taken += counts[at];
        }
    };
    kFit(frame.emitters, made.counts);
    kFit(frame.unseen, made.unseen);
    if (taken > 0) {
        made.bytes = kBeside + render::bufferUploadBytes(taken * sizeof(particles::ParticleRecord));
    }
    return made;
}

} // namespace

std::uint64_t uploadBytesOf(const particles::Frame& frame, std::uint64_t most) {
    return fittingOf(frame, most).bytes;
}

struct Particles::State {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    /// Its shader and pipelines, perhaps shared.
    std::shared_ptr<Programs> programs;
    /// The open frame's: whether it draws particles, and ribbons; its
    /// emitters' blocks, at a stride every device's uniform offsets allow;
    /// its particles; its ribbons' points and blocks; its
    /// materials; its view; and what it declared.
    bool emitting = false;
    bool ribboned = false;
    std::vector<std::uint8_t> blocks;
    std::vector<Drawn> drawing;
    /// Those drawn together, in `records`' order, and after them those that
    /// only shade others.
    std::vector<Together> together;
    std::vector<Together> shading;
    /// The passes over the host's picture, and the particles of each in turn: what
    /// is plain and lies before all bodies, then each body and what is plain and
    /// lies past none farther (`layOut`).
    std::vector<Layer> layers;
    std::array<std::vector<particles::Turn>, (2 * particles::kBodyChannels) + 1> turns;
    std::size_t apart = 0;
    /// The body put together, and how thick it is there; and its large particles at
    /// half the side.
    std::array<mrhiResourceId, 2> weighedInto{};
    std::array<mrhiResourceId, 2> halfInto{};
    std::vector<particles::ParticleRecord> records;
    std::uint64_t leftOut = 0;
    std::vector<std::array<float, 12>> points;
    std::vector<std::uint8_t> ribbonBlocks;
    std::vector<std::uint32_t> ribbonCounts;
    std::vector<std::uint32_t> ribbonMaterials;
    std::vector<Material> materials;
    std::vector<std::uint8_t> materialBlocks;
    ViewBlock view;
    Drawing with;
    mrhiResourceId recordsResource{};
    mrhiResourceId blocksResource{};
    mrhiResourceId pointsResource{};
    mrhiResourceId ribbonsResource{};
    mrhiResourceId materialsResource{};
    mrhiResourceId viewResource{};
    mrhiResourceId depth{};
    mrhiResourceId sunMap{};
    mrhiResourceId landMap{};
    mrhiResourceId landHeights{};
    /// The lamps' shadows, and their buffers in the order of `Lamps`; what stands
    /// in where there are none.
    mrhiResourceId lampMap{};
    std::array<mrhiBinding, 4> lampBuffers{};
    mrhiResourceId exposure{};
    mrhiResourceId billows{};
    mrhiResourceId wayEnds{};
    std::optional<mrhiPassId> endsPass;
    mrhiResourceId thickness{};
    mrhiResourceId whole{};
    std::optional<mrhiPassId> thicknessPass;
    std::array<mrhiResourceId, kSunPasses> sunBodies{};
    std::array<std::optional<mrhiPassId>, kSunPasses> sunPasses{};
    std::optional<mrhiPassId> billowsPass;
    /// Whether the open frame draws what wears; and whether it leaves some
    /// out for what is still being made.
    bool wearing = false;
    bool waits = false;
    Programs::Made pipelines;
    std::optional<mrhiPassId> uploadPass;
    std::optional<mrhiPassId> depthPass;

    [[nodiscard]] std::uint64_t recordBytes() const noexcept {
        return records.size() * sizeof(particles::ParticleRecord);
    }

    /// Where a material's place puts it among the open frame's.
    [[nodiscard]] std::uint32_t placeOf(std::uint32_t material) const noexcept {
        return material < materials.size() ? material : 0;
    }

    /// An emitter's block taken into the open frame, and how its nearest `count`
    /// particles are drawn.
    Drawn take(const particles::EmitterDraw& emitter, std::uint32_t count) {
        const std::size_t kAt = blocks.size();
        blocks.resize(kAt + kBlockStride);
        const std::uint32_t kMaterial = placeOf(emitter.material);
        const EmitterBlock kBlock = blockOf(emitter);
        std::memcpy(blocks.data() + kAt, &kBlock, sizeof(kBlock));
        // A streak is lit by nothing, and a surface adds to no haze.
        const bool kHazy = emitter.lit && !emitter.surface && emitter.streak <= 0;
        // Its last are its nearest.
        return {.first = emitter.first + (emitter.count - count),
                .count = count,
                .material = kMaterial,
                .corners = emitter.streak > 0 ? kStreakCorners : 6,
                .hazy = kHazy,
                .sunned = kHazy && emitter.sun.width > 0,
                .shaded = emitter.surface && emitter.sun.width > 0,
                .weighed = particles::gathers(emitter),
                .channel = emitter.channel % particles::kBodyChannels};
    }

    /// One particle, of the emitter whose block is at `emitter`, after those
    /// `into` has; the first `apart` of those are drawn by themselves.
    void
    append(particles::ParticleRecord record, std::uint32_t emitter, const Drawn& drawn, std::vector<Together>& into) {
        if (into.empty() || into.back().material != drawn.material || into.back().corners != drawn.corners ||
            (into.back().hazy && drawn.hazy && into.back().channel != drawn.channel) || into.size() <= apart) {
            into.push_back({.first = static_cast<std::uint32_t>(records.size()),
                            .material = drawn.material,
                            .corners = drawn.corners,
                            .channel = drawn.channel});
        }
        Together& these = into.back();
        ++these.count;
        these.hazy = these.hazy || drawn.hazy;
        these.sunned = these.sunned || drawn.sunned;
        record.cell = std::min(record.cell, kMostInHalf - 1) | (emitter << 16U);
        records.push_back(record);
    }

    /// Where a lit body lies as the view sees it: how far ahead it ends, and its
    /// sides in the picture from -1 to 1, its least first.
    struct Seen {
        float far = 0;
        std::array<float, 2> least{1, 1};
        std::array<float, 2> most{-1, -1};
        /// How many times its large particles cover the view.
        float covered = 0;
    };

    /// How far ahead of the eye a place is.
    [[nodiscard]] float aheadOf(const std::array<float, 3>& place) const noexcept {
        const std::array<float, 16>& kBy = view.viewProjection;
        return (kBy[3] * place[0]) + (kBy[7] * place[1]) + (kBy[11] * place[2]) + kBy[15];
    }

    /// How large a particle is by how many pixels it is high, from nought to one, as
    /// the shader has it (`inHalf`).
    [[nodiscard]] float largeness(const particles::ParticleRecord& record) const noexcept {
        const std::array<float, 16>& kBy = view.viewProjection;
        const float kUp = (kBy[1] * view.up[0]) + (kBy[5] * view.up[1]) + (kBy[9] * view.up[2]);
        const float kTall = std::abs(kUp) * record.size / std::max(2 * aheadOf(record.place), 1e-3F) * view.lens[3];
        return smoothly(kInHalf, kTall);
    }

    /// How much of it is drawn at half the side.
    [[nodiscard]] float inHalf(const Drawn& drawn, const particles::ParticleRecord& record) const noexcept {
        return drawn.halves > 0 ? drawn.halves * largeness(record) : 0.0F;
    }

    void widen(Seen& body, const particles::ParticleRecord& record) const noexcept {
        const float kAhead = aheadOf(record.place);
        const float kRadius = 0.5F * record.size;
        body.far = std::max(body.far, std::max(kAhead + kRadius, 1e-3F));
        if (kAhead <= 0) {
            return;
        }
        float covered = largeness(record);
        // A square that faces the eye, turned any way.
        const std::array<float, 16>& kBy = view.viewProjection;
        for (std::size_t axis = 0; axis < 2; ++axis) {
            const std::array<float, 4>& kAlong = axis == 0 ? view.right : view.up;
            float middle = kBy.at(12 + axis);
            float wide = 0;
            for (std::size_t each = 0; each < 3; ++each) {
                middle += kBy.at((4 * each) + axis) * record.place.at(each);
                wide += kBy.at((4 * each) + axis) * kAlong.at(each);
            }
            // Of its square, as if it were not turned, what is in the view.
            const float kSide = std::abs(wide) * kRadius;
            covered *=
                std::max(std::min((middle + kSide) / kAhead, 1.0F) - std::max((middle - kSide) / kAhead, -1.0F), 0.0F) /
                2;
            wide = 1.4143F * kSide;
            body.least.at(axis) = std::min(body.least.at(axis), (middle - wide) / kAhead);
            body.most.at(axis) = std::max(body.most.at(axis), (middle + wide) / kAhead);
        }
        body.covered += covered;
    }

    /// The host's region of the picture: left, top, width and height.
    [[nodiscard]] std::array<std::uint32_t, 4> regionOf() const noexcept {
        return with.region.value_or(std::array<std::uint32_t, 4>{0, 0, with.size[0], with.size[1]});
    }

    /// The pixels a body is seen in.
    [[nodiscard]] std::array<std::uint32_t, 4> pixelsOf(const Seen& body) const noexcept {
        const std::array<std::uint32_t, 4> kRegion = regionOf();
        std::array<std::uint32_t, 4> made{};
        for (std::size_t axis = 0; axis < 2; ++axis) {
            // Down the picture is down in the view.
            const float kFrom = axis == 0 ? body.least[0] : -body.most[1];
            const float kTo = axis == 0 ? body.most[0] : -body.least[1];
            const auto kSide = static_cast<float>(kRegion.at(2 + axis));
            const float kFirst = std::floor(std::clamp((kFrom + 1) * 0.5F, 0.0F, 1.0F) * kSide);
            const float kLast = std::ceil(std::clamp((kTo + 1) * 0.5F, 0.0F, 1.0F) * kSide);
            made.at(axis) = kRegion.at(axis) + static_cast<std::uint32_t>(kFirst);
            made.at(2 + axis) = static_cast<std::uint32_t>(std::max(kLast - kFirst, 0.0F));
        }
        return made;
    }

    /// The particles `taken` (their emitters by their places in `drawing`),
    /// farthest first but for the bodies' own, which come last, laid out in layers. A lit body is put together in any
    /// order and has one place among the rest: what lies past its end comes before it, and what lies in its reach or
    /// before it comes after, dimmed by the shader by as much of the body as is before that.
    void layOut(const particles::Frame& frame, std::span<const particles::Turn> taken) {
        std::array<Seen, particles::kBodyChannels> bodies{};
        for (const particles::Turn& kTurn : taken) {
            if (const Drawn& kDrawn = drawing[kTurn.emitter]; kDrawn.weighed) {
                widen(bodies.at(kDrawn.channel), frame.records[kTurn.record]);
            }
        }
        // What is drawn over everything goes by no depth, which the half picture is
        // brought back by.
        for (std::size_t at = 0; at < drawing.size(); ++at) {
            Drawn& drawn = drawing[at];
            if (drawn.weighed && (materials[drawn.material].block.flags[0] & kOverEverything) == 0) {
                drawn.halves = smoothly(kWorthHalf, bodies.at(drawn.channel).covered);
                const float kLit = 1 + drawn.halves;
                std::memcpy(blocks.data() + (at * kBlockStride) + offsetof(EmitterBlock, lit), &kLit, sizeof(kLit));
            }
        }
        // The bodies there are, the one that ends farthest first, and each one's
        // place among them.
        std::array<std::uint32_t, particles::kBodyChannels> order{};
        std::iota(order.begin(), order.end(), 0U);
        std::ranges::stable_sort(order, std::greater{}, [&](std::uint32_t channel) {
            return bodies.at(channel).far;
        });
        std::array<std::size_t, particles::kBodyChannels> places{};
        std::size_t count = 0;
        for (const std::uint32_t kChannel : order) {
            const Seen& kBody = bodies.at(kChannel);
            view.bodyFar.at(kChannel) = kBody.far;
            places.at(kChannel) = count;
            count += kBody.far > 0 ? 1U : 0U;
        }
        for (std::vector<particles::Turn>& each : turns) {
            each.clear();
        }
        for (const particles::Turn& kTurn : taken) {
            const Drawn& kDrawn = drawing[kTurn.emitter];
            std::size_t place = kDrawn.weighed ? (2 * places.at(kDrawn.channel)) + 1 : 0;
            if (!kDrawn.weighed && count > 0) {
                const float kAhead = aheadOf(frame.records[kTurn.record].place);
                place = 2 * static_cast<std::size_t>(std::ranges::count_if(bodies, [&](const Seen& body) {
                            return body.far > 0 && body.far >= kAhead;
                        }));
            }
            turns.at(place).push_back(kTurn);
        }
        const auto kLay = [&](const std::vector<particles::Turn>& these, std::uint32_t& first, std::uint32_t& many) {
            apart = together.size();
            for (const particles::Turn& kTurn : these) {
                const particles::ParticleRecord& kRecord = frame.records[kTurn.record];
                append(kRecord, kTurn.emitter, drawing[kTurn.emitter], together);
                const float kHalf = inHalf(drawing[kTurn.emitter], kRecord);
                together.back().inWhole += kHalf < 1 ? 1U : 0U;
                together.back().inHalf += kHalf > 0 ? 1U : 0U;
            }
            first = static_cast<std::uint32_t>(apart);
            many = static_cast<std::uint32_t>(together.size() - apart);
        };
        for (std::size_t at = 0; at <= count; ++at) {
            Layer layer;
            if (at > 0) {
                // In any order, so those of a material are drawn together.
                const auto kMaterial = [&](const particles::Turn& turn) {
                    return drawing[turn.emitter].material;
                };
                std::vector<particles::Turn>& body = turns.at((2 * at) - 1);
                // Those in the whole picture alone, those in both, and those in the
                // half one alone, so that each picture's follow one another.
                const auto kPicture = [&](const particles::Turn& turn) {
                    const float kHalf = inHalf(drawing[turn.emitter], frame.records[turn.record]);
                    return kHalf <= 0 ? 0 : kHalf < 1 ? 1 : 2;
                };
                std::ranges::stable_partition(body, [&](const particles::Turn& turn) {
                    return kPicture(turn) == 0;
                });
                std::ranges::stable_partition(body, [&](const particles::Turn& turn) {
                    return kPicture(turn) < 2;
                });
                if (!std::ranges::is_sorted(body, {}, kMaterial)) {
                    std::ranges::stable_sort(body, {}, kMaterial);
                }
                kLay(body, layer.firstWeighed, layer.weighed);
                layer.channel = order.at(at - 1);
                layer.seen = pixelsOf(bodies.at(layer.channel));
                for (std::uint32_t each = 0; each < layer.weighed; ++each) {
                    layer.halves = layer.halves || together[layer.firstWeighed + each].inHalf > 0;
                }
            }
            kLay(turns.at(2 * at), layer.firstPlain, layer.plain);
            layers.push_back(layer);
        }
    }

    /// Whether what is drawn asks how deep in a body it lies toward the sun.
    [[nodiscard]] bool sunShows() const noexcept {
        return std::ranges::any_of(drawing, [](const Drawn& each) {
            return each.sunned || each.shaded;
        });
    }

    void declareEmitters(const particles::Frame& frame, const Fitting& fits) {
        // Where each of the frame's emitters is among the drawn.
        std::vector<std::optional<std::uint32_t>> places(frame.emitters.size());
        for (std::size_t at = 0; at < frame.emitters.size(); ++at) {
            const particles::EmitterDraw& emitter = frame.emitters[at];
            const std::uint32_t kCount = drawing.size() < kMostInHalf ? fits.counts[at] : 0;
            // Each waits for what it is drawn with alone: its blend's
            // pipeline, its noise if it wears, its light's if it is lit.
            if (!pipelines.particles.at(static_cast<std::size_t>(materials[placeOf(emitter.material)].blend)) ||
                (emitter.wear.has_value() && !wearing) ||
                (emitter.lit && (!emitter.surface || emitter.sun.width > 0) && !pipelines.light)) {
                waits = true;
                continue;
            }
            leftOut += emitter.count - kCount;
            if (kCount == 0) {
                continue;
            }
            places[at] = static_cast<std::uint32_t>(drawing.size());
            drawing.push_back(take(emitter, kCount));
        }
        // By the frame's turns, or one emitter after another.
        std::vector<particles::Turn> taken;
        for (const particles::Turn& kTurn : frame.order) {
            if (kTurn.emitter >= places.size() || !places[kTurn.emitter].has_value()) {
                continue;
            }
            const Drawn& kDrawn = drawing[*places[kTurn.emitter]];
            if (kTurn.record >= kDrawn.first && kTurn.record - kDrawn.first < kDrawn.count) {
                taken.push_back({.record = kTurn.record, .emitter = *places[kTurn.emitter]});
            }
        }
        for (std::uint32_t at = 0; at < drawing.size() && frame.order.empty(); ++at) {
            for (std::uint32_t each = 0; each < drawing[at].count; ++each) {
                taken.push_back({.record = drawing[at].first + each, .emitter = at});
            }
        }
        layOut(frame, taken);
        emitting = !together.empty();
        if (!emitting) {
            // Nothing drawn has a turn: a frame that no player made.
            drawing.clear();
        }
        const bool kSunned = sunShows();
        apart = 0;
        // In any order, so those of a material are drawn together.
        std::vector<std::size_t> shades(kSunned ? frame.unseen.size() : 0);
        std::iota(shades.begin(), shades.end(), std::size_t{0});
        std::ranges::stable_sort(shades, {}, [&](std::size_t at) {
            return std::pair{placeOf(frame.unseen[at].material), frame.unseen[at].channel};
        });
        for (const std::size_t at : shades) {
            const std::size_t kBlock = blocks.size() / kBlockStride;
            if (fits.unseen[at] > 0 && kBlock < kMostInHalf) {
                appendAll(frame, static_cast<std::uint32_t>(kBlock), take(frame.unseen[at], fits.unseen[at]), shading);
            }
        }
    }

    void
    appendAll(const particles::Frame& frame, std::uint32_t emitter, const Drawn& drawn, std::vector<Together>& into) {
        for (const particles::ParticleRecord& kRecord : std::span{frame.records}.subspan(drawn.first, drawn.count)) {
            append(kRecord, emitter, drawn, into);
        }
    }

    void declareRibbons(const particles::Frame& frame, const Fitting& fits) {
        if (!fits.ribbons) {
            return;
        }
        points.reserve(frame.ribbonPoints.size());
        for (const particles::RibbonPoint& kPoint : frame.ribbonPoints) {
            points.push_back({kPoint.place[0],
                              kPoint.place[1],
                              kPoint.place[2],
                              kPoint.width,
                              kPoint.color[0],
                              kPoint.color[1],
                              kPoint.color[2],
                              kPoint.color[3],
                              kPoint.along,
                              0,
                              0,
                              0});
        }
        for (const particles::Ribbon& kRibbon : frame.ribbons) {
            if (!pipelines.ribbons.at(static_cast<std::size_t>(materials[placeOf(kRibbon.material)].blend))) {
                waits = true;
                continue;
            }
            const std::size_t kAt = ribbonBlocks.size();
            ribbonBlocks.resize(kAt + kBlockStride);
            const std::array<std::uint32_t, 4> kRange = {kRibbon.first, kRibbon.count, 0, 0};
            std::memcpy(ribbonBlocks.data() + kAt, kRange.data(), sizeof(kRange));
            ribbonCounts.push_back(kRibbon.count);
            ribbonMaterials.push_back(placeOf(kRibbon.material));
        }
        ribboned = !ribbonCounts.empty();
    }

    /// A buffer of `bytes` the open frame makes, written by the upload pass.
    result::Status declareBuffer(std::uint64_t bytes, mrhiResourceId& made, std::vector<mrhiAccess>& writes) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = bytes;
        if (const mrhiResult kDeclared = mrhiDeclareBuffer(native, &def, &made); kDeclared != mrhi_success) {
            return failed("the particles' buffers could not be declared", kDeclared);
        }
        writes.push_back(wholeOf(made, mrhi_accessCopyDestination));
        return {};
    }

    result::Status addPass(const mrhiPassDef& def, std::optional<mrhiPassId>& made) {
        mrhiPassId added{};
        if (const mrhiResult kAdded = mrhiAddPass(native, &def, &added); kAdded != mrhi_success) {
            return failed("a particles' pass could not be added", kAdded);
        }
        made = added;
        return {};
    }

    /// The noise smoke wears away by, joined to the open frame, and filled in
    /// it where one that wears is the first to be drawn.
    result::Status declareBillows() {
        if (const mrhiResult kImported =
                mrhiImportTexture(native, wearing ? programs->billows : programs->noBillows, &billows);
            kImported != mrhi_success) {
            return failed("the billows could not join the frame", kImported);
        }
        if (programs->billowsFilled || !wearing) {
            return {};
        }
        const mrhiAccess kWrites = wholeOf(billows, mrhi_accessStorageWrite);
        mrhiPassDef def = mrhiDefaultPassDef();
        def.accesses = &kWrites;
        def.accessCount = 1;
        return addPass(def, billowsPass);
    }

    result::Status recordBillows() {
        mrhiBinding made = textureAt(0);
        made.resource = billows;
        made.viewKind = mrhi_texture3d;
        made.range.mipCount = 1;
        constexpr std::uint32_t kGroups = kBillowsSide / kBillowsGroup;
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native, *billowsPass)) != mrhi_success ||
            (outcome = mrhiPass_SetComputePipeline(native, *billowsPass, programs->billowsPipeline)) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native, *billowsPass, 0, &made, 1)) != mrhi_success ||
            (outcome = mrhiPass_Dispatch(native, *billowsPass, kGroups, kGroups, kGroups)) != mrhi_success ||
            (outcome = mrhiPass_End(native, *billowsPass)) != mrhi_success) {
            return failed("the billows could not be filled", outcome);
        }
        return {};
    }

    result::Status declare(const particles::Frame& frame,
                           std::span<const Material> given,
                           const ViewBlock& seen,
                           const Drawing& drawingWith) {
        emitting = false;
        ribboned = false;
        drawing.clear();
        shading.clear();
        together.clear();
        records.clear();
        leftOut = 0;
        waits = false;
        blocks.clear();
        points.clear();
        ribbonBlocks.clear();
        ribbonCounts.clear();
        ribbonMaterials.clear();
        endsPass.reset();
        thicknessPass.reset();
        sunPasses = {};
        billowsPass.reset();
        uploadPass.reset();
        depthPass.reset();
        layers.clear();
        if (frame.emitters.empty() && frame.ribbons.empty()) {
            return {};
        }
        // The materials as the draws find them by place: none is a plain
        // one.
        materials.assign(given.begin(), given.end());
        if (materials.empty()) {
            materials.emplace_back();
        }
        // The pipelines of the blends the frame draws with.
        std::array<bool, kBlends> wanted{};
        for (const particles::EmitterDraw& kEmitter : frame.emitters) {
            wanted.at(static_cast<std::size_t>(materials[placeOf(kEmitter.material)].blend)) = true;
        }
        for (const particles::Ribbon& kRibbon : frame.ribbons) {
            wanted.at(static_cast<std::size_t>(materials[placeOf(kRibbon.material)].blend)) = true;
        }
        RAWFRAME_TRY_ASSIGN(pipelines, programs->ready(wanted));
        wearing = std::ranges::any_of(frame.emitters, [](const particles::EmitterDraw& each) {
            return each.wear.has_value();
        });
        if (wearing) {
            RAWFRAME_TRY_ASSIGN(wearing, programs->wears());
        }
        const Fitting kFits = fittingOf(frame, drawingWith.uploadBytes);
        view = seen;
        with = drawingWith;
        const std::array<std::uint32_t, 4> kRegion = regionOf();
        view.lens[2] = static_cast<float>(kRegion[2]);
        view.lens[3] = static_cast<float>(kRegion[3]);
        declareEmitters(frame, kFits);
        declareRibbons(frame, kFits);
        if (!emitting && !ribboned) {
            layers.clear();
            return {};
        }
        materialBlocks.assign(materials.size() * kBlockStride, 0);
        for (std::size_t at = 0; at < materials.size(); ++at) {
            std::memcpy(materialBlocks.data() + (at * kBlockStride), &materials[at].block, sizeof(MaterialBlock));
        }
        RAWFRAME_TRY(declareBillows());
        // The upload pass writes what the others read.
        std::vector<mrhiAccess> writes;
        RAWFRAME_TRY(declareBuffer(materialBlocks.size(), materialsResource, writes));
        RAWFRAME_TRY(declareBuffer(sizeof(ViewBlock), viewResource, writes));
        if (emitting) {
            RAWFRAME_TRY(declareBuffer(blocks.size(), blocksResource, writes));
            RAWFRAME_TRY(declareBuffer(recordBytes(), recordsResource, writes));
        }
        if (ribboned) {
            RAWFRAME_TRY(declareBuffer(points.size() * kPointBytes, pointsResource, writes));
            RAWFRAME_TRY(declareBuffer(ribbonBlocks.size(), ribbonsResource, writes));
        }
        // An exposure of one, and a depth of nought, where the host has
        // none.
        if (!with.exposure.has_value()) {
            RAWFRAME_TRY(declareBuffer(16, exposure, writes));
        } else {
            exposure = resourceOf(*with.exposure);
        }
        if (!with.depth.has_value()) {
            mrhiTextureDef def = mrhiDefaultTextureDef();
            def.format = mrhi_formatDepth32Float;
            def.width = 1;
            def.height = 1;
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &def, &depth); kDeclared != mrhi_success) {
                return failed("the particles' depth could not be declared", kDeclared);
            }
        } else {
            depth = resourceOf(*with.depth);
        }
        sunMap = with.sunMap.has_value() ? resourceOf(*with.sunMap) : depth;
        const LandMaps kLand = landOf(with, materials);
        landMap = resourceOf(kLand.reaches);
        landHeights = resourceOf(kLand.heights);
        lampMap = with.lamps.has_value() ? resourceOf(with.lamps->map) : depth;
        for (std::uint32_t at = 0; at < lampBuffers.size(); ++at) {
            // Any numbers stand there, as many as one lamp has: an emitter's, or
            // a ribbon's first points.
            lampBuffers.at(at) = bufferAt(1 + at, emitting ? blocksResource : pointsResource, kLampBytes.at(at));
        }
        if (with.lamps.has_value()) {
            std::uint32_t slot = 1;
            for (const Lamps::Buffer& kBuffer :
                 {with.lamps->squares, with.lamps->lamps, with.lamps->ranges, with.lamps->indices}) {
                lampBuffers.at(slot - 1) = bufferAt(slot, resourceOf(kBuffer.key), kBuffer.bytes);
                ++slot;
            }
        }
        mrhiPassDef uploadDef = mrhiDefaultPassDef();
        uploadDef.accesses = writes.data();
        uploadDef.accessCount = static_cast<std::uint32_t>(writes.size());
        RAWFRAME_TRY(addPass(uploadDef, uploadPass));
        if (!with.depth.has_value()) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.depthTarget.resource = depth;
            def.depthTarget.depthLoad = mrhi_loadClear;
            def.depthTarget.depthStore = mrhi_storeKeep;
            def.depthTarget.clearDepth = 0;
            RAWFRAME_TRY(addPass(def, depthPass));
        }
        // The drawing, over the host's picture.
        std::vector<mrhiAccess> reads = {wholeOf(viewResource, mrhi_accessUniform),
                                         wholeOf(materialsResource, mrhi_accessUniform),
                                         wholeOf(exposure, mrhi_accessStorageRead),
                                         wholeOf(billows, mrhi_accessSampled)};
        mrhiAccess behind = wholeOf(depth, mrhi_accessSampled);
        behind.range.aspect = mrhi_aspectDepthOnly;
        reads.push_back(behind);
        if (with.sunMap.has_value()) {
            behind.resource = sunMap;
            reads.push_back(behind);
        }
        if (with.lamps.has_value()) {
            behind.resource = lampMap;
            reads.push_back(behind);
            for (const mrhiBinding& kBuffer : lampBuffers) {
                reads.push_back(wholeOf(kBuffer.resource, mrhi_accessStorageRead));
            }
        }
        if (emitting) {
            reads.push_back(wholeOf(blocksResource, mrhi_accessStorageRead));
            reads.push_back(wholeOf(recordsResource, mrhi_accessStorageRead));
        }
        if (ribboned) {
            reads.push_back(wholeOf(pointsResource, mrhi_accessStorageRead));
            reads.push_back(wholeOf(ribbonsResource, mrhi_accessUniform));
        }
        // Each texture a drawn material samples, once.
        std::set<std::uint64_t> textures{kLand.reaches, kLand.heights};
        for (const std::uint32_t kMaterial : ribbonMaterials) {
            textures.insert(materials[kMaterial].color.texture);
            textures.insert(materials[kMaterial].emission.texture);
            textures.insert(materials[kMaterial].normal.texture);
        }
        for (const Drawn& kDrawn : drawing) {
            textures.insert(materials[kDrawn.material].color.texture);
            textures.insert(materials[kDrawn.material].emission.texture);
            textures.insert(materials[kDrawn.material].normal.texture);
        }
        for (const std::uint64_t kTexture : textures) {
            if (kTexture != 0) {
                reads.push_back(wholeOf(resourceOf(kTexture), mrhi_accessSampled));
            }
        }
        RAWFRAME_TRY(declareLight(reads));
        return declareLayers(reads);
    }

    /// The two pictures a lit body is put together in: its light, and how thick it is.
    result::Status declareWeighed(const std::array<std::uint32_t, 2>& size, std::array<mrhiResourceId, 2>& into) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.width = size[0];
        def.height = size[1];
        for (std::size_t at = 0; at < into.size(); ++at) {
            def.format = at == 0 ? mrhi_formatRgba16Float : mrhi_formatR16Float;
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &def, &into.at(at));
                kDeclared != mrhi_success) {
                return failed("the picture of a lit body could not be declared", kDeclared);
            }
        }
        return {};
    }

    /// The pass that puts a lit body together in `into`, and may read `reads`.
    result::Status declareWeighing(const std::array<mrhiResourceId, 2>& into,
                                   const std::vector<mrhiAccess>& reads,
                                   std::optional<mrhiPassId>& weighing) {
        mrhiPassDef def = mrhiDefaultPassDef();
        for (std::size_t each = 0; each < into.size(); ++each) {
            def.colorTargets[each].resource = into.at(each);
            def.colorTargets[each].load = mrhi_loadClear;
            def.colorTargets[each].store = mrhi_storeKeep;
        }
        def.colorTargetCount = into.size();
        def.accesses = reads.data();
        def.accessCount = static_cast<std::uint32_t>(reads.size());
        if (with.timed != nullptr) {
            render::timePass(*with.timed, def, "particle-bodies");
        }
        return addPass(def, weighing);
    }

    /// The passes that put each lit body together and draw over the host's picture,
    /// all of which may read `reads`. The bodies share the pictures they are put
    /// together in, one after another.
    result::Status declareLayers(std::vector<mrhiAccess>& reads) {
        if (layers.size() > 1) {
            RAWFRAME_TRY(declareWeighed(with.size, weighedInto));
        }
        if (std::ranges::any_of(layers, &Layer::halves)) {
            RAWFRAME_TRY(declareWeighed({(with.size[0] + 1) / 2, (with.size[1] + 1) / 2}, halfInto));
        }
        const std::size_t kReads = reads.size();
        for (std::size_t at = 0; at < layers.size(); ++at) {
            Layer& layer = layers[at];
            reads.resize(kReads);
            if (layer.weighed > 0) {
                RAWFRAME_TRY(declareWeighing(weighedInto, reads, layer.weighing));
                if (layer.halves) {
                    RAWFRAME_TRY(declareWeighing(halfInto, reads, layer.weighingHalf));
                    for (const mrhiResourceId kEach : halfInto) {
                        reads.push_back(wholeOf(kEach, mrhi_accessSampled));
                    }
                }
                for (const mrhiResourceId kEach : weighedInto) {
                    reads.push_back(wholeOf(kEach, mrhi_accessSampled));
                }
            }
            if (layer.weighed == 0 && layer.plain == 0 && (at > 0 || !ribboned)) {
                continue;
            }
            mrhiPassDef drawDef = mrhiDefaultPassDef();
            drawDef.colorTargets[0].resource = resourceOf(with.picture);
            drawDef.colorTargets[0].load = mrhi_loadKeep;
            drawDef.colorTargets[0].store = mrhi_storeKeep;
            drawDef.colorTargetCount = 1;
            drawDef.accesses = reads.data();
            drawDef.accessCount = static_cast<std::uint32_t>(reads.size());
            // Kept even where nothing in the frame reads the picture after: it
            // may be shown or read back outside the frame's passes.
            drawDef.neverCull = true;
            if (with.timed != nullptr) {
                render::timePass(*with.timed, drawDef, "particles");
            }
            RAWFRAME_TRY(addPass(drawDef, layer.drawing));
        }
        return {};
    }

    /// A picture the lit particles' light reads, one cell unless there is
    /// `any` for it to show, and the pass that draws it, which may read `reads`;
    /// and beside it one of a single channel, where one is asked for.
    result::Status declareInto(bool any,
                               std::array<std::uint32_t, 2> sides,
                               float clear,
                               std::string_view label,
                               const std::vector<mrhiAccess>& reads,
                               mrhiResourceId& picture,
                               std::optional<mrhiPassId>& drawn,
                               mrhiResourceId* beside = nullptr) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = mrhi_formatRgba16Float;
        def.width = any ? sides[0] : 1;
        def.height = any ? sides[1] : 1;
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &def, &picture); kDeclared != mrhi_success) {
            return failed("a picture of the particles' light could not be declared", kDeclared);
        }
        mrhiPassDef pass = mrhiDefaultPassDef();
        pass.colorTargets[0].resource = picture;
        pass.colorTargets[0].load = mrhi_loadClear;
        pass.colorTargets[0].store = mrhi_storeKeep;
        pass.colorTargets[0].clear = {clear, clear, clear, clear};
        pass.colorTargetCount = 1;
        if (beside != nullptr) {
            def.format = mrhi_formatR16Float;
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &def, beside); kDeclared != mrhi_success) {
                return failed("a picture of the particles' light could not be declared", kDeclared);
            }
            pass.colorTargets[1] = pass.colorTargets[0];
            pass.colorTargets[1].resource = *beside;
            pass.colorTargetCount = 2;
        }
        if (any) {
            pass.accesses = reads.data();
            pass.accessCount = static_cast<std::uint32_t>(reads.size());
            if (with.timed != nullptr) {
                render::timePass(*with.timed, pass, label);
            }
        }
        return addPass(pass, drawn);
    }

    /// How thick the lit particles are together along the eye's way, and how
    /// deep toward the sun; read by what draws them.
    result::Status declareLight(std::vector<mrhiAccess>& reads) {
        // Farther below its body's middle than any particle reaches.
        constexpr float kNowhere = -60000;
        mrhiResourceId& ends = sunBodies[0];
        mrhiResourceId& quarters = sunBodies[1];
        const bool kHazy = std::ranges::any_of(drawing, &Drawn::hazy);
        const bool kSunned = sunShows();
        const auto kSides = [](const std::array<std::uint32_t, 2>& cells) {
            return std::array<std::uint32_t, 2>{kThickBodies * cells[0], kThickBodies * cells[1]};
        };
        RAWFRAME_TRY(declareInto(kHazy, kSides(kEndsCells), kNowhere, "particle-ends", reads, wayEnds, endsPass));
        reads.push_back(wholeOf(wayEnds, mrhi_accessSampled));
        RAWFRAME_TRY(
            declareInto(kHazy, kSides(kThickCells), 0, "particle-thickness", reads, thickness, thicknessPass, &whole));
        RAWFRAME_TRY(
            declareInto(kSunned, {kSunSide, kSunSide}, kNowhere, "particle-sun-ends", reads, ends, sunPasses[0]));
        reads.push_back(wholeOf(ends, mrhi_accessSampled));
        RAWFRAME_TRY(
            declareInto(kSunned, {kSunSide, kSunSide}, 0, "particle-sun-quarters", reads, quarters, sunPasses[1]));
        reads.push_back(wholeOf(quarters, mrhi_accessSampled));
        reads.push_back(wholeOf(thickness, mrhi_accessSampled));
        reads.push_back(wholeOf(whole, mrhi_accessSampled));
        return {};
    }

    /// Has `pass` draw in a part of its picture alone: left, top, width, height.
    result::Status within(mrhiPassId pass, const std::array<std::uint32_t, 4>& part, bool half = false) const {
        // Halves of a pixel too, so that every pixel of the half picture is over four
        // of the whole one wherever the part begins. One whose middle would lie on the
        // part's edge is none of it: which cards draw it is up to them.
        const float kBy = half ? 0.5F : 1.0F;
        const std::uint32_t kOver = half ? 2 : 1;
        const mrhiViewport kViewport{.x = static_cast<float>(part[0]) * kBy,
                                     .y = static_cast<float>(part[1]) * kBy,
                                     .width = static_cast<float>(part[2]) * kBy,
                                     .height = static_cast<float>(part[3]) * kBy,
                                     .minDepth = 0,
                                     .maxDepth = 1};
        const mrhiScissorRect kScissor{.x = part[0] / kOver,
                                       .y = part[1] / kOver,
                                       .width = std::max(((part[0] + part[2]) / kOver) - (part[0] / kOver), 1U),
                                       .height = std::max(((part[1] + part[3]) / kOver) - (part[1] / kOver), 1U)};
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_SetViewport(native, pass, &kViewport)) != mrhi_success ||
            (outcome = mrhiPass_SetScissor(native, pass, &kScissor)) != mrhi_success) {
            return failed("the particles' region could not be set", outcome);
        }
        return {};
    }

    /// Draws `parts` into one of those pictures, those that have any `wanted`;
    /// `textured` is the material whose textures stand for theirs, for what is
    /// out of the view and may have none here; `ends` is the picture it may
    /// read, where it has one.
    result::Status drawInto(mrhiPassId pass,
                            std::span<const Together> parts,
                            std::optional<std::uint32_t> textured,
                            bool Together::* wanted,
                            std::optional<mrhiResourceId> ends) {
        std::array<mrhiBinding, 23> table = tableOf();
        // A ribbon's alone; any uniform block stands there.
        table[1] = bufferAt(1, viewResource, sizeof(ViewBlock));
        table[2] = bufferAt(2, recordsResource, recordBytes());
        table[18] = bufferAt(18, blocksResource, blocks.size());
        const bool kEnds = endsPass.has_value() && pass.index1 == endsPass->index1;
        for (const Together& kThese : parts) {
            if (!(kThese.*wanted)) {
                continue;
            }
            if (wanted == &Together::hazy) {
                // Its body's own square.
                const std::array<std::uint32_t, 2>& kCells = kEnds ? kEndsCells : kThickCells;
                RAWFRAME_TRY(within(pass,
                                    {(kThese.channel % kThickBodies) * kCells[0],
                                     (kThese.channel / kThickBodies) * kCells[1],
                                     kCells[0],
                                     kCells[1]}));
            }
            bindMaterial(table, materials[textured.value_or(kThese.material)], kThese.material);
            // It cannot read what it writes: any texture stands there.
            table[15].resource = table[6].resource;
            table[20].resource = table[6].resource;
            if (kEnds) {
                table[19].resource = table[6].resource;
            }
            table[16].resource = ends.value_or(table[6].resource);
            table[17].resource = table[6].resource;
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetBindings(native, pass, 0, table.data(), table.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native, pass, kThese.corners, kThese.count, 0, kThese.first)) !=
                    mrhi_success) {
                return failed("the particles' light could not be drawn", outcome);
            }
        }
        return {};
    }

    /// Draws one of those pictures: the lit particles', or those of the bodies
    /// that the sun shines on, in view or not.
    result::Status recordInto(mrhiPassId pass,
                              mrhiGraphicsPipelineId pipeline,
                              bool Together::* wanted,
                              std::optional<mrhiResourceId> ends) {
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, pass); kOutcome != mrhi_success) {
            return failed("the particles' light could not begin", kOutcome);
        }
        if (std::ranges::any_of(together, wanted) || (wanted == &Together::sunned && !shading.empty())) {
            if (const mrhiResult kOutcome = goOn(pass, pipeline, true); kOutcome != mrhi_success) {
                return failed("the particles' light has no pipeline", kOutcome);
            }
            RAWFRAME_TRY(drawInto(pass, together, std::nullopt, wanted, ends));
            if (wanted == &Together::sunned) {
                RAWFRAME_TRY(drawInto(pass, shading, together.front().material, wanted, ends));
            }
        }
        if (const mrhiResult kOutcome = mrhiPass_End(native, pass); kOutcome != mrhi_success) {
            return failed("the particles' light could not end", kOutcome);
        }
        return {};
    }

    result::Status recordUpload() {
        constexpr std::array<float, 4> kExposure = {0, 1, 0, 0};
        const mrhiPassId kPass = *uploadPass;
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' upload could not begin", kOutcome);
        }
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_WriteBuffer(native, kPass, viewResource, 0, &view, sizeof(view))) != mrhi_success ||
            (outcome = mrhiPass_WriteBuffer(
                 native, kPass, materialsResource, 0, materialBlocks.data(), materialBlocks.size())) != mrhi_success ||
            (!with.exposure.has_value() &&
             (outcome = mrhiPass_WriteBuffer(native, kPass, exposure, 0, kExposure.data(), sizeof(kExposure))) !=
                 mrhi_success) ||
            (emitting &&
             ((outcome = mrhiPass_WriteBuffer(native, kPass, blocksResource, 0, blocks.data(), blocks.size())) !=
                  mrhi_success ||
              (outcome = mrhiPass_WriteBuffer(native, kPass, recordsResource, 0, records.data(), recordBytes())) !=
                  mrhi_success)) ||
            (ribboned &&
             ((outcome = mrhiPass_WriteBuffer(
                   native, kPass, pointsResource, 0, points.data(), points.size() * kPointBytes)) != mrhi_success ||
              (outcome = mrhiPass_WriteBuffer(
                   native, kPass, ribbonsResource, 0, ribbonBlocks.data(), ribbonBlocks.size())) != mrhi_success))) {
            return failed("the particles could not be written", outcome);
        }
        if (const mrhiResult kOutcome = mrhiPass_End(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' upload could not end", kOutcome);
        }
        return {};
    }

    /// Goes on with `pipeline` in `pass`; where it is the `first` there, with the
    /// lamps' table too, which stays for them all.
    [[nodiscard]] mrhiResult goOn(mrhiPassId pass, mrhiGraphicsPipelineId pipeline, bool first) const noexcept {
        if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(native, pass, pipeline);
            kOutcome != mrhi_success || !first) {
            return kOutcome;
        }
        const std::array<mrhiBinding, 5> kLamps = {
            depthAt(0, lampMap), lampBuffers[0], lampBuffers[1], lampBuffers[2], lampBuffers[3]};
        return mrhiPass_SetBindings(native, pass, 1, kLamps.data(), kLamps.size());
    }

    /// What every draw binds, its emitter or ribbon and its material aside.
    [[nodiscard]] std::array<mrhiBinding, 23> tableOf() const noexcept {
        std::array<mrhiBinding, 23> table = {bufferAt(0, viewResource, sizeof(ViewBlock)),
                                             bufferAt(1, {}, sizeof(EmitterBlock)),
                                             bufferAt(2, {}, 0),
                                             bufferAt(3, exposure, 16),
                                             bufferAt(4, materialsResource, sizeof(MaterialBlock)),
                                             depthAt(5, depth),
                                             textureAt(6),
                                             samplerAt(7),
                                             textureAt(8),
                                             samplerAt(9),
                                             depthAt(10, sunMap),
                                             textureAt(11),
                                             samplerAt(12),
                                             textureAt(13),
                                             samplerAt(14),
                                             textureAt(15),
                                             textureAt(16),
                                             textureAt(17),
                                             bufferAt(18, exposure, 16),
                                             textureAt(19),
                                             textureAt(20),
                                             textureAt(21),
                                             textureAt(22)};
        table[21].resource = landMap;
        table[22].resource = landHeights;
        table[19].resource = wayEnds;
        table[20].resource = whole;
        table[13].resource = billows;
        table[13].viewKind = mrhi_texture3d;
        table[14].sampler = programs->billowsSampler;
        return table;
    }

    /// A draw's material bound: its block, and its textures.
    static void bindMaterial(std::array<mrhiBinding, 23>& table, const Material& material, std::uint32_t place) {
        table[4].offset = place * kBlockStride;
        table[6].resource = resourceOf(material.color.texture);
        table[7].sampler = samplerOf(material.color.sampler);
        table[8].resource = resourceOf(material.emission.texture);
        table[9].sampler = samplerOf(material.emission.sampler);
        table[11].resource = resourceOf(material.normal.texture);
        table[12].sampler = samplerOf(material.normal.sampler);
    }

    /// A lit body put together, or what is plain of a layer drawn over the host's
    /// picture, `these` of `together`, with `pipeline` for all of them or each its
    /// own blend's; of a lit body those that are in the whole picture, or in the
    /// `half` one.
    result::Status drawTogether(mrhiPassId pass,
                                std::array<mrhiBinding, 23>& table,
                                std::span<const Together> these,
                                std::optional<mrhiGraphicsPipelineId> pipeline,
                                bool half = false) {
        // A ribbon's alone; any uniform block stands there.
        table[1] = bufferAt(1, viewResource, sizeof(ViewBlock));
        table[2] = bufferAt(2, recordsResource, recordBytes());
        table[18] = bufferAt(18, blocksResource, blocks.size());
        std::optional<Blend> blending;
        // Those that are drawn together, an instance each.
        for (const Together& kThese : these) {
            const std::uint32_t kCount = half ? kThese.inHalf : kThese.inWhole;
            if (kCount == 0) {
                continue;
            }
            const std::uint32_t kFrom = kThese.first + (half ? kThese.count - kCount : 0);
            const Material& kMaterial = materials[kThese.material];
            if (blending != kMaterial.blend) {
                const bool kFirst = !blending.has_value();
                blending = kMaterial.blend;
                if (const mrhiResult kOutcome = goOn(
                        pass, pipeline.value_or(programs->particles.at(static_cast<std::size_t>(*blending))), kFirst);
                    kOutcome != mrhi_success) {
                    return failed("the particles could not begin", kOutcome);
                }
            }
            bindMaterial(table, kMaterial, kThese.material);
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetBindings(native, pass, 0, table.data(), table.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native, pass, kThese.corners, kCount, 0, kFrom)) != mrhi_success) {
                return failed("the particles could not be drawn", outcome);
            }
        }
        return {};
    }

    /// Each ribbon, two triangles between each point and the next.
    result::Status drawRibbons(mrhiPassId pass, std::array<mrhiBinding, 23>& table) {
        table[1].resource = ribbonsResource;
        table[2] = bufferAt(2, pointsResource, points.size() * kPointBytes);
        std::optional<Blend> blending;
        for (std::size_t at = 0; at < ribbonCounts.size(); ++at) {
            const Material& kMaterial = materials[ribbonMaterials[at]];
            if (blending != kMaterial.blend) {
                const bool kFirst = !blending.has_value();
                blending = kMaterial.blend;
                if (const mrhiResult kOutcome =
                        goOn(pass, programs->ribbons.at(static_cast<std::size_t>(*blending)), kFirst);
                    kOutcome != mrhi_success) {
                    return failed("the ribbons could not begin", kOutcome);
                }
            }
            table[1].offset = at * kBlockStride;
            bindMaterial(table, kMaterial, ribbonMaterials[at]);
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetBindings(native, pass, 0, table.data(), table.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native, pass, (ribbonCounts[at] - 1) * 6, 1, 0, 0)) != mrhi_success) {
                return failed("a ribbon could not be drawn", outcome);
            }
        }
        return {};
    }

    /// The body put together, laid over the host's picture where it is seen.
    result::Status putDown(mrhiPassId pass, std::array<mrhiBinding, 23> table, const Layer& layer) {
        const std::array<std::uint32_t, 4>& kSeen = layer.seen;
        const mrhiScissorRect kScissor{.x = kSeen[0], .y = kSeen[1], .width = kSeen[2], .height = kSeen[3]};
        table[1] = bufferAt(1, viewResource, sizeof(ViewBlock));
        table[2] = bufferAt(2, recordsResource, recordBytes());
        table[18] = bufferAt(18, blocksResource, blocks.size());
        bindMaterial(table, materials.front(), 0);
        table[16].resource = weighedInto[0];
        table[17].resource = weighedInto[1];
        if (layer.halves) {
            table[20].resource = halfInto[0];
            table[11].resource = halfInto[1];
        }
        if (mrhiResult outcome = mrhi_success;
            (outcome = goOn(pass, layer.halves ? programs->puttingHalf : programs->putting, true)) != mrhi_success ||
            (outcome = mrhiPass_SetScissor(native, pass, &kScissor)) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native, pass, 0, table.data(), table.size())) != mrhi_success ||
            (outcome = mrhiPass_Draw(native, pass, 3, 1, 0, layer.channel)) != mrhi_success) {
            return failed("a lit body could not be laid down", outcome);
        }
        return {};
    }

    result::Status recordLayer(const Layer& layer, bool first) {
        std::array<mrhiBinding, 23> table = tableOf();
        table[15].resource = thickness;
        table[16].resource = sunBodies[0];
        table[17].resource = sunBodies[1];
        for (const bool kHalf : {false, true}) {
            const std::optional<mrhiPassId>& weighing = kHalf ? layer.weighingHalf : layer.weighing;
            if (!weighing.has_value()) {
                continue;
            }
            if (const mrhiResult kOutcome = mrhiPass_Begin(native, *weighing); kOutcome != mrhi_success) {
                return failed("a lit body could not begin", kOutcome);
            }
            RAWFRAME_TRY(within(*weighing, regionOf(), kHalf));
            RAWFRAME_TRY(drawTogether(*weighing,
                                      table,
                                      std::span{together}.subspan(layer.firstWeighed, layer.weighed),
                                      kHalf ? programs->weighingHalf : programs->weighing,
                                      kHalf));
            if (const mrhiResult kOutcome = mrhiPass_End(native, *weighing); kOutcome != mrhi_success) {
                return failed("a lit body could not end", kOutcome);
            }
        }
        if (!layer.drawing.has_value()) {
            return {};
        }
        const mrhiPassId kPass = *layer.drawing;
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' drawing could not begin", kOutcome);
        }
        if (with.region.has_value()) {
            RAWFRAME_TRY(within(kPass, *with.region));
        }
        if (first && ribboned) {
            RAWFRAME_TRY(drawRibbons(kPass, table));
        }
        if (layer.weighed > 0 && layer.seen[2] > 0 && layer.seen[3] > 0) {
            RAWFRAME_TRY(putDown(kPass, table, layer));
            RAWFRAME_TRY(within(kPass, regionOf()));
        }
        RAWFRAME_TRY(
            drawTogether(kPass, table, std::span{together}.subspan(layer.firstPlain, layer.plain), std::nullopt));
        if (const mrhiResult kOutcome = mrhiPass_End(native, kPass); kOutcome != mrhi_success) {
            return failed("the particles' drawing could not end", kOutcome);
        }
        return {};
    }

    result::Status record() {
        if (layers.empty()) {
            return {};
        }
        if (billowsPass.has_value()) {
            RAWFRAME_TRY(recordBillows());
        }
        RAWFRAME_TRY(recordUpload());
        if (mrhiResult outcome = mrhi_success;
            depthPass.has_value() && ((outcome = mrhiPass_Begin(native, *depthPass)) != mrhi_success ||
                                      (outcome = mrhiPass_End(native, *depthPass)) != mrhi_success)) {
            return failed("the particles' depth could not be cleared", outcome);
        }
        RAWFRAME_TRY(recordInto(*endsPass, programs->ends, &Together::hazy, std::nullopt));
        RAWFRAME_TRY(recordInto(*thicknessPass, programs->thickness, &Together::hazy, std::nullopt));
        RAWFRAME_TRY(recordInto(*sunPasses[0], programs->sun[0], &Together::sunned, std::nullopt));
        RAWFRAME_TRY(recordInto(*sunPasses[1], programs->sun[1], &Together::sunned, sunBodies[0]));
        for (const Layer& kLayer : layers) {
            RAWFRAME_TRY(recordLayer(kLayer, &kLayer == &layers.front()));
        }
        return {};
    }
};

Particles::Particles(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Particles::~Particles() = default;

result::Result<std::unique_ptr<Particles>> Particles::create(render::Device& device, Target target) {
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    state->programs = std::make_shared<Programs>();
    state->programs->device = &device;
    state->programs->native = device.native();
    state->programs->target = target;
    return std::unique_ptr<Particles>{new Particles{std::move(state)}};
}

result::Result<std::unique_ptr<Particles>> Particles::create(render::Device& device, const Particles& sharing) {
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    state->programs = sharing.state_->programs;
    return std::unique_ptr<Particles>{new Particles{std::move(state)}};
}

result::Status Particles::declare(const particles::Frame& frame,
                                  std::span<const Material> materials,
                                  const ViewBlock& view,
                                  const Drawing& with) {
    return state_->declare(frame, materials, view, with);
}

result::Status Particles::record() {
    return state_->record();
}

void Particles::ended(bool submitted) noexcept {
    // Written on the device only then: a dropped frame leaves the noise to the next.
    if (state_->billowsPass.has_value() && submitted) {
        state_->programs->billowsFilled = true;
    }
    state_->billowsPass.reset();
}

bool Particles::enabled() const noexcept {
    return !state_->layers.empty();
}

bool Particles::waits() const noexcept {
    return state_->waits;
}

std::size_t Particles::emittersDrawn() const noexcept {
    return state_->emitting ? state_->drawing.size() : 0;
}

std::uint64_t Particles::particlesDrawn() const noexcept {
    if (!state_->emitting) {
        return 0;
    }
    std::uint64_t drawn = 0;
    for (const Drawn& kDrawn : state_->drawing) {
        drawn += kDrawn.count;
    }
    return drawn;
}

std::uint64_t Particles::particlesLeftOut() const noexcept {
    return state_->leftOut;
}

std::size_t Particles::ribbonsDrawn() const noexcept {
    return state_->ribboned ? state_->ribbonCounts.size() : 0;
}

std::uint64_t besideBytesOf(const particles::Frame& frame, std::size_t materials) noexcept {
    if (frame.emitters.empty() && frame.ribbons.empty()) {
        return 0;
    }
    return render::bufferUploadBytes(sizeof(ViewBlock)) + render::bufferUploadBytes(4 * sizeof(float)) +
           render::bufferUploadBytes(std::uint64_t{std::max<std::size_t>(materials, 1)} * kBlockStride);
}

} // namespace rawframe::particles_gpu
