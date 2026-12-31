# The export tool: a game made into a folder that plays standalone,
# through the cook and the build tool run as processes. Packaging tooling;
# no runtime closure contains it.
rawframe_host(NAME export_tool OUTPUT rawframe-export
    SOURCES src/main.cpp src/folders.cpp src/licenses.cpp
    DEPS process release audio content document input network_quic texture_import texture world_kest composition result base
)

target_compile_definitions(rawframe_host_export_tool PRIVATE RAWFRAME_ENGINE_VERSION="${PROJECT_VERSION}")

if(RAWFRAME_BUILD_TESTS)
    add_test(NAME export_usage COMMAND rawframe_host_export_tool)
    set_tests_properties(export_usage PROPERTIES WILL_FAIL TRUE)
    # A web export without its web player stops before cooking, saying what
    # is missing, and leaves no folder.
    add_test(NAME export_missing_player
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/missing.sh $<TARGET_FILE:rawframe_host_export_tool>
                     $<TARGET_FILE:rawframe_host_cook_tool> $<TARGET_FILE:rawframe_host_build_tool>
                     $<TARGET_FILE:rawframe_host_dedicated_server> games/runners ${CMAKE_CURRENT_BINARY_DIR}/missing
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(export_missing_player PROPERTIES
                         PASS_REGULAR_EXPRESSION
                         "export: 1\nrawframe-export: the web player's rawframe-web-client.wasm is not at [^\n]*nowhere[^\n]*\nfolder left: no\nwithout a player: 1\nrawframe-export: the tools at [^\n]* came without the web player[^\n]*(\n[^\n]*)*half a player: 1\nrawframe-export: the dedicated server is not at [^\n]*player[^\n]*\nanother player: 1\nrawframe-export: the programs in [^\n]*player are of version 0.0.1 and these tools of[^\n]*\nnotices outside: 1\nrawframe-export: the game's file of notices is named by a path within its own directory, and not ../said.txt[^\n]*\nicon outside: (no links here|1\nrawframe-export: the game's icon.png is a link out of its directory)")
    # Runners exported for Android: its package's configuration pinned
    # to the identity the exported server holds, and that server, started as
    # written, admitting a bot that plays from the package's library.
    add_test(NAME runners_exported_android
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/exported_android.sh
                     $<TARGET_FILE:rawframe_host_export_tool> $<TARGET_FILE:rawframe_host_cook_tool>
                     $<TARGET_FILE:rawframe_host_build_tool> $<TARGET_FILE:rawframe_host_dedicated_server>
                     $<TARGET_FILE:rawframe_host_bots> games/runners ${CMAKE_CURRENT_BINARY_DIR}/runners_android
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(runners_exported_android PROPERTIES
                         TIMEOUT 300
                         PASS_REGULAR_EXPRESSION
                         "android export: \"target\":\"android\", pinned to the server's identity: yes, admitted 1, licenses: yes")
    # Runners exported for iOS the same way, the application made
    # from a stand-in client bundle carrying the game and named by it.
    add_test(NAME runners_exported_ios
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/exported_android.sh
                     $<TARGET_FILE:rawframe_host_export_tool> $<TARGET_FILE:rawframe_host_cook_tool>
                     $<TARGET_FILE:rawframe_host_build_tool> $<TARGET_FILE:rawframe_host_dedicated_server>
                     $<TARGET_FILE:rawframe_host_bots> games/runners ${CMAKE_CURRENT_BINARY_DIR}/runners_ios ios
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(runners_exported_ios PROPERTIES
                         TIMEOUT 300
                         PASS_REGULAR_EXPRESSION
                         "ios export: \"target\":\"ios\", pinned to the server's identity: yes, admitted 1, application <string>local.runners</string> carrying the game, licenses: yes")
    # Reach exported to be shown on a headset: its client asks for
    # one, its README says so, and its server admits a bot from its folder;
    # the web is refused one.
    if(TARGET rawframe_host_client)
        add_test(NAME reach_exported_headset
                 COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/exported_headset.sh
                         $<TARGET_FILE:rawframe_host_export_tool> $<TARGET_FILE:rawframe_host_cook_tool>
                         $<TARGET_FILE:rawframe_host_build_tool> $<TARGET_FILE:rawframe_host_dedicated_server>
                         $<TARGET_FILE:rawframe_host_client> $<TARGET_FILE:rawframe_host_play_tool>
                         $<TARGET_FILE:rawframe_host_bots> games/reach ${CMAKE_CURRENT_BINARY_DIR}/reach
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(reach_exported_headset PROPERTIES PASS_REGULAR_EXPRESSION
                             "headset export: asked yes, told yes, web refused, admitted 1")
    endif()
    # Stalls exported under a studio's key and played from its folder with
    # the real client in a window: the key set pinned and the secret
    # left out, its font read from the folder's library, the player
    # admitted, frames shown, its window titled as the export was told
    # and carrying the game's own icon at its three sides,
    # the server stopping cleanly, and the launcher
    # ending with the client's code (a clean stop, or under load a
    # controlled overload of the software rasterizer's window).
    if(TARGET rawframe_host_client AND RAWFRAME_XVFB)
        add_test(NAME stalls_exported
                 COMMAND ${RAWFRAME_SHELL} ${PROJECT_SOURCE_DIR}/tools/xvfb_run.sh -s "-screen 0 1280x720x24 -br" ${RAWFRAME_SHELL}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tests/exported.sh $<TARGET_FILE:rawframe_host_export_tool>
                         $<TARGET_FILE:rawframe_host_cook_tool> $<TARGET_FILE:rawframe_host_build_tool>
                         $<TARGET_FILE:rawframe_host_dedicated_server> $<TARGET_FILE:rawframe_host_client>
                         $<TARGET_FILE:rawframe_host_play_tool> games/tycoon "${CMAKE_CURRENT_BINARY_DIR}/Çığ Łódź 日本/stalls"
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(stalls_exported PROPERTIES
                             LABELS integration
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "export: keys studio.keys fonts read 1, admitted 1, frames shown [1-9][0-9]*, titled: yes, icons: 64 32 16 , client stopped (clean_stop|controlled_overload), server stopped clean_stop, the launcher's code the client's: yes, controls readable: yes, tells no build folder: yes")
        if(RAWFRAME_SANITIZE MATCHES "address")
            # A client drawn long under load leaves a thread's allocations in
            # a library unloaded before LeakSanitizer reports, so no
            # suppression can name them; the report stays in client.log, but
            # does not change the code the launcher must pass on.
            set_tests_properties(stalls_exported PROPERTIES ENVIRONMENT "LSAN_OPTIONS=exitcode=0")
        endif()
    endif()
endif()
