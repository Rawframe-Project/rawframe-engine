#include "land.h"

#include "tables.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <maul-rhi/encoder.h>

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
    std::vector<const render_scene::SceneGround*> kept;
    for (const render_scene::SceneGround& each : grounds) {
        const bool kSound = each.height != 0 && each.columns > 1 && each.rows > 1 && std::isfinite(each.cell) &&
                            each.cell > 0 && std::ranges::all_of(each.position, [](double axis) {
                                return std::isfinite(axis);
                            });
        if (!kSound || kept.size() == LandShadow::kMostGrounds) {
            made.leftOut += kSound ? 1 : 0;
            continue;
        }
        kept.push_back(&each);
    }
    if (kept.empty()) {
        return made;
    }
    made.corner = kept.front()->position;
    std::array<double, 2> far{made.corner[0], made.corner[2]};
    double finest = kept.front()->cell;
    for (const render_scene::SceneGround* each : kept) {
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
    for (const render_scene::SceneGround* each : kept) {
        made.grounds.push_back(
            {.place = {static_cast<float>(each->position[0] - made.corner[0]),
                       static_cast<float>(each->position[2] - made.corner[2]),
                       static_cast<float>(each->position[1] - made.corner[1]),
                       0},
             .samples = {each->cell, static_cast<float>(each->columns), static_cast<float>(each->rows), 0}});
        made.heights.push_back(each->height);
    }
    return made;
}

LandShadow::LandShadow(mrhiDevice* native) noexcept : native_(native) {
}

LandShadow::~LandShadow() {
    destroy();
}

void LandShadow::destroy() noexcept {
    // Maul RHI retires what a frame still uses once the frame is done.
    for (mrhiTextureId* each : {&heights_, &reaches_[0], &reaches_[1]}) {
        if (native_ != nullptr && each->index1 != 0) {
            static_cast<void>(mrhiDestroyTexture(native_, *each));
        }
        *each = {};
    }
}

bool LandShadow::wanted(const render_scene::SceneFrame& frame) noexcept {
    const std::array<float, 3>& kSun = frame.lights.toSun;
    return !frame.grounds.empty() && frame.shadows.count > 0 && kSun[1] > 0 && std::hypot(kSun[0], kSun[2]) > 0.02F;
}

std::vector<std::uint64_t> LandShadow::needs(const render_scene::SceneFrame& frame) {
    if (!wanted(frame)) {
        return {};
    }
    LandMap asked = landMapOf(frame.grounds);
    return laid_ && asked == map_ ? std::vector<std::uint64_t>{} : std::move(asked.heights);
}

