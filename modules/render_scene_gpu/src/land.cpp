#include "land.h"

#include "particles.h"
#include "tables.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <maul-rhi/encoder.h>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// How far the sun turns before the map is made again, in radians: a
/// thirtieth of its width, so an edge moves by as little of its softness.
constexpr float kTurn = 0.0003F;

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

float apart(const std::array<float, 3>& one, const std::array<float, 3>& other) noexcept {
    return std::hypot(one[0] - other[0], one[1] - other[1], one[2] - other[2]);
}

} // namespace

LandMap landMapOf(const std::vector<render_scene::SceneGround>& grounds) {
    LandMap made;
    std::vector<const render_scene::SceneGround*> sound;
    std::vector<const render_scene::SceneGround*> kept;
    for (const render_scene::SceneGround& each : grounds) {
        const bool kSound = each.height != 0 && each.columns > 1 && each.rows > 1 && std::isfinite(each.cell) &&
                            each.cell > 0 && std::ranges::all_of(each.position, [](double axis) {
                                return std::isfinite(axis);
                            });
        if (!kSound || (each.casts && kept.size() == LandShadow::kMostGrounds)) {
            made.leftOut += kSound ? 1 : 0;
            continue;
        }
        sound.push_back(&each);
        if (each.casts) {
            kept.push_back(&each);
        }
    }
    if (kept.empty()) {
        return made;
    }
    // One that casts nothing is shaded all the same, so the map reaches over it.
    made.corner = sound.front()->position;
    std::array<double, 2> far{made.corner[0], made.corner[2]};
    double finest = sound.front()->cell;
    for (const render_scene::SceneGround* each : sound) {
        const double kCell = each->cell;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            made.corner[axis] = std::min(made.corner[axis], each->position[axis]);
        }
        far[0] = std::max(far[0], each->position[0] + (kCell * (each->columns - 1)));
        far[1] = std::max(far[1], each->position[2] + (kCell * (each->rows - 1)));
        finest = std::min(finest, kCell);
    }
    const double kWide = far[0] - made.corner[0];
    const double kLong = far[1] - made.corner[2];
    const double kCell = std::max(finest, std::max(kWide, kLong) / (LandShadow::kMostSide - 1));
    // A rounding past a whole count of cells is not another one.
    const auto kTexels = [&](double meters) {
        return std::clamp(
            static_cast<std::uint32_t>(std::ceil((meters / kCell) - 1e-3)) + 1, 2U, LandShadow::kMostSide);
    };
    made.cell = static_cast<float>(kCell);
    made.columns = kTexels(kWide);
    made.rows = kTexels(kLong);
    // Where two lie over one another the one laid last holds: the finer, which
    // knows the ground better than one that stands in for far hills.
    std::ranges::stable_sort(kept, std::ranges::greater{}, &render_scene::SceneGround::cell);
    for (const render_scene::SceneGround* each : kept) {
        made.grounds.push_back({.place = {static_cast<float>(each->position[0] - made.corner[0]),
                                          static_cast<float>(each->position[2] - made.corner[2]),
                                          static_cast<float>(each->position[1] - made.corner[1]),
                                          0},
                                .samples = {each->cell,
                                            static_cast<float>(each->columns),
                                            static_cast<float>(each->rows),
                                            each->holes != 0 ? 1.0F : 0.0F}});
        made.heights.push_back(each->height);
        made.holes.push_back(each->holes);
    }
    return made;
}

LandShadow::LandShadow(mrhiDevice* native) noexcept : native_(native) {
}

LandShadow::~LandShadow() {
    destroy(shown_);
    destroy(coming_);
}

void LandShadow::destroy(Held& held) noexcept {
    // Maul RHI retires what a frame still uses once the frame is done.
    for (const mrhiTextureId& kEach : {held.heights, held.reaches[0], held.reaches[1]}) {
        if (native_ != nullptr && kEach.index1 != 0) {
            static_cast<void>(mrhiDestroyTexture(native_, kEach));
        }
    }
    held = {};
}

bool LandShadow::wanted(const render_scene::SceneFrame& frame) noexcept {
    const std::array<float, 3>& kSun = frame.lights.toSun;
    return !frame.grounds.empty() && frame.shadows.count > 0 && std::hypot(kSun[0], kSun[2]) > 0.02F;
}

