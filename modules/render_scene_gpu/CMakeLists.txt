# The 3D scene's GPU half over the one device,
# apart from the CPU half because Maul RHI is not on every client yet.
# Client only: the dedicated server links none of it, and a platform Maul
# RHI is not built for has no module at all.
if(NOT TARGET rawframe_render)
    return()
endif()

rawframe_module(NAME render_scene_gpu SOURCES src/ahead.cpp src/blocks.cpp src/bloom.cpp src/capture.cpp src/casting.cpp src/clumps.cpp src/contact.cpp src/decals.cpp src/probes.cpp src/environment.cpp src/focus.cpp src/land.cpp src/kept.cpp src/local.cpp src/mesh_blocks.cpp src/meshes.cpp src/metering.cpp src/mirror.cpp src/models.cpp src/motion.cpp src/occlusion.cpp src/overlay.cpp src/participant.cpp src/particles.cpp src/picture.cpp src/places.cpp src/post.cpp src/pipelines.cpp src/programs.cpp src/reflection.cpp src/renderer.cpp src/runs.cpp src/sampled.cpp src/shades.cpp src/sight.cpp src/skies.cpp src/skinning.cpp src/stands.cpp src/states.cpp src/tables.cpp src/temporal.cpp src/view_buffers.cpp src/views.cpp src/windows.cpp src/writes.cpp DEPS render render_scene view cover_gpu cover stand light_volume terrain particles_gpu particles material texture mesh composition diagnostics result base)
rawframe_shader_containers(TARGET rawframe_render_scene_gpu NAMES scene occlusion reflect motion focus contact shades decal probe places skies land sight kept resolve reexpose fxaa overlay overlaid bloom gather local meter skin shadow sky temporal tonemap post)
rawframe_module_fuzz(NAME render_scene_gpu TARGET states MAX_LEN 2048 SEEDS tests/seeds/states SOURCES tests/fuzz_states.cpp)
# What a material's program was linked with, the renderer's own scene or not.
rawframe_embedded_file(TARGET rawframe_render_scene_gpu
                       FILE "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/program_scene.digest"
                       HEADER program_scene_digest.h SYMBOL kProgramScene)
# Which of a program material's containers the build's driver reads,
# as the engine's own are chosen.
if(RAWFRAME_SHADER_SUFFIX STREQUAL ".metal")
    target_compile_definitions(rawframe_render_scene_gpu PRIVATE RAWFRAME_PROGRAM_CONTAINER=1)
elseif(RAWFRAME_SHADER_SUFFIX STREQUAL ".d3d12")
    target_compile_definitions(rawframe_render_scene_gpu PRIVATE RAWFRAME_PROGRAM_CONTAINER=2)
else()
    target_compile_definitions(rawframe_render_scene_gpu PRIVATE RAWFRAME_PROGRAM_CONTAINER=0)
endif()

rawframe_module_tests(NAME render_scene_gpu SOURCES tests/air_test.cpp tests/bloom_test.cpp tests/capture_test.cpp tests/clumps_test.cpp tests/contact_test.cpp tests/decal_test.cpp tests/environment_test.cpp tests/features_test.cpp tests/focus_test.cpp tests/grading_test.cpp tests/metering_test.cpp tests/motion_test.cpp tests/multisample_test.cpp tests/occlusion_test.cpp tests/overlay_test.cpp tests/places_test.cpp tests/participant_test.cpp tests/particle_body_test.cpp tests/particle_lamp_test.cpp tests/particle_test.cpp tests/particle_wear_test.cpp tests/post_process_test.cpp tests/program_test.cpp tests/reflection_test.cpp tests/renderer_test.cpp tests/shadow_test.cpp tests/skinning_test.cpp tests/states_test.cpp tests/surface_test.cpp tests/view_test.cpp)
if(TARGET rawframe_render_scene_gpu_tests)
    # The longest beside the cook's: begun early, so that it ends no run alone.
    set_tests_properties(render_scene_gpu PROPERTIES COST 100 PROCESSORS 2)
