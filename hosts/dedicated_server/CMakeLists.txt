# The dedicated server executable: a thin process entry over rawframe.host with
# the server closure's registrars.
rawframe_host(NAME dedicated_server OUTPUT rawframe-server
    SOURCES src/main.cpp
    DEPS host game_content network_quic physics2d physics3d world_animation world_replication world_tooling world_kest world_runtime composition diagnostics result base
)

if(RAWFRAME_BUILD_TESTS)
    # Starts, runs its iterations, and stops in order.
    add_test(NAME dedicated_server_smoke
             COMMAND rawframe_host_dedicated_server --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke.conf)
    set_tests_properties(dedicated_server_smoke PROPERTIES PASS_REGULAR_EXPRESSION "\"code\":\"stopped\"")
    # Stops in order when the tool that started it is killed.
    add_test(NAME dedicated_server_orphaned
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/orphaned.sh $<TARGET_FILE:rawframe_host_dedicated_server>
                     ${CMAKE_CURRENT_BINARY_DIR}/orphaned)
    set_tests_properties(dedicated_server_orphaned PROPERTIES PASS_REGULAR_EXPRESSION "stopped with its parent|skip: not Linux or macOS")
    # Loads a Kest-scripted game, ticks it, and stops. Paths in the
    # configuration are relative to the repository root.
    add_test(NAME dedicated_server_kest_game
             COMMAND rawframe_host_dedicated_server --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/kest_game.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(dedicated_server_kest_game PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"code\":\"game_loaded\".*\"code\":\"stopped\"")
    # Stalls: three owners build on one plot in one tick and one stall
    # stands, besides the lot's ground; a fourth, without coins, builds none.
    add_test(NAME tycoon_crowded
             COMMAND rawframe_host_dedicated_server --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/tycoon_crowded.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(tycoon_crowded PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bodiesMade\":2,\"bodiesRemoved\":0,\"bodiesRefused\":0,.*\"code\":\"tick_summary\"[^\n]*\"entities\":6}")
    # The same, started from elsewhere: the configuration's paths are under
    # its own directory, not where the process starts.
    add_test(NAME dedicated_server_elsewhere
             COMMAND rawframe_host_dedicated_server --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/kest_game.conf
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(dedicated_server_elsewhere PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"code\":\"game_loaded\".*\"code\":\"stopped\"")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    # A path that is wrong is refused with a word of it, and never ends the
    # server by an abort.
    add_test(NAME dedicated_server_paths_given
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/paths_given.py
                     $<TARGET_FILE:rawframe_host_dedicated_server> ${CMAKE_CURRENT_BINARY_DIR}/paths_given)
    # Serves the Kest game over QUIC with an identity made at start.
    add_test(NAME dedicated_server_quic
             COMMAND rawframe_host_dedicated_server --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/quic.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(dedicated_server_quic PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"code\":\"ready\".*\"code\":\"listening\".*\"code\":\"stopped\"")
    # A port one server holds is refused to a second, not shared.
    add_test(NAME dedicated_server_port_taken
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/taken.sh $<TARGET_FILE:rawframe_host_dedicated_server>
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(dedicated_server_port_taken PROPERTIES PASS_REGULAR_EXPRESSION "server B refused the port A holds")
    # A checkpoint restores: a server restored at tick 50 and run to 100
    # captures the same bytes as the server that ran there itself.
    add_test(NAME dedicated_server_checkpoint
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/checkpoint.sh $<TARGET_FILE:rawframe_host_dedicated_server>
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(dedicated_server_checkpoint PROPERTIES PASS_REGULAR_EXPRESSION "checkpoints identical")
    # Runners keeps its hall's age from one run of the server to the next.
    add_test(NAME dedicated_server_save
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/save.sh $<TARGET_FILE:rawframe_host_dedicated_server>
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(dedicated_server_save PROPERTIES PASS_REGULAR_EXPRESSION "hall kept across runs")
    # A bad argument is a usage error, not a crash.
    add_test(NAME dedicated_server_usage COMMAND rawframe_host_dedicated_server --bogus)
    set_tests_properties(dedicated_server_usage PROPERTIES WILL_FAIL TRUE)
endif()