float LandShadow::discOf(const render_scene::SceneFrame& frame) noexcept {
    // Its middle on the horizon, half of it is seen.
    return std::clamp(0.5F + (frame.lights.toSun[1] / std::max(frame.lights.sunWidth, 1e-3F)), 0.0F, 1.0F);
}

std::vector<std::uint64_t> LandShadow::needs(const render_scene::SceneFrame& frame) {
    if (!wanted(frame)) {
        return {};
    }
    LandMap asked = landMapOf(frame.grounds);
    if (asked == shown_.map) {
        return {};
    }
    std::ranges::copy_if(asked.holes, std::back_inserter(asked.heights), [](std::uint64_t id) {
        return id != 0;
    });
    return std::move(asked.heights);
}

result::Status LandShadow::make(LandMap map) {
    destroy(coming_);
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.width = map.columns;
    def.height = map.rows;
    def.usage = mrhi_textureSampled | mrhi_textureRenderTarget;
    for (const auto& [kFormat, kInto] : {std::pair{kLandHeightFormat, &coming_.heights},
                                         std::pair{kLandFormat, &coming_.reaches[0]},
                                         std::pair{kLandFormat, &coming_.reaches[1]}}) {
        def.format = kFormat;
        if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, kInto); kMade != mrhi_success) {
            destroy(coming_);
            return failed("the land's shadow could not be made", kMade);
        }
    }
    coming_.map = std::move(map);
    return {};
}

result::Status LandShadow::declare(const render_scene::SceneFrame& frame,
                                   bool made,
                                   const render::DeviceTextures& textures,
                                   std::vector<mrhiAccess>& writes) {
    enabled_ = false;
    lays_ = false;
    makes_ = false;
    steps_.clear();
    sources_.clear();
    if (!made || !wanted(frame)) {
        return {};
    }
    LandMap asked = landMapOf(frame.grounds);
    if (asked.grounds.empty()) {
        return {};
    }
    if (asked != shown_.map) {
        bool whole = true;
        for (std::uint32_t at = 0; at < asked.heights.size() && whole; ++at) {
            Source source{.ground = at,
                          .heights = resourceOf(textures.resource(asked.heights[at])),
                          .holes = resourceOf(asked.holes[at] != 0 ? textures.resource(asked.holes[at]) : 0)};
            const bool kHeld = source.heights.index1 != 0 && (asked.holes[at] == 0 || source.holes.index1 != 0);
            if (kHeld) {
                sources_.push_back(source);
            } else {
                whole = textures.refusedNow(asked.heights[at]) || textures.refusedNow(asked.holes[at]);
            }
        }
        if (whole) {
            RAWFRAME_TRY(make(std::move(asked)));
            lays_ = true;
        } else {
            sources_.clear();
            if (shown_.map.grounds.empty()) {
                return {};
            }
        }
    }
    const Held& kHeld = held();
    // Under the horizon the land lies as it does under a sun on it, and what
    // is left of the disc says the rest.
    const std::array<float, 3> kSun = {
        frame.lights.toSun[0], std::max(frame.lights.toSun[1], 0.0F), frame.lights.toSun[2]};
    makes_ = lays_ || apart(kSun, kHeld.sun) > kTurn;
    nextSun_ = kSun;
    nextHolds_ = kHeld.holds;
    if (makes_) {
        const float kLevel = std::hypot(kSun[0], kSun[2]);
        block_ = {kSun[0] / kLevel, kSun[2] / kLevel, kSun[1] / kLevel, kHeld.map.cell};
        for (const auto& [kBytes, kResource] :
             {std::pair{sizeof(block_), &blockResource_},
              std::pair{kHeld.map.grounds.size() * sizeof(LandGround), &groundsResource_}}) {
            mrhiBufferDef def = mrhiDefaultBufferDef();
            def.size = kBytes;
            if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, kResource); kOutcome != mrhi_success) {
                return failed("the land's terrains could not be declared", kOutcome);
            }
            writes.push_back(wholeOf(*kResource, mrhi_accessCopyDestination));
        }
    }
    if (const mrhiResult kImported = mrhiImportTexture(native_, kHeld.heights, &heightsResource_);
        kImported != mrhi_success) {
        return failed("the land's heights could not join the frame", kImported);
    }
    for (std::size_t at = 0; at < kHeld.reaches.size(); ++at) {
        if (const mrhiResult kImported = mrhiImportTexture(native_, kHeld.reaches.at(at), &reachesResources_.at(at));
            kImported != mrhi_success) {
            return failed("the land's shadow could not join the frame", kImported);
        }
    }
    enabled_ = true;
    return {};
}

