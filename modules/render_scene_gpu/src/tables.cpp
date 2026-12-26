#include "tables.h"

#include <array>
#include <cstddef>

namespace rawframe::render_scene_gpu {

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

mrhiBinding textureAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    return mrhiBinding{
        .slot = slot,
        .resource = resource,
        .offset = 0,
        .size = 0,
        .viewKind = mrhi_texture2d,
        .viewFormat = mrhi_formatNone,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}},
        .sampler = {}};
}

void sample(std::vector<mrhiAccess>& reads, mrhiResourceId picture, bool there) {
    if (there) {
        reads.push_back(mrhiAccess{
            .resource = picture,
            .kind = mrhi_accessSampled,
            .range = {
                .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}});
    }
}

mrhiBinding depthAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    mrhiBinding made = textureAt(slot, resource);
    made.range.aspect = mrhi_aspectDepthOnly;
    return made;
}

mrhiBinding arrayAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    mrhiBinding made = textureAt(slot, resource);
    made.viewKind = mrhi_texture2dArray;
    made.range.layerCount = MRHI_REMAINING;
    return made;
}

mrhiBinding cubeAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    mrhiBinding made = textureAt(slot, resource);
    made.viewKind = mrhi_textureCube;
    made.range.layerCount = 6;
    return made;
}

mrhiBinding cubesAt(std::uint32_t slot, mrhiResourceId resource) noexcept {
    mrhiBinding made = textureAt(slot, resource);
    made.viewKind = mrhi_textureCubeArray;
    made.range.layerCount = MRHI_REMAINING;
    return made;
}

mrhiBinding samplerAt(std::uint32_t slot, mrhiSamplerId sampler) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = {},
                       .offset = 0,
                       .size = 0,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = sampler};
}

mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

void bindTexture(const render::DeviceTextures& textures,
                 const Pipelines& pipelines,
                 mrhiBinding& image,
                 mrhiBinding& filter,
                 const render_scene::SceneTexture& texture) noexcept {
    const std::uint64_t kHeld = textures.resource(texture.id);
    image.resource = resourceOf(kHeld != 0 ? kHeld : textures.resource(0));
    filter.sampler = pipelines.materialSamplers[samplerOf(texture.filter, texture.address)];
}

mrhiResult bindOwnTable(mrhiDevice* native,
                        mrhiPassId pass,
                        const render::DeviceTextures& textures,
                        const Pipelines& pipelines,
                        const material::ProgramMaterial& program,
                        const render_scene::SceneTextures& given) noexcept {
    std::array<mrhiBinding, 2 * material::kProgramTextures> table{};
    std::uint32_t count = 0;
    std::size_t own = 0;
    for (const material::TextureSlot& kSlot : material::textureSlots(program.textures)) {
        if (kSlot.table == 0) {
            continue;
        }
        const render_scene::SceneTexture& kTexture = given.own.at(own++);
        mrhiBinding filter = samplerAt(kSlot.slot + 1, pipelines.materialSamplers[0]);
        table.at(count) = textureAt(kSlot.slot, {});
        bindTexture(textures, pipelines, table.at(count++), filter, kTexture);
        if (kSlot.sampler) {
            table.at(count++) = filter;
        }
    }
    return count == 0 ? mrhi_success : mrhiPass_SetBindings(native, pass, 1, table.data(), count);
}

} // namespace rawframe::render_scene_gpu
