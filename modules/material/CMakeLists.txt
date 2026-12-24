# Materials: the `surface` family of graph
# documents, checked against the Surface contract and compiled to a
# material's typed data blob, and the `post_process` and `canvas` families
# folded to their forms. No renderer in it, so a cook reads
# materials without a device.
rawframe_module(NAME material
    SOURCES src/canvas.cpp src/common.cpp src/encoding.cpp src/fold.cpp src/functions.cpp src/inline_node.cpp src/instance.cpp src/interface.cpp src/material.cpp src/math_nodes.cpp src/parameters.cpp src/post_process.cpp src/slang.cpp src/surface_graph.cpp
    DEPS graph document result base
)

# The engine's functions, the standard subgraphs, written by
# tools/make_functions.py.
foreach(function IN ITEMS checkerboard fractal_noise_2d fresnel polar_coordinates rotate_uv tile_and_offset
                         triplanar_projection voronoi_2d water_ripples)
    string(REPLACE "_" ";" words "${function}")
    set(symbol "k")
    foreach(word IN LISTS words)
        string(SUBSTRING "${word}" 0 1 first)
        string(TOUPPER "${first}" first)
        string(SUBSTRING "${word}" 1 -1 rest)
        string(APPEND symbol "${first}${rest}")
    endforeach()
    rawframe_embedded_file(TARGET rawframe_material FILE "${CMAKE_CURRENT_SOURCE_DIR}/library/${function}.function"
                           HEADER "${function}_function.h" SYMBOL "${symbol}Function")
endforeach()

rawframe_module_tests(NAME material SOURCES tests/canvas_test.cpp tests/functions_test.cpp tests/groups_test.cpp tests/inline_test.cpp tests/instance_test.cpp tests/ints_test.cpp
                                           tests/material_test.cpp tests/nodes_test.cpp tests/post_process_test.cpp tests/switches_test.cpp
                                           tests/transform_test.cpp)
if(TARGET rawframe_material_tests)
    # The proof: a graph and the Slang written from it, which
    # the scene's tests build beside its handwritten twin.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/faded.material"
                           HEADER "faded_material.h" SYMBOL "kFadedMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/faded_graph.slang"
                           HEADER "faded_graph.h" SYMBOL "kFadedGraph")
    # Every math node of the atomic core.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/arithmetic.material"
                           HEADER "arithmetic_material.h" SYMBOL "kArithmeticMaterial")
    # A graph whose vertices rise with time, and the Slang written
    # from it, which the scene's tests draw.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/rising.material"
                           HEADER "rising_material.h" SYMBOL "kRisingMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/rising_graph.slang"
                           HEADER "rising_graph.h" SYMBOL "kRisingGraph")
    # A graph colored and lifted by the World's wind, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/windy.material"
                           HEADER "windy_material.h" SYMBOL "kWindyMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/windy_graph.slang"
                           HEADER "windy_graph.h" SYMBOL "kWindyGraph")
    # A graph colored and lifted by its mesh's own values, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/valued.material"
                           HEADER "valued_material.h" SYMBOL "kValuedMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/valued_graph.slang"
                           HEADER "valued_graph.h" SYMBOL "kValuedGraph")
    # A graph reading textures in both stages, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/heights.material"
                           HEADER "heights_material.h" SYMBOL "kHeightsMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/heights_graph.slang"
                           HEADER "heights_graph.h" SYMBOL "kHeightsGraph")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/heights_graph.json"
                           HEADER "heights_bindings.h" SYMBOL "kHeightsBindings")
    # What every scene container declares, which a material's adds to.
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/shaders/scene.json"
                           HEADER "scene_interface.h" SYMBOL "kSceneInterface")
    # A graph whose color is its face's, and the Slang written from
    # it, which the scene's tests draw.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/facing.material"
                           HEADER "facing_material.h" SYMBOL "kFacingMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/facing_graph.slang"
                           HEADER "facing_graph.h" SYMBOL "kFacingGraph")
    # A graph whose color is its tint parameter's, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/tinted.material"
                           HEADER "tinted_material.h" SYMBOL "kTintedMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/tinted_graph.slang"
                           HEADER "tinted_graph.h" SYMBOL "kTintedGraph")
    # A graph colored by its model's and its eye's spaces, and its
    # Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/spaced.material"
                           HEADER "spaced_material.h" SYMBOL "kSpacedMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/spaced_graph.slang"
                           HEADER "spaced_graph.h" SYMBOL "kSpacedGraph")
    # A graph coated smooth over a rough base, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/coated.material"
                           HEADER "coated_material.h" SYMBOL "kCoatedMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/coated_graph.slang"
                           HEADER "coated_graph.h" SYMBOL "kCoatedGraph")
    # A graph brushed along a turn its parameter gives, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/brushed.material"
                           HEADER "brushed_material.h" SYMBOL "kBrushedMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/brushed_graph.slang"
                           HEADER "brushed_graph.h" SYMBOL "kBrushedGraph")
    # A clear glass, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/glass.material"
                           HEADER "glass_material.h" SYMBOL "kGlassMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/glass_graph.slang"
                           HEADER "glass_graph.h" SYMBOL "kGlassGraph")
    # A water, as thick as the way to what lies behind it, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/water.material"
                           HEADER "water_material.h" SYMBOL "kWaterMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/water_graph.slang"
                           HEADER "water_graph.h" SYMBOL "kWaterGraph")
    # A frosted glass, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/frosted.material"
                           HEADER "frosted_material.h" SYMBOL "kFrostedMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/frosted_graph.slang"
                           HEADER "frosted_graph.h" SYMBOL "kFrostedGraph")
    # A leaf light shines through, and its Slang.
    rawframe_embedded_file(TARGET rawframe_material_tests FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/seeds/leaf.material"
                           HEADER "leaf_material.h" SYMBOL "kLeafMaterial")
    rawframe_embedded_file(TARGET rawframe_material_tests
                           FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/tests/materials/leaf_graph.slang"
                           HEADER "leaf_graph.h" SYMBOL "kLeafGraph")
endif()
rawframe_module_fuzz(NAME material TARGET documents RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_material.cpp)
rawframe_module_fuzz(NAME material TARGET post_processes RUNS 10000 SEEDS tests/post_seeds SOURCES tests/fuzz_post_process.cpp)
rawframe_module_fuzz(NAME material TARGET canvases RUNS 10000 SEEDS tests/canvas_seeds SOURCES tests/fuzz_canvas.cpp)
rawframe_module_fuzz(NAME material TARGET programs RUNS 10000 SEEDS tests/program_seeds SOURCES tests/fuzz_program.cpp)