result::Status LandShadow::make(const LandMap& map) {
    destroy();
    laid_ = false;
    sun_ = {0, 0, 0};
    map_ = map;
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.width = map.columns;
    def.height = map.rows;
    def.usage = mrhi_textureSampled | mrhi_textureRenderTarget;
    def.format = kLandHeightFormat;
    if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, &heights_); kMade != mrhi_success) {
        map_ = {};
        return failed("the land's heights could not be made", kMade);
    }
    def.format = kLandFormat;
    for (mrhiTextureId& each : reaches_) {
        if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, &each); kMade != mrhi_success) {
            destroy();
            map_ = {};
            return failed("the land's shadow could not be made", kMade);
        }
    }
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
    if (asked != map_) {
        RAWFRAME_TRY(make(asked));
    }
    lays_ = !laid_;
    if (lays_) {
        for (const std::uint64_t kHeight : map_.heights) {
            const std::uint64_t kHeld = textures.resource(kHeight);
            if (kHeld == 0) {
                lays_ = false;
                return {};
            }
            sources_.push_back(resourceOf(kHeld));
        }
    }
    const std::array<float, 3>& kSun = frame.lights.toSun;
    makes_ = lays_ || apart(kSun, sun_) > kTurn;
    nextSun_ = kSun;
    nextHolds_ = holds_;
    if (makes_) {
        const float kLevel = std::hypot(kSun[0], kSun[2]);
        block_ = {kSun[0] / kLevel, kSun[2] / kLevel, kSun[1] / kLevel, map_.cell};
        for (const auto& [kBytes, kResource] :
             {std::pair{sizeof(block_), &blockResource_},
              std::pair{map_.grounds.size() * sizeof(LandGround), &groundsResource_}}) {
            mrhiBufferDef def = mrhiDefaultBufferDef();
            def.size = kBytes;
            if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, kResource); kOutcome != mrhi_success) {
                return failed("the land's terrains could not be declared", kOutcome);
            }
            writes.push_back(wholeOf(*kResource, mrhi_accessCopyDestination));
        }
        if (const mrhiResult kImported = mrhiImportTexture(native_, heights_, &heightsResource_);
            kImported != mrhi_success) {
            return failed("the land's heights could not join the frame", kImported);
        }
    }
    for (std::size_t at = 0; at < reaches_.size(); ++at) {
        if (const mrhiResult kImported = mrhiImportTexture(native_, reaches_.at(at), &reachesResources_.at(at));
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

std::array<float, 4> LandShadow::placeOf(const std::array<double, 3>& eye) const noexcept {
    const double kCell = map_.cell;
    return {static_cast<float>((eye[0] - map_.corner[0]) / kCell),
            static_cast<float>((eye[2] - map_.corner[2]) / kCell),
            static_cast<float>(1 / kCell),
            static_cast<float>(eye[1] - map_.corner[1])};
}

float LandShadow::cell() const noexcept {
    return map_.cell;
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
        for (std::size_t at = 0; at < sources_.size(); ++at) {
            // Two terrains may be of one file.
            if (std::ranges::find(map_.heights.begin(),
                                  map_.heights.begin() + static_cast<std::ptrdiff_t>(at),
                                  map_.heights[at]) == map_.heights.begin() + static_cast<std::ptrdiff_t>(at)) {
                sources.push_back(wholeOf(sources_[at], mrhi_accessSampled));
            }
        }
        if (const mrhiResult kAdded = kInto(heightsResource_, sources, true, laying_); kAdded != mrhi_success) {
            return failed("the land's heights could not be laid", kAdded);
        }
    }
    // As many doublings as the longest way over the map takes, the last
    // into the texture that does not hold the map now shown.
    const auto kLongest = static_cast<std::uint32_t>(std::ceil(std::hypot(map_.columns, map_.rows)));
    const std::uint32_t kDoublings = std::bit_width(kLongest);
    std::size_t into = holds_;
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
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, block_.data(), sizeof(block_))) !=
            mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(
             native_, upload, groundsResource_, 0, map_.grounds.data(), map_.grounds.size() * sizeof(LandGround))) !=
            mrhi_success) {
        return failed("the land's terrains could not be written", outcome);
    }
    return {};
}

result::Status LandShadow::record(const Pipelines& pipelines) {
    if (!enabled_ || !makes_) {
        return {};
    }
    std::array<mrhiBinding, 3> table = {bufferAt(0, blockResource_, sizeof(block_)),
                                        bufferAt(1, groundsResource_, map_.grounds.size() * sizeof(LandGround)),
                                        mrhiBinding{}};
    if (lays_) {
        mrhiResult outcome = mrhi_success;
        if ((outcome = mrhiPass_Begin(native_, laying_)) != mrhi_success ||
            (outcome = mrhiPass_SetGraphicsPipeline(native_, laying_, pipelines.landSeed.pipeline)) != mrhi_success) {
            return failed("the land's heights could not be laid", outcome);
        }
        for (std::uint32_t at = 0; at < sources_.size(); ++at) {
            table[2] = textureAt(2, sources_[at]);
            if ((outcome = mrhiPass_SetBindings(native_, laying_, 0, table.data(), table.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native_, laying_, 3, 1, 0, at)) != mrhi_success) {
                return failed("a terrain's heights could not be laid", outcome);
            }
        }
        if ((outcome = mrhiPass_End(native_, laying_)) != mrhi_success) {
            return failed("the land's heights could not be laid", outcome);
        }
    }
    for (const Step& step : steps_) {
        table[2] = textureAt(2, step.from);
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
    if (enabled_ && makes_) {
        if (submitted) {
            laid_ = true;
            sun_ = nextSun_;
            holds_ = nextHolds_;
            ++times_;
        } else {
            // What the textures hold is not known.
            laid_ = false;
            sun_ = {0, 0, 0};
        }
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

} // namespace rawframe::render_scene_gpu