bool LandShadow::enabled() const noexcept {
    return enabled_;
}

mrhiResourceId LandShadow::map() const noexcept {
    return reachesResources_.at(nextHolds_);
}

mrhiResourceId LandShadow::heights() const noexcept {
    return heightsResource_;
}

std::array<float, 4> LandShadow::placeOf(const std::array<double, 3>& eye) const noexcept {
    const LandMap& kMap = held().map;
    const double kCell = kMap.cell;
    return {static_cast<float>((eye[0] - kMap.corner[0]) / kCell),
            static_cast<float>((eye[2] - kMap.corner[2]) / kCell),
            static_cast<float>(1 / kCell),
            static_cast<float>(eye[1] - kMap.corner[1])};
}

float LandShadow::cell() const noexcept {
    return held().map.cell;
}

void LandShadow::shade(particles_gpu::LightBlock& light, const render_scene::SceneFrame& frame) const noexcept {
    if (enabled_) {
        light.land = placeOf(frame.eye);
        light.landSun = {frame.lights.sunWidth, cell(), discOf(frame), 1};
    }
}

std::optional<particles_gpu::LandMaps> LandShadow::forParticles() const noexcept {
    return enabled_ ? std::optional{particles_gpu::LandMaps{.reaches = keyOf(map()), .heights = keyOf(heights())}}
                    : std::nullopt;
}

result::Status LandShadow::addPasses() {
    if (!enabled_ || !makes_) {
        return {};
    }
    std::vector<mrhiAccess> reads = {wholeOf(blockResource_, mrhi_accessUniform),
                                     wholeOf(groundsResource_, mrhi_accessStorageRead)};
    const auto kInto =
        [this](mrhiResourceId target, const std::vector<mrhiAccess>& from, bool cleared, mrhiPassId& pass) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.colorTargets[0].resource = target;
            def.colorTargets[0].load = cleared ? mrhi_loadClear : mrhi_loadDiscard;
            def.colorTargets[0].clear = {.red = -1e9, .green = 0, .blue = 0, .alpha = 0};
            def.colorTargets[0].store = mrhi_storeKeep;
            def.colorTargetCount = 1;
            def.accesses = from.data();
            def.accessCount = static_cast<std::uint32_t>(from.size());
            if (timer_ != nullptr) {
                timer_->time(def, "land shadow map");
            }
            return mrhiAddPass(native_, &def, &pass);
        };
    if (lays_) {
        std::vector<mrhiAccess> sources = reads;
        // Two terrains may be of one file.
        std::vector<std::uint32_t> named;
        for (const Source& source : sources_) {
            for (const mrhiResourceId kEach : {source.heights, source.holes}) {
                if (kEach.index1 != 0 && !std::ranges::contains(named, kEach.index1)) {
                    named.push_back(kEach.index1);
                    sources.push_back(wholeOf(kEach, mrhi_accessSampled));
                }
            }
        }
        if (const mrhiResult kAdded = kInto(heightsResource_, sources, true, laying_); kAdded != mrhi_success) {
            return failed("the land's heights could not be laid", kAdded);
        }
    }
    // As many doublings as the longest way over the map takes, the last
    // into the texture that does not hold the map now shown.
    const auto kLongest = static_cast<std::uint32_t>(std::ceil(std::hypot(held().map.columns, held().map.rows)));
    const std::uint32_t kDoublings = std::bit_width(kLongest);
    std::size_t into = held().holds;
    for (std::uint32_t at = 0; at <= kDoublings; ++at) {
        Step step{.from = at == 0 ? heightsResource_ : reachesResources_.at(into),
                  .instance = at == 0 ? 0 : at - 1,
                  .begins = at == 0};
        into = 1 - into;
        std::vector<mrhiAccess> from = reads;
        from.push_back(wholeOf(step.from, mrhi_accessSampled));
        if (const mrhiResult kAdded = kInto(reachesResources_.at(into), from, false, step.pass);
            kAdded != mrhi_success) {
            return failed("the land's shadow could not be drawn", kAdded);
        }
        steps_.push_back(step);
    }
    nextHolds_ = into;
    return {};
}

