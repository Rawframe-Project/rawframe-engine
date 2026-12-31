#include "particles.h"

#include "tables.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace rawframe::render_scene_gpu {

namespace {

/// The light from all around in the open, by its picture or the sky's and the
/// ground's color, with what the game adds from above and from below.
std::array<std::array<float, 4>, 4> openOf(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept {
    const bool kPictured = block.environment[3] >= 0.5F;
    const std::array<float, 3> kSkies = underClouds(frame.lights, block).sky;
    std::array<std::array<float, 4>, 4> made =
        kPictured ? aroundOf(block.irradiance, kSkies) : std::array<std::array<float, 4>, 4>{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const float kSky = kSkies.at(channel);
        const float kGround = frame.lights.ground.at(channel);
        if (!kPictured) {
            made[0].at(channel) = (kSky + kGround) / 2;
            made[2].at(channel) = (kSky - kGround) / 2;
        }
        made[0].at(channel) += (block.above.at(channel) + block.below.at(channel)) / 2;
        made[2].at(channel) += (block.above.at(channel) - block.below.at(channel)) / 2;
    }
    return made;
}

/// What a lit particle takes: the light a surface there does, and the sun's
/// shadows.
particles_gpu::LightBlock lightOf(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept {
    return particles_gpu::LightBlock{
        .toSun = {frame.lights.toSun[0], frame.lights.toSun[1], frame.lights.toSun[2], block.shadow[0]},
        .sun = {frame.lights.sun[0], frame.lights.sun[1], frame.lights.sun[2], block.shadow[1]},
        .around = openOf(frame, block),
        .forward = block.forward,
        .cascadeFar = block.cascadeFar,
        .cascades = block.cascades,
        .clusterGrid = block.clusterGrid,
        .clusterDepth = block.clusterDepth};
}

} // namespace

std::array<std::array<float, 4>, 4> aroundOf(const std::array<std::array<float, 4>, 9>& irradiance,
                                             const std::array<float, 3>& scale) noexcept {
    std::array<std::array<float, 4>, 4> made{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        made[0].at(channel) = scale.at(channel) * irradiance[0].at(channel) * 0.282095F;
        made[1].at(channel) = scale.at(channel) * irradiance[3].at(channel) * 0.488603F;
        made[2].at(channel) = scale.at(channel) * irradiance[1].at(channel) * 0.488603F;
        made[3].at(channel) = scale.at(channel) * irradiance[2].at(channel) * 0.488603F;
    }
    return made;
}

std::uint64_t keyOf(mrhiResourceId resource) noexcept {
    return render::requestKey(resource.index1, resource.generation);
}

particles_gpu::ViewBlock particleViewOf(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept {
    // The eye's right and up: the view's first two rows.
    return particles_gpu::ViewBlock{.viewProjection = block.viewProjection,
                                    .right = {frame.view[0], frame.view[4], frame.view[8], 0},
                                    .up = {frame.view[1], frame.view[5], frame.view[9], 0},
                                    .lens = {frame.projection[14], 0, 0, 0},
                                    .air = block.air,
                                    .light = lightOf(frame, block)};
}

std::vector<particles_gpu::Material> particleMaterialsOf(std::span<const render_scene::MaterialBlob> materials,
                                                         std::span<const render_scene::SceneTextures> textures,
                                                         const render::DeviceTextures& held,
                                                         const Pipelines& pipelines) {
    const auto kBound = [&held, &pipelines](const render_scene::SceneTexture& texture) {
        mrhiBinding image{};
        mrhiBinding filter{};
        bindTexture(held, pipelines, image, filter, texture);
        return particles_gpu::BoundTexture{.texture = keyOf(image.resource),
                                           .sampler =
                                               render::requestKey(filter.sampler.index1, filter.sampler.generation)};
    };
    std::vector<particles_gpu::Material> made;
    made.reserve(materials.size());
    for (std::size_t place = 0; place < materials.size(); ++place) {
        const render_scene::MaterialBlob& kBlob = materials[place];
        const render_scene::SceneTextures kTextures =
            place < textures.size() ? textures[place] : render_scene::SceneTextures{};
        // The blob's flags: two where the base texture's
        // color multiplies the base color, four where its alpha multiplies
        // the opacity, eight where the emission texture's color multiplies
        // the emission, sixteen where it has a normal texture.
        const auto kFlags = static_cast<std::uint32_t>(kBlob[15]);
        const bool kTinted = (kFlags & 2U) != 0;
        const bool kShaped = (kFlags & 4U) != 0;
        const bool kGlowing = (kFlags & 8U) != 0;
        // Until it is loaded a particle is lit as a ball: the white that
        // stands in for a texture is no normal.
        const bool kBent = (kFlags & 16U) != 0 && held.resource(kTextures.normal.id) != 0;
        const std::array<float, 4> kBase = {kBlob[0], kBlob[1], kBlob[2], 0};
        const std::array<float, 4> kEmission = {kBlob[8], kBlob[9], kBlob[10], 0};
        particles_gpu::MaterialBlock block{
            .color = kTinted ? std::array<float, 4>{} : kBase,
            .colorTexture = kTinted ? kBase : std::array<float, 4>{},
            .emission = kGlowing ? std::array<float, 4>{} : kEmission,
            .emissionTexture = kGlowing ? kEmission : std::array<float, 4>{},
            .baseMap = {kBlob[16], kBlob[17], kBlob[18], kBlob[19]},
            .emissionMap = {kBlob[24], kBlob[25], kBlob[26], kBlob[27]},
            .normalMap = {kBlob[28], kBlob[29], kBlob[30], kBlob[31]},
            .flags = {(kShaped ? particles_gpu::kShapedByTexture : 0U) | (kBent ? particles_gpu::kBentByTexture : 0U),
                      std::bit_cast<std::uint32_t>(kBlob[35]),
                      0,
                      0}};
        (kShaped ? block.colorTexture : block.color)[3] = kBlob[12];
        made.push_back(particles_gpu::Material{.block = block,
                                               .blend = particles_gpu::Blend::Over,
                                               .color = kBound(kTextures.base),
                                               .emission = kBound(kTextures.emission),
                                               .normal = kBound(kTextures.normal)});
    }
    // The lines' two, after the frame's own: white, whole,
    // untextured, so a line's color stands as it is, whatever the
    // exposure; the second drawn over everything.
    for (const std::uint32_t kFlags : {0U, particles_gpu::kOverEverything}) {
        made.push_back(particles_gpu::Material{.block = particles_gpu::MaterialBlock{.color = {1, 1, 1, 1},
                                                                                     .baseMap = {1, 1, 0, 0},
                                                                                     .emissionMap = {1, 1, 0, 0},
                                                                                     .flags = {kFlags, 0, 0, 0}},
                                               .blend = particles_gpu::Blend::Over,
                                               .color = kBound(render_scene::SceneTexture{}),
                                               .emission = kBound(render_scene::SceneTexture{}),
                                               .normal = kBound(render_scene::SceneTexture{})});
    }
    return made;
}

} // namespace rawframe::render_scene_gpu
