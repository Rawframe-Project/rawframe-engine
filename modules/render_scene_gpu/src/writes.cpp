#include "writes.h"

#include "blocks.h"
#include "bloom.h"
#include "clear.h"
#include "contact.h"
#include "decals.h"
#include "focus.h"
#include "land.h"
#include "local.h"
#include "metering.h"
#include "motion.h"
#include "occlusion.h"
#include "overlay.h"
#include "places.h"
#include "post.h"
#include "probes.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "reflection.h"
#include "sight.h"
#include "skinning.h"

#include <algorithm>
#include <array>

namespace rawframe::render_scene_gpu {

namespace {

/// One write of `count` blocks of `each` bytes, or of one where a buffer
/// holds one at least.
std::uint64_t written(std::uint64_t count, std::uint64_t each) noexcept {
    return render::bufferUploadBytes(std::max<std::uint64_t>(count, 1) * each);
}

/// The writes of a frame's materials and of the moved air behind them.
std::uint64_t materialBytesOf(const render_scene::SceneFrame& frame) noexcept {
    const std::size_t kMoved = frame.moved[0].size() + frame.moved[1].size();
    return written(frame.materials.size(), sizeof(render_scene::MaterialBlob)) +
           (kMoved > 0 ? written(kMoved, sizeof(render_scene::AirRow)) : 0);
}

} // namespace

std::uint64_t writtenBytesOf(const render_scene::SceneFrame& frame) noexcept {
    // Every model drawn, and every caster once in each cascade and square
    // it falls into.
    std::uint64_t instances = frame.draws.size();
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        instances += frame.shadows.cascades[at].casterCount;
    }
    for (const render_scene::ShadowSlot& kSlot : frame.lightShadows.slots) {
        instances += kSlot.casterCount;
    }
    std::uint64_t bytes = written(instances, kInstanceBytes);
    // The view's own blocks and tables.
    bytes += written(1, sizeof(FrameBlock)) + written(1, sizeof(SkyBlock));
    bytes += frame.lights.clear.has_value() ? written(1, sizeof(DomeBlock)) : 0;
    bytes += written(frame.lights3d.size(), sizeof(LightBlock));
    bytes += materialBytesOf(frame);
    bytes += written(std::max<std::size_t>(frame.clusters.ranges.size(), 4), sizeof(std::uint32_t));
    bytes += written(frame.clusters.indices.size(), sizeof(std::uint32_t));
    bytes += written(frame.decals.size(), sizeof(DecalBlock));
    bytes += written(frame.probes.size(), sizeof(ProbeBlock)) + placedBytesOf(frame);
    // The shadows': a view a cascade and a square, and the squares' table.
    const std::uint64_t kSlots = frame.lightShadows.slots.size();
    bytes += (frame.shadows.count + kSlots) * written(1, sizeof(CasterBlock));
    bytes += written(kSlots, sizeof(SlotBlock));
    bytes += skinnedBytesOf(frame);
    // A block an effect, asked for or not: some kilobytes in all.
    bytes += written(1, sizeof(LocalBlock)) + written(1, sizeof(TemporalBlock)) + written(1, sizeof(OcclusionBlock)) +
             written(1, sizeof(ContactBlock)) + written(1, sizeof(MotionBlock)) + written(1, sizeof(GatherBlock)) +
             written(1, sizeof(LensBlock)) + (2 * written(1, sizeof(PictureBlock)));
    // The reflections' has the air and its rooms, so it counts where asked for.
    if (frame.reflections.enabled || frame.mirror.has_value()) {
        bytes += written(1, sizeof(ReflectionBlock));
    }
    // The land's shadow, on a frame that makes it again.
    if (LandShadow::wanted(frame)) {
        bytes += written(1, sizeof(std::array<float, 4>)) +
                 written(std::min(frame.grounds.size(), LandShadow::kMostGrounds), sizeof(LandGround));
    }
    bytes += written(1, sizeof(ExposureBlock)) + written(1, sizeof(MeterBlock)) +
             written(kHistogramBins, sizeof(std::uint32_t));
    bytes += (frame.postProcesses.size() + 1) * written(1, sizeof(PostBlock));
    bytes += written(1, sizeof(OverlayBlock)) + written(1, sizeof(GroundBlock)) +
             written(frame.overlay.size(), sizeof(PieceBlock));
    bytes += written(frame.particles.shadows.size(), sizeof(particles::BodyShadow)) +
             written(frame.particles.shadowCells.size(), sizeof(particles::ShadowCell));
    bytes += particles_gpu::besideBytesOf(frame.particles, frame.materials.size());
    if (!frame.mirrorsAsked.empty()) {
        bytes += written(1, sizeof(LookingBlock)) + written(1, sizeof(std::uint32_t));
    }
    // What a mirror shows is drawn with buffers of its own.
    if (frame.mirror.has_value()) {
        const render_scene::SceneFrame& shown = *frame.mirror->frame;
        std::uint64_t placed = shown.draws.size();
        for (std::size_t at = 0; at < shown.shadows.count; ++at) {
            placed += shown.shadows.cascades[at].casterCount;
        }
        bytes += shown.shadows.count * written(1, sizeof(CasterBlock));
        bytes += written(placed, kInstanceBytes) + written(1, sizeof(FrameBlock)) + written(1, sizeof(SkyBlock)) +
                 written(shown.lights3d.size(), sizeof(LightBlock)) + materialBytesOf(shown) +
                 written(std::max<std::size_t>(shown.clusters.ranges.size(), 4), sizeof(std::uint32_t)) +
                 written(shown.clusters.indices.size(), sizeof(std::uint32_t)) +
                 written(shown.probes.size(), sizeof(ProbeBlock)) + skinnedBytesOf(shown);
    }
    return bytes;
}

} // namespace rawframe::render_scene_gpu
