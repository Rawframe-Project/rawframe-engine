#pragma once

// Which effects a frame asks for by its own settings.

#include "contact.h"
#include "land.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"

#include <algorithm>
#include <array>

namespace rawframe::render_scene_gpu {

/// The effects a frame's own settings ask for, whatever else it draws.
inline constexpr std::array kAskedByTheFrame = {Effect::Skinning,
                                                Effect::Occlusion,
                                                Effect::Reflections,
                                                Effect::Surfaces,
                                                Effect::MotionBlur,
                                                Effect::DepthOfField,
                                                Effect::Bloom,
                                                Effect::LocalExposure,
                                                Effect::Fxaa,
                                                Effect::Overlay,
                                                Effect::Land,
                                                Effect::ContactShadows,
                                                Effect::Decals,
                                                Effect::Probes,
                                                Effect::Places,
                                                Effect::PostProcess};

[[nodiscard]] inline bool asksFor(const render_scene::SceneFrame& frame, Effect effect) {
    switch (effect) {
    case Effect::Skinning:
        return !frame.palette.empty();
    case Effect::Occlusion:
        return frame.occlusion.enabled;
    case Effect::Reflections:
        // They read the picture before, which only a view antialiased over
        // time keeps; a mirror is of the frame itself.
        return frame.mirror.has_value() || (frame.reflections.enabled && frame.temporal.enabled);
    case Effect::Surfaces:
        // The reflections have their own.
        return (frame.occlusion.enabled || ContactPass::tells(frame)) && !asksFor(frame, Effect::Reflections);
    case Effect::Skies:
        return frame.lights.environment != 0 && frame.lights.nextEnvironment != 0 &&
               frame.lights.environment != frame.lights.nextEnvironment && frame.lights.nextShare > 0 &&
               frame.lights.nextShare < 1;
    case Effect::MotionBlur:
        return frame.motionBlur.enabled;
    case Effect::DepthOfField:
        return frame.depthOfField.enabled;
    case Effect::Bloom:
        return frame.bloom.enabled;
    case Effect::LocalExposure:
        return frame.localExposure.enabled;
    case Effect::Fxaa:
        return frame.fxaa;
    case Effect::Overlay:
        return !frame.overlay.empty() || frame.ground;
    case Effect::Land:
        return LandShadow::wanted(frame);
    case Effect::ContactShadows:
        return ContactPass::asked(frame) || LandShadow::wanted(frame);
    case Effect::Decals:
        return !frame.decals.empty();
    case Effect::Probes:
        return !frame.probes.empty();
    case Effect::Places:
        return std::ranges::any_of(frame.probes, [](const render_scene::SceneProbe& probe) {
            return probe.places != nullptr;
        });
    case Effect::PostProcess:
        return !frame.postProcesses.empty();
    default:
        return false;
    }
}

} // namespace rawframe::render_scene_gpu
