#include "rawframe/base/sun_measuring.h"
#include <cstdio>
#include <cmath>
#include "capture.h"

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/base/half.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "rawframe/texture/texture.h"

#include <cstring>
#include <limits>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::render_scene_gpu {

namespace {

/// The bytes of a pixel's light, four half floats, and of its depth.
constexpr std::size_t kLightBytes = 8;
constexpr std::size_t kDepthBytes = 4;

} // namespace

LightCapturing::LightCapturing(render::Device& device) noexcept : device_(&device) {
}

void LightCapturing::ask() noexcept {
    asked_ = true;
    refused_.reset();
}

result::Status LightCapturing::declare(const std::array<mrhiResourceId, 2>& targets,
                                       std::uint32_t width,
                                       std::uint32_t height,
                                       const render_scene::SceneFrame& frame) {
    pass_.reset();
    if (!asked_) {
        return {};
    }
    if (std::uint64_t{width} * height * (kLightBytes + kDepthBytes) > device_->readbackBytes() || width == 0 ||
        height == 0) {
        asked_ = false;
        refused_ = result::fail(result::ErrorClass::OutOfRange,
                                kSceneGpuDomain,
                                code(SceneGpuError::OverLimit),
                                "a frame's light is read back at once, and this one is larger than that takes: draw it "
                                "smaller, or raise render.frame_transfer_mib")
                       .error()
                       .withContext("width", std::to_string(width))
                       .withContext("height", std::to_string(height));
        return {};
    }
    if (base::sun.into != nullptr) {
        const std::string kName = std::string{base::sun.into} + "/" + std::to_string(base::sun.captures);
        if (std::FILE* out = std::fopen((kName + ".json").c_str(), "w"); out != nullptr) {
            const auto kPut = [out](const char* name, const auto& all) {
                std::fprintf(out, "\"%s\":[", name);
                bool first = true;
                for (const auto kEach : all) {
                    std::fprintf(out, "%s%.9g", first ? "" : ",", static_cast<double>(kEach));
                    first = false;
                }
                std::fprintf(out, "],\n");
            };
            std::fprintf(out, "{\"picture\":%d,\"width\":%u,\"height\":%u,\n", base::sun.pictures, width, height);
            kPut("view", frame.view);
            kPut("projection", frame.projection);
            kPut("eye", frame.eye);
            std::fprintf(out, "\"cascades\":[");
            for (std::size_t at = 0; at < frame.shadows.count; ++at) {
                const render_scene::ShadowCascade& kOne = frame.shadows.cascades[at];
                std::fprintf(out, "%s{", at == 0 ? "" : ",");
                kPut("matrix", kOne.viewProjection);
                std::fprintf(out,
                             "\"far\":%.9g,\"texel\":%.9g,\"first\":%u,\"count\":%u}",
                             static_cast<double>(kOne.far),
                             static_cast<double>(kOne.texel),
                             kOne.firstCaster,
                             kOne.casterCount);
            }
            std::fprintf(out, "],\n\"casters\":[");
            for (std::size_t at = 0; at < base::sun.casters.size() && at < base::sun.boxes.size(); ++at) {
                std::fprintf(out, "%s[", at == 0 ? "" : ",\n");
                for (const float kEach : base::sun.boxes[at]) {
                    std::fprintf(out, "%.7g,", static_cast<double>(kEach));
                }
                const std::array<double, 4>& kWhat = base::sun.casters[at];
                std::fprintf(out, "%.0f,%.5g,%.0f,%.0f]", kWhat[0], kWhat[1], kWhat[2], kWhat[3]);
            }
            std::fprintf(out, "],\n\"chunks\":[");
            for (std::size_t at = 0; at < base::sun.chunks.size(); ++at) {
                const base::SunChunk& kOne = base::sun.chunks[at];
                double triangles = 0;
                double plants = 0;
                for (const auto& [kRange, kCount] : kOne.drawn) {
                    triangles += kRange < base::sun.rangeTriangles.size() ? base::sun.rangeTriangles[kRange] * kCount : 0;
                    plants += kCount;
                }
                std::fprintf(out,
                             "%s[%u,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,%.0f,%.0f]",
                             at == 0 ? "" : ",\n",
                             kOne.view,
                             static_cast<double>(kOne.least[0]),
                             static_cast<double>(kOne.least[1]),
                             static_cast<double>(kOne.least[2]),
                             static_cast<double>(kOne.most[0]),
                             static_cast<double>(kOne.most[1]),
                             static_cast<double>(kOne.most[2]),
                             plants,
                             triangles);
            }
            std::fprintf(out, "]}\n");
            std::fclose(out);
        }
    }
    std::array<mrhiAccess, 2> reads{};
    for (std::size_t at = 0; at < reads.size(); ++at) {
        reads[at] = {.resource = targets[at],
                     .kind = mrhi_accessCopySource,
                     .range = {.baseMip = 0,
                               .mipCount = MRHI_REMAINING,
                               .baseLayer = 0,
                               .layerCount = 1,
                               .aspect = at == 0 ? mrhiTextureAspect{} : mrhi_aspectDepthOnly}};
    }
    mrhiPassDef def = mrhiDefaultPassDef();
    def.passClass = mrhi_passTransfer;
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    def.neverCull = true;
    mrhiPassId made{};
    if (const mrhiResult kAdded = mrhiAddPass(device_->native(), &def, &made); kAdded != mrhi_success) {
        return failed("the light's capture could not be added", kAdded);
    }
    pass_ = made;
    // The depth is reversed, one at the near plane, which the projection has.
    frame_ = {.targets = targets,
              .width = width,
              .height = height,
              .exposure = exposureOf(frame.exposure).value[1],
              .near = frame.projection[14]};
    return {};
}

