# The cook tool: import tooling's process entry over rawframe.cook.
# No runtime closure contains it.
rawframe_host(NAME cook_tool OUTPUT rawframe-cook
    SOURCES src/main.cpp
    DEPS cook host process localization animation material graph mesh_import mesh scene world_kest input kest_library kest audio_import audio content document execution result base
)
rawframe_checks_importer_digests(TARGET rawframe_host_cook_tool)
# The engine's shader generator, which builds a program material, named from
# where the tool is built: a whole path would tell whose machine that was.
file(RELATIVE_PATH shader_generator ${CMAKE_CURRENT_BINARY_DIR} ${PROJECT_SOURCE_DIR}/tools/gen_shaders.py)
target_compile_definitions(rawframe_host_cook_tool PRIVATE RAWFRAME_SHADER_GENERATOR="${shader_generator}")
# The scene the renderer beside this tool draws with: programs linked with
# another are none it takes.
rawframe_embedded_file(TARGET rawframe_host_cook_tool
                       FILE "${PROJECT_SOURCE_DIR}/modules/render_scene_gpu/src/generated/program_scene.digest"
                       HEADER program_scene_digest.h SYMBOL kProgramScene)

if(RAWFRAME_BUILD_TESTS)
    # A bad argument is a usage error, not a crash.
    add_test(NAME cook_usage COMMAND rawframe_host_cook_tool)
    set_tests_properties(cook_usage PROPERTIES WILL_FAIL TRUE)
    # An author's crate with no subasset map, mapped by the tool and cooked.
    add_test(NAME cook_map_subassets
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/map_subassets.sh
                     $<TARGET_FILE:rawframe_host_cook_tool> ${PROJECT_SOURCE_DIR}
                     ${CMAKE_CURRENT_BINARY_DIR}/map_subassets)
    # A game under a folder no single ANSI code page names.
    add_test(NAME cook_unicode_path
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/unicode_path.sh
                     $<TARGET_FILE:rawframe_host_cook_tool> ${PROJECT_SOURCE_DIR}
                     ${CMAKE_CURRENT_BINARY_DIR}/unicode_path)
    set_tests_properties(cook_unicode_path PROPERTIES PASS_REGULAR_EXPRESSION "cooked under a named folder")
    # What a refused source says: the file, the place in it, and why.
    add_test(NAME cook_says_where
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/says_where.sh
                     $<TARGET_FILE:rawframe_host_cook_tool> ${CMAKE_CURRENT_BINARY_DIR}/says_where
                     ${PROJECT_SOURCE_DIR}/modules/material/tests/seeds/faded.material)
    set_tests_properties(cook_says_where PROPERTIES PASS_REGULAR_EXPRESSION "said where")
endif()
