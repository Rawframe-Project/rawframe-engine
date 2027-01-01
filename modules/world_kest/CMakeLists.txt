# Kest-scripted games in the World: Kest functions run as World systems over
# lent columns (written columns journaled and committed only when every call
# succeeds), and a participant that loads a game description. Separate from
# rawframe.world and rawframe.kest because neither should know the other.
rawframe_module(NAME world_kest
    SOURCES src/analyses.cpp src/animation_doors.cpp src/animation_plan.cpp src/commands.cpp src/command_doors.cpp src/cooked_game.cpp src/description_lines.cpp src/description_words.cpp src/cooked_mod.cpp src/field_hints.cpp src/effect_doors.cpp src/game.cpp src/game_debugging.cpp src/admission.cpp src/game_files.cpp src/game_names.cpp src/game_files_animations.cpp src/game_files_digest.cpp src/game_files_meshes.cpp src/game_files_participant.cpp src/game_participant.cpp src/game_persistence.cpp src/game_plans.cpp src/field_kinds.cpp src/game_scenes.cpp src/game_stands.cpp src/kest_systems.cpp src/world_doors.cpp src/kest_timing.cpp src/layouts.cpp src/loading_picture.cpp src/message_doors.cpp src/mod.cpp src/navigation.cpp src/waypoints.cpp src/winds.cpp src/mod_api.cpp src/mod_fuel.cpp src/mod_handlers.cpp src/mod_services.cpp src/mod_set.cpp src/spawn_scene.cpp src/physics_doors.cpp src/player_doors.cpp src/ui_doors.cpp src/sound_doors.cpp src/cursor_doors.cpp src/frame_doors.cpp src/debug_doors.cpp src/view_doors.cpp src/predictor.cpp src/presentation.cpp src/regions.cpp src/riders.cpp src/replication.cpp src/scene_follower.cpp src/settings.cpp src/sequences.cpp src/server_systems.cpp src/splines.cpp src/timers.cpp src/queue_doors.cpp src/log_doors.cpp
    DEPS world_animation animation mesh tilemap scatter sequence sound_analysis vfx spline stand terrain scene game_content content kest_library navigation physics2d physics3d physics wind world_replication world_runtime world_save world_snapshot kest network world composition schema execution diagnostics document result base
)

# Games read from directories, written by the test or in the tree, where
# there are files; the web build runs the rest, which play the test games
# held in memory as a web client holds its files.
set(rawframe_world_kest_directory_tests "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(rawframe_world_kest_directory_tests tests/animation_game_test.cpp tests/clock_test.cpp tests/game_description_test.cpp tests/game_scene_test.cpp tests/game_test.cpp tests/persistent_test.cpp tests/gale_test.cpp tests/plaza_test.cpp tests/quarry_test.cpp tests/reach_test.cpp tests/save_game_test.cpp tests/stalls_test.cpp)
endif()
rawframe_module_tests(NAME world_kest SOURCES tests/admission_test.cpp tests/cooked_game_test.cpp tests/door_test.cpp tests/effect_test.cpp tests/kest_timing_test.cpp tests/mod_api_test.cpp tests/mod_fuel_test.cpp tests/mod_services_test.cpp
    tests/command_test.cpp tests/held_game_test.cpp tests/kest_systems_test.cpp tests/log_test.cpp tests/lookup_test.cpp tests/message_test.cpp tests/presentation_test.cpp tests/regions_test.cpp
    ${rawframe_world_kest_directory_tests})
rawframe_module_fuzz(NAME world_kest TARGET cooked RUNS 10000 MAX_LEN 16384 SEEDS tests/seeds/cooked SOURCES tests/fuzz_cooked.cpp)
rawframe_module_fuzz(NAME world_kest TARGET descriptions RUNS 10000 MAX_LEN 8192 SEEDS tests/seeds/descriptions SOURCES tests/fuzz_descriptions.cpp)
rawframe_module_fuzz(NAME world_kest TARGET loading RUNS 20000 SEEDS tests/seeds/loading SOURCES tests/fuzz_loading.cpp)
rawframe_module_fuzz(NAME world_kest TARGET mod_fuel RUNS 20000 MAX_LEN 128 SEEDS tests/seeds/mod_fuel SOURCES tests/fuzz_mod_fuel.cpp)
if(TARGET rawframe_world_kest_tests)
    target_compile_definitions(rawframe_world_kest_tests PRIVATE
        RAWFRAME_WORLD_KEST_GAMES="${RAWFRAME_TEST_FILES}/modules/world_kest/tests/game/"
        RAWFRAME_SAMPLE_GAMES="${RAWFRAME_TEST_FILES}/games/"
        RAWFRAME_WORLD_KEST_MODULES="${RAWFRAME_TEST_FILES}/modules/kest_library/kest/")
endif()
