# Scenario tests: whole slices of the engine working together, which no single
# module's tests may reach because of the module graph. One program a file,
# so the files run beside each other rather than one after another.
foreach(scenario compensation game_subassets game_tilemaps install kest_bots replication replication_commands
        replication_hanging replication_input replication_mappings replication_shown replication_turns)
    add_executable(rawframe_scenario_${scenario}_tests ${scenario}_test.cpp)
    rawframe_precompile(rawframe_scenario_${scenario}_tests)
    rawframe_windows_program(rawframe_scenario_${scenario}_tests)
    target_link_libraries(rawframe_scenario_${scenario}_tests PRIVATE
        rawframe_policy rawframe::world_kest rawframe::physics2d rawframe::world_replication rawframe::network_loopback
        rawframe::build rawframe::install rawframe::cook rawframe::game_content rawframe::test)
    # The install scenario reads the golden Build and pins the plans
    # made of it.
    target_compile_definitions(rawframe_scenario_${scenario}_tests PRIVATE
        RAWFRAME_BUILD_GOLDEN="${RAWFRAME_TEST_FILES}/modules/build/tests/golden/"
        RAWFRAME_PLAN_GOLDEN="${RAWFRAME_TEST_FILES}/tests/scenarios/golden/"
        RAWFRAME_SAMPLE_GAMES="${RAWFRAME_TEST_FILES}/games/")
    add_test(NAME scenario_${scenario} COMMAND rawframe_scenario_${scenario}_tests)
endforeach()

# An editor's World drawn where it is kept, as Studio's viewport draws it.
add_executable(rawframe_scenario_scene_preview_tests scene_preview_test.cpp)
rawframe_precompile(rawframe_scenario_scene_preview_tests)
rawframe_windows_program(rawframe_scenario_scene_preview_tests)
target_link_libraries(rawframe_scenario_scene_preview_tests PRIVATE
    rawframe_policy rawframe::render_canvas rawframe::render_scene rawframe::world_kest rawframe::physics3d
    rawframe::world_replication
    rawframe::game_content rawframe::world_animation rawframe::view rawframe::cook
    rawframe::test)
target_compile_definitions(rawframe_scenario_scene_preview_tests PRIVATE
    RAWFRAME_SAMPLE_GAMES="${RAWFRAME_TEST_FILES}/games/")
add_test(NAME scenario_scene_preview COMMAND rawframe_scenario_scene_preview_tests)

# A terrain under what walks on it.
add_executable(rawframe_scenario_ground_tests ground_test.cpp)
rawframe_precompile(rawframe_scenario_ground_tests)
rawframe_windows_program(rawframe_scenario_ground_tests)
target_link_libraries(rawframe_scenario_ground_tests PRIVATE
    rawframe_policy rawframe::terrain rawframe::navigation rawframe::test)
add_test(NAME scenario_ground COMMAND rawframe_scenario_ground_tests)

# A join over QUIC, where the transport's own bounds are what is held.
if(TARGET rawframe_network_quic)
    add_executable(rawframe_scenario_replication_quic_tests replication_quic_test.cpp)
    rawframe_precompile(rawframe_scenario_replication_quic_tests)
    rawframe_windows_program(rawframe_scenario_replication_quic_tests)
    target_link_libraries(rawframe_scenario_replication_quic_tests PRIVATE
        rawframe_policy rawframe::world_replication rawframe::network_loopback rawframe::network_quic rawframe::test)
    add_test(NAME scenario_replication_quic COMMAND rawframe_scenario_replication_quic_tests)
endif()

# The Perl a Windows configure builds OpenSSL with: refused, then heard
# once set, in the same tree. The choice is plain CMake, so it is checked
# on every system.
add_test(NAME scenario_windows_perl
         COMMAND "${CMAKE_COMMAND}" "-DRAWFRAME_SOURCE=${PROJECT_SOURCE_DIR}"
                 "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/windows_perl"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/windows_perl/windows_perl_test.cmake")