result::Status LightCapturing::record() {
    if (!pass_.has_value()) {
        return {};
    }
    mrhiDevice* native = device_->native();
    const mrhiExtent3d kExtent{.width = frame_.width, .height = frame_.height, .depthOrLayers = 1};
    std::array<mrhiRequestId, 2> requests{};
    mrhiResult outcome = mrhiPass_Begin(native, *pass_);
    for (std::size_t at = 0; at < requests.size() && outcome == mrhi_success; ++at) {
        const mrhiTextureCopy kSource{.resource = frame_.targets[at],
                                      .aspect = at == 0 ? mrhiTextureAspect{} : mrhi_aspectDepthOnly};
        outcome = mrhiPass_ReadTexture(native, *pass_, &kSource, &kExtent, &requests[at]);
    }
    if (outcome == mrhi_success) {
        outcome = mrhiPass_End(native, *pass_);
    }
    if (outcome != mrhi_success) {
        return failed("the light could not be read back", outcome);
    }
    reading_ = requests;
    return {};
}

void LightCapturing::ended(bool submitted) noexcept {
    if (!pass_.has_value()) {
        return;
    }
    pass_.reset();
    if (!submitted) {
        reading_.reset();
        return;
    }
    asked_ = false;
    now_ = frame_;
}

result::Result<std::optional<LightCapture>> LightCapturing::taken() {
    if (refused_.has_value()) {
        return std::unexpected<result::Error>{*std::exchange(refused_, std::nullopt)};
    }
    if (!reading_.has_value() || asked_) {
        return std::nullopt;
    }
    device_->pump();
    // Both come with the frame; the light's answer is kept until the depth's
    // is there too.
    for (std::size_t at = 0; at < reading_->size(); ++at) {
        if (answered_[at]) {
            continue;
        }
        const mrhiRequestId kRequest = (*reading_)[at];
        auto answered = device_->answer(render::requestKey(kRequest.index1, kRequest.generation));
        if (!answered.has_value()) {
            return std::nullopt;
        }
        if (!answered->has_value()) {
            reading_.reset();
            answered_ = {};
            return std::unexpected<result::Error>{std::move(answered->error())};
        }
        answered_[at] = true;
    }
    const std::array<mrhiRequestId, 2> kReading = *reading_;
    reading_.reset();
    answered_ = {};
    const std::size_t kPixels = std::size_t{now_.width} * now_.height;
    std::array<std::vector<std::byte>, 2> bytes{std::vector<std::byte>(kPixels * kLightBytes),
                                                std::vector<std::byte>(kPixels * kDepthBytes)};
    for (std::size_t at = 0; at < bytes.size(); ++at) {
        std::size_t read = 0;
        if (const mrhiResult kTaken =
                mrhiRequest_TakeReadback(device_->native(), kReading[at], bytes[at].data(), bytes[at].size(), &read);
            kTaken != mrhi_success || read != bytes[at].size()) {
            return failed("the light read back could not be taken", kTaken);
        }
    }
    LightCapture made{.width = now_.width, .height = now_.height};
    made.light.reserve(kPixels * 3);
    made.ahead.reserve(kPixels);
    for (std::size_t pixel = 0; pixel < kPixels; ++pixel) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            std::uint16_t half = 0;
            std::memcpy(&half, bytes[0].data() + (pixel * kLightBytes) + (channel * 2), sizeof(half));
            made.light.push_back(base::floatOf(half) / now_.exposure);
        }
        // Reversed, with the far plane at infinity: the near distance over the
        // depth.
        float depth = 0;
        std::memcpy(&depth, bytes[1].data() + (pixel * kDepthBytes), sizeof(depth));
        made.ahead.push_back(depth > 0 ? now_.near / depth : std::numeric_limits<float>::infinity());
    }
    return made;
}

} // namespace rawframe::render_scene_gpu
