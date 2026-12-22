#pragma once

#include "pipelines.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What a sky between two pictures is mixed from: the pictures' ids and
/// which image each is drawn from, the first's side and levels, which the mix
/// takes, and how far it has gone from the first to the second in 256ths.
struct SkyMixture {
    std::uint64_t from = 0;
    std::uint64_t to = 0;
    std::uint64_t fromRead = 0;
    std::uint64_t toRead = 0;
    std::uint32_t side = 0;
    std::uint32_t levels = 0;
    std::uint32_t share = 0;

    friend bool operator==(const SkyMixture&, const SkyMixture&) = default;
};

/// The sky between two pictures: one cube kept from frame to frame, so
/// everything that sees the sky, the pass that draws it and every surface
/// it lights, samples one picture. It is drawn again only when what it is
/// mixed from changes, which over an evening is a few times a second.
class SkyMix {
public:
    explicit SkyMix(mrhiDevice* native) noexcept;
    SkyMix(const SkyMix&) = delete;
    SkyMix& operator=(const SkyMix&) = delete;
    ~SkyMix();

    /// Joins the open frame with `asked` mixed from the pictures' resources
    /// in it, or leaves it out of the frame when none is.
    result::Status declare(const SkyMixture* asked, mrhiResourceId from, mrhiResourceId to);

    /// The mixed picture joined to the open frame.
    [[nodiscard]] mrhiResourceId cube() const noexcept;

    /// Its passes, a face of a level each, when it is drawn again.
    result::Status addPasses();
    result::Status record(const Pipelines& pipelines);

    /// The frame ended: the mix is held only when the frame was submitted.
    void ended(bool submitted) noexcept;

private:
    mrhiDevice* native_ = nullptr;
    mrhiTextureId texture_{};
    /// What the cube holds, nothing before it is drawn, and noted only once
    /// a frame that drew it was submitted; what the open frame asks for;
    /// and whether it draws it.
    SkyMixture held_;
    SkyMixture asked_;
    /// The cube's own side and levels.
    std::uint32_t side_ = 0;
    std::uint32_t levels_ = 0;
    bool draws_ = false;
    mrhiResourceId cube_{};
    mrhiResourceId from_{};
    mrhiResourceId to_{};
    std::vector<mrhiPassId> passes_;
};

} // namespace rawframe::render_scene_gpu