result::Status LandShadow::write(mrhiPassId upload) {
    if (!enabled_ || !makes_) {
        return {};
    }
    const std::vector<LandGround>& kGrounds = held().map.grounds;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, block_.data(), sizeof(block_))) !=
            mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(
             native_, upload, groundsResource_, 0, kGrounds.data(), kGrounds.size() * sizeof(LandGround))) !=
            mrhi_success) {
        return failed("the land's terrains could not be written", outcome);
    }
    return {};
}

result::Status LandShadow::record(const Pipelines& pipelines) {
    if (!enabled_ || !makes_) {
        return {};
    }
    std::array<mrhiBinding, 4> table = {bufferAt(0, blockResource_, sizeof(block_)),
                                        bufferAt(1, groundsResource_, held().map.grounds.size() * sizeof(LandGround)),
                                        mrhiBinding{},
                                        mrhiBinding{}};
    if (lays_) {
        mrhiResult outcome = mrhi_success;
        if ((outcome = mrhiPass_Begin(native_, laying_)) != mrhi_success ||
            (outcome = mrhiPass_SetGraphicsPipeline(native_, laying_, pipelines.landSeed.pipeline)) != mrhi_success) {
            return failed("the land's heights could not be laid", outcome);
        }
        for (const Source& source : sources_) {
            table[2] = textureAt(2, source.heights);
            table[3] = textureAt(3, source.holes.index1 != 0 ? source.holes : source.heights);
            if ((outcome = mrhiPass_SetBindings(native_, laying_, 0, table.data(), table.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native_, laying_, 3, 1, 0, source.ground)) != mrhi_success) {
                return failed("a terrain's heights could not be laid", outcome);
            }
        }
        if ((outcome = mrhiPass_End(native_, laying_)) != mrhi_success) {
            return failed("the land's heights could not be laid", outcome);
        }
    }
    for (const Step& step : steps_) {
        table[2] = textureAt(2, step.from);
        table[3] = textureAt(3, step.from);
        const Asked& kPipeline = step.begins ? pipelines.landBegin : pipelines.landReach;
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native_, step.pass)) != mrhi_success ||
            (outcome = mrhiPass_SetGraphicsPipeline(native_, step.pass, kPipeline.pipeline)) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native_, step.pass, 0, table.data(), table.size())) != mrhi_success ||
            (outcome = mrhiPass_Draw(native_, step.pass, 3, 1, 0, step.instance)) != mrhi_success ||
            (outcome = mrhiPass_End(native_, step.pass)) != mrhi_success) {
            return failed("the land's shadow could not be drawn", outcome);
        }
    }
    return {};
}

void LandShadow::ended(bool submitted) noexcept {
    if (enabled_ && makes_ && submitted) {
        if (lays_) {
            destroy(shown_);
            shown_ = std::exchange(coming_, {});
        }
        shown_.sun = nextSun_;
        shown_.holds = nextHolds_;
        ++times_;
    } else if (lays_) {
        destroy(coming_);
    }
    enabled_ = false;
    lays_ = false;
    makes_ = false;
    steps_.clear();
    sources_.clear();
}

std::uint64_t LandShadow::times() const noexcept {
    return times_;
}

SunMapsBlock
sunMapsOf(const render_scene::SceneFrame& frame, const FrameBlock& block, const LandShadow& land) noexcept {
    SunMapsBlock maps{
        .cascades = block.cascades, .cascadeFar = block.cascadeFar, .shadow = block.shadow, .forward = block.forward};
    if (land.enabled()) {
        maps.eye = land.placeOf(frame.eye);
        maps.land = {frame.lights.sunWidth, land.cell(), 0, 0};
    }
    return maps;
}

} // namespace rawframe::render_scene_gpu
