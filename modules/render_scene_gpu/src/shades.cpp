#include "shades.h"

#include "environment.h"
#include "rawframe/base/texel_measuring.h"

#include <algorithm>
#include <maul-rhi/encoder.h>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// How much of the shades joined is the new frame's.
constexpr float kNew = 0.1F;
/// How far those before may lie past what the new frame finds about a place: as
/// far as its noise goes.
constexpr float kPast = 0.05F;
/// The noise goes on by irrational steps, which a float tells apart up to here.
constexpr std::uint32_t kNoises = 4096;

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind, mrhiTextureAspect aspect = {}) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = aspect}};
}

} // namespace

LampShades::LampShades(mrhiDevice* native) noexcept : native_(native) {
}

LampShades::~LampShades() {
    // Maul RHI retires what a frame still uses once the frame is done.
    drop();
}

void LampShades::drop() noexcept {
    for (mrhiTextureId* const kEach : {&kept_[0], &kept_[1], &motions_}) {
        if (native_ != nullptr && kEach->index1 != 0) {
            static_cast<void>(mrhiDestroyTexture(native_, *kEach));
        }
        *kEach = {};
    }
    width_ = 0;
    height_ = 0;
    ready_ = false;
}

result::Status LampShades::sized(std::uint32_t width, std::uint32_t height) {
    if (width_ == width && height_ == height) {
        return {};
    }
    drop();
    for (mrhiTextureId* const kEach : {&kept_[0], &kept_[1], &motions_}) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kEach == &motions_ ? kMotionFormat : kSceneFormat;
        def.width = width;
        def.height = height;
        def.usage = mrhi_textureSampled | mrhi_textureRenderTarget;
        if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, kEach); kMade != mrhi_success) {
            drop();
            return failed("the lamps' shades could not be made", kMade);
        }
    }
    width_ = width;
    height_ = height;
    return {};
}

bool LampShades::wanted(const render_scene::SceneFrame& frame) noexcept {
    return render_scene::shadesSoftly(frame) &&
           std::ranges::any_of(frame.lights3d, [](const render_scene::SceneLight& light) {
               return light.radius > 0 && light.shadowSlots > 0;
           });
}

result::Status LampShades::declare(const render_scene::SceneFrame& frame,
                                   bool made,
                                   const FrameBlock& block,
                                   std::uint32_t width,
                                   std::uint32_t height,
                                   std::vector<mrhiAccess>& writes) {
    enabled_ = made && wanted(frame);
    if (!enabled_) {
        return {};
    }
    RAWFRAME_TRY(sized((width + 1) / 2, (height + 1) / 2));
    writing_ = ready_ ? 1 - last_ : 0;
    block_ = ShadeBlock{
        .toClip = block.viewProjection,
        .toPoint = inverseOf(block.viewProjection),
        .clusterGrid = block.clusterGrid,
        .clusterDepth = block.clusterDepth,
        .forward = block.forward,
        .state = {static_cast<float>(frames_ % kNoises), frame.temporal.history && ready_ ? kNew : 1.0F, kPast, 0}};
    for (const auto& [kPicture, kInto] : {std::pair{kept_[writing_], &joined_},
                                          std::pair{kept_[1 - writing_], &before_},
                                          std::pair{motions_, &went_}}) {
        if (const mrhiResult kImported = mrhiImportTexture(native_, kPicture, kInto); kImported != mrhi_success) {
            return failed("the lamps' shades could not join the frame", kImported);
        }
    }
    for (mrhiResourceId* const kInto : {&found_, &even_}) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kSceneFormat;
        def.width = width_;
        def.height = height_;
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, kInto); kDeclared != mrhi_success) {
            return failed("the lamps' shades' targets could not be declared", kDeclared);
        }
    }
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = sizeof(ShadeBlock);
    if (const mrhiResult kDeclared = mrhiDeclareBuffer(native_, &def, &blockResource_); kDeclared != mrhi_success) {
        return failed("the lamps' shades' view could not be declared", kDeclared);
    }
    writes.push_back(wholeOf(blockResource_, mrhi_accessCopyDestination));
    return {};
}

bool LampShades::enabled() const noexcept {
    return enabled_;
}

bool LampShades::joins() const noexcept {
    return block_.state[1] < 1;
}

mrhiResourceId LampShades::left() const noexcept {
    return joined_;
}

result::Status LampShades::add(mrhiResourceId into, std::vector<mrhiAccess> reads, const char* name, mrhiPassId& pass) {
    reads.insert(reads.end(), lamps_.begin(), lamps_.end());
    reads.push_back(wholeOf(depth_, mrhi_accessSampled, mrhi_aspectDepthOnly));
    reads.push_back(wholeOf(surfaces_, mrhi_accessSampled));
    reads.push_back(wholeOf(blockResource_, mrhi_accessUniform));
    mrhiPassDef def = mrhiDefaultPassDef();
    def.colorTargets[0].resource = into;
    def.colorTargets[0].load = mrhi_loadDiscard;
    def.colorTargets[0].store = mrhi_storeKeep;
    def.colorTargetCount = 1;
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    if (timer_ != nullptr) {
        timer_->time(def, name);
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &pass); kAdded != mrhi_success) {
        return failed("a pass of the lamps' shades could not be added", kAdded);
    }
    return {};
}

