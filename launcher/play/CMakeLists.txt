# The launcher: a standalone game's dedicated server started as a
# process of its own, then its client pinned to it, after following its
# release channel where it does. No runtime closure contains it.
rawframe_host(NAME play_tool OUTPUT rawframe-play
    SOURCES src/main.cpp src/bring_forward.cpp src/told.cpp
    DEPS process window composition diagnostics result base
)
if(WIN32)
    target_link_libraries(rawframe_host_play_tool PRIVATE ws2_32)
endif()
# A windowed program on Windows: a player starting an exported game sees no
# console; `main` stays the entry. Rawframe's mark as its icon.
if(WIN32)
    target_sources(rawframe_host_play_tool PRIVATE resources/rawframe-play.rc)
    set_target_properties(rawframe_host_play_tool PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_options(rawframe_host_play_tool PRIVATE "LINKER:/ENTRY:mainCRTStartup")
endif()

if(RAWFRAME_BUILD_TESTS)
    add_test(NAME play_usage COMMAND rawframe_host_play_tool --config)
    set_tests_properties(play_usage PROPERTIES WILL_FAIL TRUE)
    # Runners and a copy of it played through the launcher at the same
    # time: each time the server started and listening, the client (a bots
    # process) admitted and ending on its own, and the server then asked to stop,
    # stopping cleanly. The copy keeps a save, and with it its port. A second
    # start of the one that runs ends with 3.
    add_test(NAME play_launched
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/launched.sh
                     $<TARGET_FILE:rawframe_host_play_tool> $<TARGET_FILE:rawframe_host_dedicated_server>
                     $<TARGET_FILE:rawframe_host_bots> games/runners/runners.game
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(play_launched PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bots\":1,\"admitted\":1,.*\"exit\":\"clean_stop\".*\"bots\":1,\"admitted\":1,.*\"exit\":\"clean_stop\".*the game is running already.*play: exit 0, a copy 0, its port kept, started again 3")
    # The launcher killed: its server and client stop with it.
    add_test(NAME play_orphaned
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/orphaned.sh
                     $<TARGET_FILE:rawframe_host_play_tool> $<TARGET_FILE:rawframe_host_dedicated_server>
                     $<TARGET_FILE:rawframe_host_bots> games/arena/arena.game
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(play_orphaned PROPERTIES PASS_REGULAR_EXPRESSION "both stopped with the launcher")
    # A game that ends by itself, told in the player's language.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND RAWFRAME_XVFB)
        add_test(NAME play_told
                 COMMAND ${RAWFRAME_SHELL} ${PROJECT_SOURCE_DIR}/tools/xvfb_run.sh -s "-screen 0 640x480x24" ${RAWFRAME_SHELL}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tests/told.sh $<TARGET_FILE:rawframe_host_play_tool>)
        set_tests_properties(play_told PROPERTIES
                             PASS_REGULAR_EXPRESSION "Runners.*Oyun bir hata yüzünden kapandı.*client.log.*Runners.*Das Spiel konnte nicht gestartet werden.*pas pu démarrer.*temporary.*pas pu démarrer.*temporary.*Descargue el juego de nuevo.*El juego se cerró por un error.*told of the Release once")
    endif()
    # Runners exported to follow its studio's mirror, 0.2.0 then released on
    # stable: the launcher installs it before the game plays it, finds it
    # current the next time, and with the mirror gone plays it still.
    if(TARGET rawframe_host_client AND RAWFRAME_XVFB)
        add_test(NAME play_follows
                 COMMAND ${RAWFRAME_SHELL} ${PROJECT_SOURCE_DIR}/tools/xvfb_run.sh -s "-screen 0 1280x720x24 -br" ${RAWFRAME_SHELL}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tests/followed.sh $<TARGET_FILE:rawframe_host_export_tool>
                         $<TARGET_FILE:rawframe_host_cook_tool> $<TARGET_FILE:rawframe_host_build_tool>
                         $<TARGET_FILE:rawframe_host_dedicated_server> $<TARGET_FILE:rawframe_host_client>
                         $<TARGET_FILE:rawframe_host_play_tool> $<TARGET_FILE:rawframe_host_install_tool>
                         ${PROJECT_BINARY_DIR}/hosts/arena/runners_content "${CMAKE_CURRENT_BINARY_DIR}/Çığ Łódź 日本/followed"
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(play_follows PROPERTIES
                             LABELS integration
                             FIXTURES_REQUIRED runners_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "followed: first: both played 0.2.0: yes; followed 1, current 0; said: *\n.*followed: again: both played 0.2.0: yes; followed 0, current 1; said: *\n.*followed: unreachable: both played 0.2.0: yes; followed 0, current 0; said: rawframe-play: following the channel ended with [1-9][0-9]*; playing what the library has")
    endif()
endif()
