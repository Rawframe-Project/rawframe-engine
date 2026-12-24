#pragma once

// The material importer (`rawframe.material`): a surface
// material's graph document, read as hostile input in its canonical form,
// compiled, and cooked into the runtime's material. It takes no settings.
// A graph the blob cannot fold is written as Slang and cooked with its own
// program, where the shader toolchain is given.

#include "rawframe/base/sha256.h"
#include "rawframe/cook/cook.h"

#include <filesystem>
#include <functional>
#include <optional>

namespace rawframe::cook {

/// The shader toolchain a program material is built with: a Python
/// and the engine's shader generator (`tools/gen_shaders.py`), run as
/// `<python> <generator> --material <source> <directory>`, which links the
/// scene's containers with the material, with the pinned Slang compiler
/// and the cross compilers it finds; and the digest of all it runs, which
/// enters the key of every material.
struct ShaderTools {
    std::filesystem::path python;
    std::filesystem::path generator;
    base::Sha256Digest identity{};
    /// Where the programs it built are kept, by the digest of the toolchain,
    /// the program's source and its bindings, and of nothing else: a cook
    /// by another build of this tool, or in another tree, reuses them.
    /// Several cooks may share it at once. Empty for nowhere.
    std::filesystem::path programs;
    /// Whether the toolchain's files are still those `identity` is of, asked
    /// once a program is built: one built of others is refused, never kept
    /// under a digest that is not its own. None asks nothing.
    std::function<bool()> unchanged;
    /// Build a program once and not twice (`CookRequest::once`): it is kept as
    /// such, and a cook that asks for two builds it once more and compares.
    bool once = false;
};

/// Without the toolchain, a graph the blob cannot fold is refused
/// (`ToolFailed`), saying the toolchain is needed.
[[nodiscard]] Importer materialImporter(std::optional<ShaderTools> tools = std::nullopt);
/// The post-process importer (`rawframe.postprocess`): a post
/// process's graph document, read and folded alike. It takes no settings.
[[nodiscard]] Importer postProcessImporter() noexcept;
/// The canvas material importer (`rawframe.canvasmaterial`): a
/// canvas material's graph document, read and folded alike. It takes no
/// settings.
[[nodiscard]] Importer canvasImporter() noexcept;

} // namespace rawframe::cook