result::Status LampShades::addPasses(const std::vector<mrhiAccess>& lamps,
                                     mrhiResourceId depth,
                                     mrhiResourceId surfaces,
                                     mrhiResourceId seen) {
    if (!enabled_) {
        return {};
    }
    lamps_ = lamps;
    depth_ = depth;
    surfaces_ = surfaces;
    // How far each place went tells where it was in the picture before.
    seen_ = joins() ? seen : mrhiResourceId{};
    block_.state[3] = seen_.index1 != 0 ? 1.0F : 0.0F;
    std::vector<mrhiAccess> asked;
    block_.forward[3] = static_cast<float>(base::texelForm());
    if (seen_.index1 != 0) {
        asked = {wholeOf(seen_, mrhi_accessSampled), wholeOf(went_, mrhi_accessSampled)};
    }
    RAWFRAME_TRY(add(found_, std::move(asked), "lamp shades", finding_));
    RAWFRAME_TRY(add(even_, {wholeOf(found_, mrhi_accessSampled)}, "lamp shades evened", evening_));
    std::vector<mrhiAccess> joined = {wholeOf(even_, mrhi_accessSampled)};
    if (joins()) {
        joined.push_back(wholeOf(before_, mrhi_accessSampled));
        joined.push_back(wholeOf(went_, mrhi_accessSampled));
    }
    return add(joined_, std::move(joined), "lamp shades joined", joining_);
}

result::Status LampShades::addKeeping(mrhiResourceId motion) {
    if (!enabled_) {
        return {};
    }
    motion_ = motion;
    return add(went_, {wholeOf(motion_, mrhi_accessSampled)}, "lamp shades kept", keeping_);
}

result::Status LampShades::write(mrhiPassId upload) {
    if (mrhiResult outcome = mrhi_success;
        enabled_ && (outcome = mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, &block_, sizeof(ShadeBlock))) !=
                        mrhi_success) {
        return failed("the lamps' shades' view could not be written", outcome);
    }
    return {};
}

result::Status LampShades::draw(mrhiPassId pass,
                                const Asked& pipeline,
                                const std::array<mrhiBinding, kTableSlots>& table,
                                const std::array<mrhiResourceId, 3>& pictures) {
    mrhiBinding exposure = table[8];
    exposure.slot = 11;
    const std::array<mrhiBinding, 12> kBindings = {bufferAt(0, blockResource_, sizeof(ShadeBlock)),
                                                   depthAt(1, depth_),
                                                   textureAt(2, surfaces_),
                                                   table[3],
                                                   table[4],
                                                   table[5],
                                                   table[6],
                                                   table[7],
                                                   textureAt(8, pictures[0]),
                                                   textureAt(9, pictures[1]),
                                                   textureAt(10, pictures[2]),
                                                   exposure};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, pass)) != mrhi_success ||
        (outcome = mrhiPass_SetGraphicsPipeline(native_, pass, pipeline.pipeline)) != mrhi_success ||
        (outcome = mrhiPass_SetBindings(native_, pass, 0, kBindings.data(), kBindings.size())) != mrhi_success ||
        (outcome = mrhiPass_Draw(native_, pass, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, pass)) != mrhi_success) {
        return failed("the lamps' shades could not be drawn", outcome);
    }
    return {};
}

result::Status
LampShades::record(const Pipelines& pipelines, const std::array<mrhiBinding, kTableSlots>& table, mrhiResourceId none) {
    if (!enabled_) {
        return {};
    }
    none_ = none;
    RAWFRAME_TRY(draw(finding_,
                      pipelines.shadesFind,
                      table,
                      seen_.index1 != 0 ? std::array{none, seen_, went_} : std::array{none, none, none}));
    RAWFRAME_TRY(draw(evening_, pipelines.shadesEven, table, {found_, none, none}));
    return draw(joining_, pipelines.shadesJoin, table, {even_, joins() ? before_ : none, joins() ? went_ : none});
}

result::Status LampShades::recordKeeping(const Pipelines& pipelines,
                                         const std::array<mrhiBinding, kTableSlots>& table) {
    if (!enabled_) {
        return {};
    }
    return draw(keeping_, pipelines.shadesKeep, table, {none_, none_, motion_});
}

void LampShades::ended(bool submitted) noexcept {
    // A frame that was dropped drew nothing: what is kept is still whole.
    if (!submitted) {
        return;
    }
    ready_ = enabled_;
    if (ready_) {
        last_ = writing_;
        ++frames_;
    }
}

} // namespace rawframe::render_scene_gpu