endif()
if(TARGET rawframe_render_scene_gpu_tests)
    # The material written for the tests, built by tools/gen_shaders.py
    # with the scene, in the container the build's driver reads.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/checker.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "checker_container.h" SYMBOL "kCheckerContainer")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/checker.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "checker_shadow_container.h" SYMBOL "kCheckerShadowContainer")
    # The proof: a graph's material as rawframe.material writes
    # it, and the same written by hand.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/faded.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "faded_scene_container.h" SYMBOL "kFadedScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/faded.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "faded_shadow_container.h" SYMBOL "kFadedShadow")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/satin.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "satin_scene_container.h" SYMBOL "kSatinScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/satin.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "satin_shadow_container.h" SYMBOL "kSatinShadow")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/faded_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "faded_graph_scene_container.h" SYMBOL "kFadedGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/faded_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "faded_graph_shadow_container.h" SYMBOL "kFadedGraphShadow")
    # A graph's material that lifts its model with the World's time.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/rising_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "rising_graph_scene_container.h" SYMBOL "kRisingGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/rising_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "rising_graph_shadow_container.h" SYMBOL "kRisingGraphShadow")
    # A graph's material colored and lifted by the World's wind.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/windy_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "windy_graph_scene_container.h" SYMBOL "kWindyGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/windy_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "windy_graph_shadow_container.h" SYMBOL "kWindyGraphShadow")
    # A graph's material colored and lifted by its mesh's own values.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/valued_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "valued_graph_scene_container.h" SYMBOL "kValuedGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/valued_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "valued_graph_shadow_container.h" SYMBOL "kValuedGraphShadow")
    # A graph's material reading textures in both stages.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/heights_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "heights_graph_scene_container.h" SYMBOL "kHeightsGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/heights_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "heights_graph_shadow_container.h" SYMBOL "kHeightsGraphShadow")
    # A graph's material green on its front and red on its back.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/facing_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "facing_graph_scene_container.h" SYMBOL "kFacingGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/facing_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "facing_graph_shadow_container.h" SYMBOL "kFacingGraphShadow")
    # A graph's material whose color is its tint parameter's.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/tinted_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "tinted_graph_scene_container.h" SYMBOL "kTintedGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/tinted_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "tinted_graph_shadow_container.h" SYMBOL "kTintedGraphShadow")
    # A graph's material colored by its model's and its eye's spaces.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/spaced_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "spaced_graph_scene_container.h" SYMBOL "kSpacedGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/spaced_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "spaced_graph_shadow_container.h" SYMBOL "kSpacedGraphShadow")
    # A graph's material coated smooth over a rough base.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/coated_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "coated_graph_scene_container.h" SYMBOL "kCoatedGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/coated_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "coated_graph_shadow_container.h" SYMBOL "kCoatedGraphShadow")
    # A graph's material brushed along a turn its parameter gives.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/brushed_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "brushed_graph_scene_container.h" SYMBOL "kBrushedGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/brushed_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "brushed_graph_shadow_container.h" SYMBOL "kBrushedGraphShadow")
    # A graph's material of clear glass, seen through.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/glass_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "glass_graph_scene_container.h" SYMBOL "kGlassGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/glass_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "glass_graph_shadow_container.h" SYMBOL "kGlassGraphShadow")
    # A water, as thick as the way to what lies behind it.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/water_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "water_graph_scene_container.h" SYMBOL "kWaterGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/water_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "water_graph_shadow_container.h" SYMBOL "kWaterGraphShadow")
    # A frosted glass, its roughness blurring what it lets through.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/frosted_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "frosted_graph_scene_container.h" SYMBOL "kFrostedGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/frosted_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "frosted_graph_shadow_container.h" SYMBOL "kFrostedGraphShadow")
    # A leaf light shines through.
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/leaf_graph.scene${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "leaf_graph_scene_container.h" SYMBOL "kLeafGraphScene")
    rawframe_embedded_file(TARGET rawframe_render_scene_gpu_tests
                           FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated/leaf_graph.shadow${RAWFRAME_SHADER_SUFFIX}.mrsc"
                           HEADER "leaf_graph_shadow_container.h" SYMBOL "kLeafGraphShadow")
endif()
