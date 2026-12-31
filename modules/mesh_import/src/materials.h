#pragma once

// A glTF's materials made Rawframe materials, for the importer: each
// material and image made once, when a primitive first draws with it.

#include "rawframe/mesh_import/import.h"

#include <cgltf.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::mesh_import {

class MaterialMaker {
public:
    /// Of a glTF with these buffers. `read` and `identify` must outlive this.
    MaterialMaker(const ReadFile& read, const Identify& identify, std::span<const cgltf_buffer> buffers);

    /// The identity of the material a primitive draws with, made when it is
    /// new; nought for a primitive with none.
    [[nodiscard]] result::Result<std::uint64_t> identityOf(const cgltf_material* material);

    /// Whether a material made samples a texture.
    [[nodiscard]] bool samples() const noexcept {
        return !textures_.empty();
    }

    /// What was made, each in key order.
    [[nodiscard]] std::vector<ImportedMaterial> takeMaterials();
    [[nodiscard]] std::vector<ImportedTexture> takeTextures();

private:
    [[nodiscard]] result::Result<material::SampledTexture> sampled(const cgltf_texture_view& view, bool color);
    [[nodiscard]] result::Result<std::uint64_t> imageOf(const cgltf_image& image, bool color);
    [[nodiscard]] result::Result<std::vector<std::byte>> bytesOf(const cgltf_image& image);
    /// Counts bytes of the glTF's or of a file beside it, each once.
    void holds(const void* data, std::size_t size);

    const ReadFile* read_ = nullptr;
    const Identify* identify_ = nullptr;
    std::map<const cgltf_material*, std::uint64_t> made_;
    /// Each image's identity and whether it is sampled as color.
    std::map<const cgltf_image*, std::pair<std::uint64_t, bool>> images_;
    std::set<std::string> keys_;
    std::vector<ImportedMaterial> materials_;
    std::vector<ImportedTexture> textures_;
    /// What the glTF's buffers and the images' files hold, and what the images
    /// take of it.
    std::map<const void*, std::size_t> sources_;
    std::size_t held_ = 0;
    std::size_t taken_ = 0;
};

} // namespace rawframe::mesh_import
