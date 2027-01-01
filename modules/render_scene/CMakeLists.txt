# The 3D scene: `rawframe.model`'s models extracted
# from a client's World where their poses put them, then seen through a
# camera, culled, and queued in draw order, lit by the sun and the sky.
# Client only: the dedicated server carries the components as plain values
# and links none of this. The device half is render_scene_gpu's.
rawframe_module(NAME render_scene
    SOURCES src/camera.cpp src/cameras.cpp src/cascades.cpp src/clear_sky.cpp src/clearance.cpp src/clusters.cpp src/covers.cpp src/decals.cpp src/grading.cpp src/gizmo.cpp src/lights.cpp src/lines.cpp src/meshes.cpp src/overlays.cpp src/effects.cpp src/game_scene.cpp src/loading.cpp src/materials.cpp src/mirror.cpp src/participant.cpp src/pictures.cpp src/probes.cpp src/scene.cpp src/scene_lights.cpp src/extract.cpp src/frame_figures.cpp src/bounded.cpp src/shown_figures.cpp src/skinning.cpp src/skyline.cpp src/stands.cpp src/render_scale.cpp src/views.cpp src/still.cpp src/temporal.cpp src/wind.cpp src/air.cpp src/resting.cpp src/asked_meshes.cpp src/scene_meshes.cpp
    DEPS wind view springs particles game_textures assets texture material graph game_content content physics3d cover stand light_volume spline terrain mesh world_replication world_animation animation world_kest kest world composition schema execution diagnostics result base
)

rawframe_module_tests(NAME render_scene SOURCES tests/camera_test.cpp tests/clearance_test.cpp tests/covers_test.cpp tests/gizmo_test.cpp tests/ground_test.cpp tests/kelvin_test.cpp tests/lights_test.cpp tests/lines_test.cpp tests/mirror_test.cpp tests/picking_test.cpp tests/scene_test.cpp tests/stands_test.cpp tests/skinning_test.cpp tests/render_scale_test.cpp tests/placed_test.cpp tests/overlays_test.cpp tests/frame_figures_test.cpp tests/still_test.cpp tests/program_material_test.cpp tests/wind_test.cpp tests/air_test.cpp)
