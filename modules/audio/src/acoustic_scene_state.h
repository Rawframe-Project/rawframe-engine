#pragma once

// An acoustic scene's insides, for the queries Sounds runs on it.

#include "rawframe/audio/acoustic_scene.h"

#include <maul-audio/scene.h>

namespace rawframe::audio {

struct AcousticScene::State {
    maudScene* scene = nullptr;
    std::vector<AcousticMaterial> materials;
    std::size_t triangles = 0;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        maudDestroyScene(scene);
    }
};

} // namespace rawframe::audio
