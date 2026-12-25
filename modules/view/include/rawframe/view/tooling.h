#pragma once

// The tooling endpoint's look onto a preview: what an author looks from,
// marks, outlines and asks of the frame, handed to the preview's camera
// the scene renderer looks through. Whatever holds a preview and serves
// tooling lends this one: the client program, and an editor's own World.

#include "rawframe/view/preview.h"
#include "rawframe/world_tooling/forwarding.h"
#include "rawframe/world_tooling/preview.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::view {

class PreviewTooling final : public world_tooling::Previewer {
public:
    bool look(const std::optional<world_tooling::Look>& look) override;
    /// The gizmo of the tool named `tool` (`gizmoToolNamed`) at `at`, the
    /// part named `lit` (`gizmoPartNamed`, empty for none) drawn lit;
    /// none for a name it does not know.
    bool mark(const std::optional<std::array<double, 3>>& at, std::string_view tool, std::string_view lit) override;
    bool paths(const std::vector<std::vector<std::array<double, 3>>>& paths) override;
    bool
    outlines(const std::vector<std::pair<std::array<float, 3>, std::vector<std::array<double, 6>>>>& outlines) override;
    [[nodiscard]] std::optional<world_tooling::Clicked> clicked() const override;
    /// What an editor's viewport showing this preview handed it, acted on
    /// as the window's.
    Input input(const std::vector<world_tooling::WindowInput>& events) override;
    /// The layers an editor hides, left out of what the scene draws.
    bool hide(const std::vector<std::uint32_t>& layers) override;
    /// The entity an editor's drag holds, drawn where the drag has it.
    bool hold(const std::optional<world_tooling::Held>& held) override;
    /// The looks beside the preview's own.
    bool split(const std::vector<world_tooling::Look>& others) override;
    /// What is drawn over the scene, by the overlays' names.
    bool overlay(const std::vector<std::string>& overlays) override;
    /// How the scene is drawn, by the view mode's name.
    bool viewMode(std::string_view mode) override;
    /// What the frame the scene last drew from the preview holds.
    [[nodiscard]] std::optional<world_tooling::DrawnFrame> drawn(bool steps) const override;

    PreviewCamera camera;
    world_tooling::Injection injection;
};

} // namespace rawframe::view
