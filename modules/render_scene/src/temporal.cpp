#include "camera.h"
#include "rawframe/render_scene/scene.h"
#include "scene_state.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace rawframe::render_scene {

std::array<float, 2> temporalJitter(std::uint64_t frame) noexcept {
    const auto kRadical = [](std::uint64_t index, std::uint64_t base) {
        float fraction = 1;
        float result = 0;
        while (index > 0) {
            fraction /= static_cast<float>(base);
            result += fraction * static_cast<float>(index % base);
            index /= base;
        }
        return result;
    };
    const std::uint64_t kIndex = (frame % 8) + 1;
    return {kRadical(kIndex, 2) - 0.5F, kRadical(kIndex, 3) - 0.5F};
}

void Scene::State::temporal(const SceneCamera& camera, bool sees) {
    SceneTemporal& now = frame.temporal;
    now.enabled = settings.antiAliasing == AntiAliasing::Taa && sees;
    frame.fxaa = settings.antiAliasing == AntiAliasing::Fxaa && sees;
    frame.mode = camera.mode;
    frame.samples = settings.antiAliasing == AntiAliasing::Msaa && sees ? settings.multisamples : 1;
    now.jitter = now.enabled ? temporalJitter(frames) : std::array<float, 2>{0, 0};
    const Matrix kViewProjection = times(frame.projection, frame.view);
    std::array<double, 3> moved{};
    for (std::size_t axis = 0; axis < 3 && before.eye.has_value(); ++axis) {
        moved[axis] = camera.eye[axis] - (*before.eye)[axis];
    }
    const bool kJumped = before.jumps.has_value() && camera.jumps.has_value() && *before.jumps != *camera.jumps;
    continuous = before.eye.has_value() && !kJumped &&
                 (moved[0] * moved[0]) + (moved[1] * moved[1]) + (moved[2] * moved[2]) <= kCutDistance * kCutDistance;
    now.history = now.enabled && continuous;
    now.previousViewProjection = kViewProjection;
    if (now.history) {
        // The frame before's eye-relative places are this frame's moved
        // by how far the eye went.
        now.previousViewProjection = before.viewProjection;
        for (std::size_t row = 0; row < 4; ++row) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                now.previousViewProjection[12 + row] +=
                    before.viewProjection[(axis * 4) + row] * static_cast<float>(moved[axis]);
            }
        }
    }
    latest.eye = sees ? std::optional{camera.eye} : std::nullopt;
    latest.jumps = camera.jumps;
    latest.viewProjection = kViewProjection;
    ++frames;
}

} // namespace rawframe::render_scene
