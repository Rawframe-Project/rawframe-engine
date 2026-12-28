# Cooking: sidecar-identified sources through registered
# importers into content-addressed artifacts, a content manifest, and a
# receipt. Import tooling only; no client or server closure may depend on it.
rawframe_module(NAME cook
    SOURCES src/animation.cpp src/audio.cpp src/blockout.cpp src/cook.cpp src/cover.cpp src/importers.cpp src/font.cpp src/game.cpp src/game_sounds.cpp src/kest.cpp src/light_volume.cpp src/material.cpp src/material_textures.cpp src/mesh.cpp src/mod.cpp src/project.cpp src/put.cpp src/scatter.cpp src/scene.cpp src/sequence.cpp src/stand.cpp src/vfx.cpp src/terrain.cpp
            src/text.cpp src/texture.cpp src/tilemap.cpp
    DEPS blockout terrain tilemap scatter sequence vfx cover stand light_volume process localization animation material graph mesh_import mesh texture_import texture font_import ui scene world_kest input kest_library kest audio_import audio content document execution result base
)
rawframe_importer_digests(TARGET rawframe_cook)

rawframe_module_tests(NAME cook SOURCES tests/blockout_test.cpp tests/cook_test.cpp tests/cover_test.cpp tests/light_volume_test.cpp tests/font_test.cpp tests/material_test.cpp tests/scatter_test.cpp tests/sequence_test.cpp tests/vfx_test.cpp tests/terrain_test.cpp tests/texture_test.cpp tests/tilemap_test.cpp)
if(TARGET rawframe_cook_tests)
    # The longest by far, for the shader toolchain: begun first, and with room
    # for the programs it builds side by side.
    set_tests_properties(cook PROPERTIES COST 200 PROCESSORS 4)
    target_compile_definitions(rawframe_cook_tests PRIVATE
        RAWFRAME_COOK_DATA="${RAWFRAME_TEST_FILES}/modules/audio_import/tests/data/"
        RAWFRAME_SAMPLE_GAMES="${RAWFRAME_TEST_FILES}/games/"
        RAWFRAME_MATERIAL_SEEDS="${RAWFRAME_TEST_FILES}/modules/material/tests/canvas_seeds/"
        RAWFRAME_SURFACE_SEEDS="${RAWFRAME_TEST_FILES}/modules/material/tests/seeds/"
        RAWFRAME_SHADER_GENERATOR="${PROJECT_SOURCE_DIR}/tools/gen_shaders.py"
        RAWFRAME_TEXTURE_DATA="${RAWFRAME_TEST_FILES}/modules/texture_import/tests/data/"
        RAWFRAME_UI_FONTS="${RAWFRAME_TEST_FILES}/modules/ui/tests/fonts/")
endif()
