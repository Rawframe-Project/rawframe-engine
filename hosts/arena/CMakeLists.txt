# A server and headless bots in one process over loopback, for measuring a
# networked Kest game (Tool role).
rawframe_host(NAME arena OUTPUT rawframe-arena
    SOURCES src/main.cpp
    DEPS host game_content input_kest world_audio world_localization network_loopback render_canvas world_ui render_scene physics2d physics3d world_animation world_replication world_kest world_runtime composition diagnostics result base
)
# Where Maul RHI is built, the arena can draw a client's canvas and
# scene offscreen on the one device; elsewhere it counts draws
# without one.
set(RAWFRAME_ARENA_DRAWS OFF)
if(TARGET rawframe_render_canvas_gpu)
    set(RAWFRAME_ARENA_DRAWS ON)
    target_link_libraries(rawframe_host_arena PRIVATE rawframe::render rawframe::render_canvas_gpu rawframe::render_scene_gpu)
endif()
# Where OpenXR is built, the arena's client can show its picture on a
# headset.
set(RAWFRAME_ARENA_HEADSET OFF)
if(TARGET rawframe_xr)
    set(RAWFRAME_ARENA_HEADSET ON)
    target_link_libraries(rawframe_host_arena PRIVATE rawframe::xr)
endif()
target_compile_definitions(rawframe_host_arena PRIVATE RAWFRAME_ARENA_DRAWS=$<BOOL:${RAWFRAME_ARENA_DRAWS}>
                                                       RAWFRAME_ARENA_HEADSET=$<BOOL:${RAWFRAME_ARENA_HEADSET}>)

if(RAWFRAME_BUILD_TESTS)
    # Sixteen bots join the sample arena game, play, and the run stops in
    # order with every bot admitted. Paths are relative to the repository.
    add_test(NAME arena_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(arena_bots PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bots\":16,\"admitted\":16")
    # Runners' players keep their scores from one arena run to the next.
    add_test(NAME arena_players_saved
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/players_saved.sh $<TARGET_FILE:rawframe_host_arena>
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(arena_players_saved PROPERTIES PASS_REGULAR_EXPRESSION "players kept across runs")
    # A server with room for two players tells a third it is full. The two
    # it admitted may hear it stop as the run ends, when a loaded machine
    # delivers the notice before they count (gate-45, gate-46).
    add_test(NAME arena_full
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena_full.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(arena_full PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bots\":3,\"admitted\":2,\"unavailable\":0,\"serverStopping\":[0-2],\"full\":1,")
    # A game's own admission rule, in Kest, admits bots with the right
    # ticket and tells the others their ticket is invalid.
    add_test(NAME arena_gate_pass
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/gate_pass.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(arena_gate_pass PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bots\":2,\"admitted\":2,.*\"ticketInvalid\":0")
    add_test(NAME arena_gate_nope
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/gate_nope.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(arena_gate_nope PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bots\":2,\"admitted\":0,.*\"ticketInvalid\":2")
    # Sixteen bots play the sample physics game: eleven bodies of the level
    # and one ball for each player are made, and nothing is refused.
    add_test(NAME crates_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/crates.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(crates_bots PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bodiesMade\":27,\"bodiesRemoved\":0,\"bodiesRefused\":0")
    # Eight bots sail Gale: a ship for each, floated and pushed by the
    # sea every tick, and each bot's helm made by the game's sample; their
    # guns fire balls, made and gone again; a ship foundered and
    # launched again is put back in the row, a teleport.
    add_test(NAME gale_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/gale.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(gale_bots PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bots\":8,\"admitted\":8,[^\n]*\"sourceFailures\":0,.*\"bodiesMade\":(9|[1-9][0-9]+),\"bodiesRemoved\":[1-9][0-9]*,\"bodiesRefused\":0,\"teleports\":[0-9]+,\"velocitiesSet\":0,\"impulses\":[1-9][0-9][0-9][0-9]+,")
    # Eight bots dig and build on Quarry: its land, some seven
    # thousand blocks, made from the World's seed and sent whole to every
    # bot, past the 4,096 entities a connection holds by default.
    add_test(NAME quarry_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/quarry.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(quarry_bots PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bots\":8,\"admitted\":8,[^\n]*\"sourceFailures\":0,\"mirroredEntities\":[4-9][0-9][0-9][0-9][0-9],.*\"code\":\"tick_summary\"[^\n]*\"entities\":[5-9][0-9][0-9][0-9]}")
    # Quarry keeps its land between runs: bots change it, the arena
    # saves it, and a server of another seed loads it and keeps it as it
    # was.
    add_test(NAME quarry_saved
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/quarry_saved.sh $<TARGET_FILE:rawframe_host_arena>
                     $<TARGET_FILE:rawframe_host_dedicated_server>
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(quarry_saved PROPERTIES PROCESSORS 2 PASS_REGULAR_EXPRESSION "land kept across runs")
    # Quarry modded: quarry-canyon gives the land its ground through
    # quarry's ground service, composed with the game and played by a
    # server from the same seed as the plain composition.
    add_test(NAME quarry_with_mod
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/quarry_with_mod.sh
                     $<TARGET_FILE:rawframe_host_dedicated_server> $<TARGET_FILE:rawframe_host_cook_tool>
                     $<TARGET_FILE:rawframe_host_build_tool> ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/quarry_with_mod)
    set_tests_properties(quarry_with_mod PROPERTIES PASS_REGULAR_EXPRESSION "mod shaped the land: [0-9]+ to [0-9]+ entities")
    # Stalls' sources cooked into the build tree: its customers' figure,
    # which every run plays from them, and its font and text, read
    # by the drawn run.
    set(TYCOON_CONTENT ${CMAKE_CURRENT_BINARY_DIR}/tycoon_content)
    # Eight bots play Stalls: each joins as an owner and builds stalls,
    # each a static body of the lot beside its ground; customers come and
    # are served, their bodies moved by velocity, never put, along the
    # ways the server's navmesh gives, baked again as stalls go up,
    # steered round each other.
    configure_file(tests/tycoon.conf.in ${CMAKE_CURRENT_BINARY_DIR}/tycoon.conf @ONLY)
    add_test(NAME tycoon_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/tycoon.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(tycoon_bots PROPERTIES
                         FIXTURES_REQUIRED tycoon_content
                         PASS_REGULAR_EXPRESSION "\"bots\":8,\"admitted\":8.*\"bodiesMade\":([3-9]|[1-9][0-9]+),\"bodiesRemoved\":[0-9]+,\"bodiesRefused\":0,\"teleports\":0.*\"code\":\"navigation_summary\"[^\n]*\"bakes\":[1-9][0-9]*,\"bakesRefused\":0,[^\n]*\"searches\":[1-9][0-9]*,\"avoided\":[1-9]")
    add_test(NAME tycoon_cooked
             COMMAND rawframe_host_cook_tool ${PROJECT_SOURCE_DIR}/games/tycoon ${TYCOON_CONTENT}
                     ${CMAKE_CURRENT_BINARY_DIR}/tycoon_cook_cache)
    set_tests_properties(tycoon_cooked PROPERTIES
                         FIXTURES_SETUP tycoon_content
                         PASS_REGULAR_EXPRESSION "failed 0")
    # The prediction runs count ticks confirmed in wall time, so each holds
    # six of ctest's processors: a machine running every preset at once
    # starved them into too few confirmations.
    # One bot predicts its ball: hundreds of ticks confirmed, the few
    # rollbacks those of admission.
    add_test(NAME crates_prediction
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/crates_prediction.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(crates_prediction PROPERTIES
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION "\"confirmed\":[1-9][0-9][0-9],\"rollbacks\":[0-9][0-9]?,")
    # One bot predicts its own ship on Gale's sea: hundreds of ticks
    # confirmed, a ship floated in Kest and resimulated alike, and its
    # broadsides heard as it fires them. Its rollback bound is a real-time
    # one, as Plaza's: a loaded machine's late inputs roll back more, so it
    # is an integration test, played alone in clang-development.
    add_test(NAME gale_prediction
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/gale_prediction.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(gale_prediction PROPERTIES
                         PROCESSORS 6
                         LABELS integration
                         RUN_SERIAL TRUE
                         PASS_REGULAR_EXPRESSION "\"confirmed\":[1-9][0-9][0-9],\"rollbacks\":[0-9][0-9]?,[^\n]*\"effectsDelivered\":[1-9][0-9]*,")
    # Sixteen bots play the sample platformer: nine bodies of the level and
    # one runner for each player are made, and the runners move as
    # characters.
    add_test(NAME runners_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(runners_bots PROPERTIES
                         PASS_REGULAR_EXPRESSION "\"bodiesMade\":25,\"bodiesRemoved\":0,\"bodiesRefused\":0,.*\"characterMoves\":[1-9]")
    # Runners' sources cooked into the build tree: the content its heard
    # and played runs read their sounds from, by identity.
    set(CONTENT ${CMAKE_CURRENT_BINARY_DIR}/runners_content)
    add_test(NAME runners_cooked
             COMMAND rawframe_host_cook_tool ${PROJECT_SOURCE_DIR}/games/runners ${CONTENT}
                     ${CMAKE_CURRENT_BINARY_DIR}/runners_cook_cache)
    set_tests_properties(runners_cooked PROPERTIES
                         FIXTURES_SETUP runners_content
                         PASS_REGULAR_EXPRESSION "failed 0")
    # Runners' cooked content packed into a Build from its receipt, and a
    # process started outside the repository that reads the game itself and
    # its sounds from the Build, named by its Composition: shots are heard.
    # Heard is a peak of at least 0.1 here and below: on a busy machine,
    # where rollbacks replay effects, voices may sum past one.
    add_test(NAME runners_from_build
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners_from_build.sh $<TARGET_FILE:rawframe_host_arena>
                     $<TARGET_FILE:rawframe_host_build_tool> ${PROJECT_SOURCE_DIR} ${CONTENT}
                     ${CMAKE_CURRENT_BINARY_DIR}/runners_from_build)
    set_tests_properties(runners_from_build PROPERTIES
                         FIXTURES_REQUIRED runners_content
                         PASS_REGULAR_EXPRESSION "\"peak\":(0\\.[1-9]|[1-9])[^,]*,\"cues\":[1-9]")
    # Runners composed of two Builds, the game and a Package holding its
    # shot's recording, each cooked, packed, and signed apart: shots are
    # heard with the Package, and without it nothing starts.
    add_test(NAME runners_with_package
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners_with_package.sh $<TARGET_FILE:rawframe_host_arena>
                     $<TARGET_FILE:rawframe_host_cook_tool> $<TARGET_FILE:rawframe_host_build_tool>
                     ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/runners_with_package)
    set_tests_properties(runners_with_package PROPERTIES
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION "\"peak\":(0\\.[1-9]|[1-9])[^,]*,\"cues\":[1-9]")
    # Runners composed with the runners-timers and runners-sting mods, each
    # cooked, packed, and signed apart: the game takes them, the timers join
    # the World, and sting's untrusted handler counts every hit twice; a mod
    # outside the game's Mod API version is refused.
    add_test(NAME runners_with_mod
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners_with_mod.sh $<TARGET_FILE:rawframe_host_arena>
                     $<TARGET_FILE:rawframe_host_cook_tool> $<TARGET_FILE:rawframe_host_build_tool>
                     ${PROJECT_SOURCE_DIR} "${CMAKE_CURRENT_BINARY_DIR}/Çığ Łódź 日本/runners_with_mod")
    set_tests_properties(runners_with_mod PROPERTIES
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION "mod taken: [0-9]+ entities")
    # Runners' text read from its cooked content into one catalog, for a
    # player asking for Turkish.
    configure_file(tests/runners_text.conf.in ${CMAKE_CURRENT_BINARY_DIR}/runners_text.conf @ONLY)
    add_test(NAME runners_text
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/runners_text.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    # Development builds say first how much of the table Turkish covers.
    set(rawframe_runners_coverage "")
    if(NOT RAWFRAME_CONFIGURATION STREQUAL "shipping")
        set(rawframe_runners_coverage
            "\"text_coverage\".*\"locale\":\"tr\",\"translated\":5,\"keys\":5,\"firstMissing\":\"\".*")
    endif()
    set_tests_properties(runners_text PROPERTIES
                         FIXTURES_REQUIRED runners_content
                         PASS_REGULAR_EXPRESSION "${rawframe_runners_coverage}\"text_catalog\".*\"tables\":1,\"translations\":1,\"keys\":5,\"stale\":0,\"locale\":\"tr-TR\",\"default\":\"en\",\"askedBy\":\"configuration\"")
    # Eight bots play runners and the first one's World is heard: its shots
    # and the others' within range sound, its own jumps sound as predicted
    # effects, it winces when hit through its client's own emitter,
    # and the recording is not silent.
    set(RECORD ${CMAKE_CURRENT_BINARY_DIR}/runners_heard.wav)
    configure_file(tests/runners_heard.conf.in ${CMAKE_CURRENT_BINARY_DIR}/runners_heard.conf @ONLY)
    add_test(NAME runners_heard
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/runners_heard.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    # What it hears is counted in wall time, as the prediction runs' ticks
    # are, so it holds six processors as they do: starved under a full
    # check, its first bot heard three shots and was never hit.
    set_tests_properties(runners_heard PROPERTIES
                         FIXTURES_REQUIRED runners_content
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION
                         "\"written\":true,\"frames\":[0-9]+,\"peak\":(0\\.[1-9]|[1-9])[^,]*,\"cues\":[1-9][0-9]*,\"emitterCues\":\"[1-9][0-9]* [1-9][0-9]* 0\",\"effects\":[1-9][^\n]*\"continuous\":[1-9]")
    # Four bots play runners and the first one's canvas is drawn offscreen
    # on the one device: frames are drawn with their sprites, the
    # runners' trails and their shots' sparks, each local player's
    # HUD over its view with its target image and shadow
    # and its score in words in the game's font, drawn
    # from distance fields at its size, and a frame read back
    # shows them. Only where Maul RHI is
    # built; a machine without an adapter skips unless the check requires
    # one.
    if(RAWFRAME_ARENA_DRAWS)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(CAPTURE ${CMAKE_CURRENT_BINARY_DIR}/runners_drawn.tga)
        configure_file(tests/runners_drawn.conf.in ${CMAKE_CURRENT_BINARY_DIR}/runners_drawn.conf @ONLY)
        add_test(NAME runners_drawn
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/runners_drawn.conf
                         "\"code\":\"frames_made\"" 3
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(runners_drawn PROPERTIES
                             FIXTURES_REQUIRED runners_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"ui_drawing_summary\"[^\n]*\"frames\":[1-9][0-9]+,\"framesOnPanel\":0,\"boxes\":[1-9][0-9]+,\"images\":[1-9][0-9]+,[^\n]*\"shadows\":[1-9][0-9]+,\"glyphRuns\":[1-9][0-9]+,\"glyphs\":[1-9][0-9]+,\"glyphRunsWaiting\":0,\"fieldRuns\":[1-9][0-9]*,.*\"code\":\"drawing_summary\"[^\n]*\"frames\":[1-9][0-9]+,[^\n]*\"draws\":[1-9][0-9]+,[^\n]*\"emittersDrawn\":[1-9][0-9]*,\"particlesDrawn\":[1-9][0-9]*,\"particlesLeftOut\":0,\"ribbonsDrawn\":[1-9][0-9]*,\"playerFrames\":[1-9][0-9]*.*\"code\":\"ui_summary\"[^\n]*\"leftOut\":0,\"mostNodes\":20,[^\n]*\"fontsRead\":1,\"texts\":[1-9][0-9]*,\"textsUnknown\":0,\"glyphRuns\":[1-9][0-9]*,\"glyphsLeftOut\":0,.*\"code\":\"frame_summary\"[^\n]*\"readBacks\":[1-9][0-9]*,\"coveredPixels\":[1-9][0-9]*,[^\n]*\"captured\":true")
    endif()
    # A picture too large to read back is drawn without: frames are
    # made past the first asked to be read back.
    if(RAWFRAME_ARENA_DRAWS)
        configure_file(tests/runners_large.conf.in ${CMAKE_CURRENT_BINARY_DIR}/runners_large.conf @ONLY)
        add_test(NAME runners_drawn_large
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/runners_large.conf
                         "\"code\":\"frames_made\"" 2
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(runners_drawn_large PROPERTIES
                             FIXTURES_REQUIRED runners_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"frame_summary\"[^\n]*\"width\":3840,\"height\":2160,\"frames\":([4-9]|[1-9][0-9]+),[^\n]*\"readBacks\":0,[^\n]*\"readBacksTooLarge\":([2-9]|[1-9][0-9]+)"
                             FAIL_REGULAR_EXPRESSION "\"code\":\"frame_failed\"")
    endif()
    # Runners' 16:9 view drawn into a 4:3 picture is letterboxed: the
    # captured picture's bars are the game's slate and its view is not.
    if(RAWFRAME_ARENA_DRAWS)
        set(CAPTURE ${CMAKE_CURRENT_BINARY_DIR}/runners_boxed.tga)
        configure_file(tests/runners_boxed.conf.in ${CMAKE_CURRENT_BINARY_DIR}/runners_boxed.conf @ONLY)
        add_test(NAME runners_boxed
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/boxed_seen.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/runners_boxed.conf ${CAPTURE}
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(runners_boxed PROPERTIES
                             FIXTURES_REQUIRED runners_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION "boxed: 120 of 120 bar rows slate, 0 view rows slate")
    endif()
    # Four bots play runners and the first one's World is played on a null
    # device: its thread renders the mixer, and shots reach the master bus.
    configure_file(tests/runners_played.conf.in ${CMAKE_CURRENT_BINARY_DIR}/runners_played.conf @ONLY)
    add_test(NAME runners_played
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/runners_played.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(runners_played PROPERTIES
                         FIXTURES_REQUIRED runners_content
                         PASS_REGULAR_EXPRESSION "\"backend\":\"Null\",\"rate\":[0-9]+,\"lost\":false,\"callbacks\":[1-9][0-9]+,.*\"peak\":(0\\.[1-9]|[1-9])[^,]*,\"cues\":[1-9]")
    # Runners heard while its sources are recooked: the running client
    # publishes the changed manifest and the shot's new revision replaces
    # the old one, and shots are still heard. The arena, four bots, and a
    # recook run at once, so it holds processors as the other bot runs do:
    # squeezed beside the check's heaviest tests, its World fell behind
    # and the host stopped overloaded.
    # Gale's rock recooked rougher as it plays: its scene reads the game's
    # materials again.
    add_test(NAME gale_recooked
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gale_recooked.sh $<TARGET_FILE:rawframe_host_arena>
                     $<TARGET_FILE:rawframe_host_cook_tool> ${PROJECT_SOURCE_DIR}
                     ${CMAKE_CURRENT_BINARY_DIR}/gale_recooked)
    set_tests_properties(gale_recooked PROPERTIES
                         PROCESSORS 4
                         SKIP_REGULAR_EXPRESSION "skip: no shader toolchain"
                         PASS_REGULAR_EXPRESSION "\"code\":\"materials_reloaded\"[^\n]*\"materials\":[1-9][0-9]*,\"reloads\":1.*\"code\":\"texture_followed\"[^\n]*\"texture\":\"5a2d7e1b9c4f40aa\"")
    add_test(NAME runners_recooked
             COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners_recooked.sh $<TARGET_FILE:rawframe_host_arena>
                     $<TARGET_FILE:rawframe_host_cook_tool> ${PROJECT_SOURCE_DIR}
                     ${CMAKE_CURRENT_BINARY_DIR}/runners_recooked)
    set_tests_properties(runners_recooked PROPERTIES
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION "\"peak\":(0\\.[1-9]|[1-9])[^,]*,\"cues\":[1-9]")
    # Four bots predict their runners: a thousand ticks confirmed, fewer
    # rollbacks than that, their own jumps heard as predicted effects,
    # and no checksum diverged. Alone it rolls back only on
    # admission; a loaded machine, whose inputs reach the server late, more
    # than a hundred times, as plaza's does.
    add_test(NAME runners_prediction
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners_prediction.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(runners_prediction PROPERTIES
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION
                         "\"confirmed\":[1-9][0-9][0-9][0-9],\"rollbacks\":[0-9]?[0-9]?[0-9],.*\"effectsDelivered\":[1-9]"
                         FAIL_REGULAR_EXPRESSION "\"checksumsDiverged\":[1-9]")
    add_test(NAME runners_rollback_alarm
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners_rollback_alarm.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(runners_rollback_alarm PROPERTIES
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION "rollback_rate_alarm.*\"rollbackAlarms\":[1-9]")
    if(NOT RAWFRAME_SHIPPING)
        # Every record sent is found diverged, none is taken for verified,
        # and the players stay; both sides' captures of a diverged record
        # differ in the drill's one bit.
        add_test(NAME runners_divergence_drill
                 COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/runners_divergence_drill.sh $<TARGET_FILE:rawframe_host_arena>
                         ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/runners_divergence_drill)
        set_tests_properties(runners_divergence_drill PROPERTIES
                             PROCESSORS 6
                             PASS_REGULAR_EXPRESSION "captured both sides of [1-9][0-9]* diverged records")
    endif()
    # The plaza's sources cooked into the build tree: its mound's mesh.
    set(PLAZA_CONTENT ${CMAKE_CURRENT_BINARY_DIR}/plaza_content)
    add_test(NAME plaza_cooked
             COMMAND rawframe_host_cook_tool ${PROJECT_SOURCE_DIR}/games/plaza ${PLAZA_CONTENT}
                     ${CMAKE_CURRENT_BINARY_DIR}/plaza_cook_cache)
    set_tests_properties(plaza_cooked PROPERTIES
                         FIXTURES_SETUP plaza_content
                         PASS_REGULAR_EXPRESSION "failed 0")
    configure_file(tests/plaza.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza.conf @ONLY)
    # A dedicated server of the plaza reading this content, for every test
    # that runs one: the client's, Studio's, the author tool's, and the
    # debug adapter's, on every machine, Xvfb or not.
    configure_file(tests/plaza_server.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_server.conf @ONLY)
    configure_file(tests/plaza_prediction.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_prediction.conf @ONLY)
    # Sixteen bots play the sample 3D game: fourteen bodies of the plaza, its
    # mound a cooked mesh among them, its gate's hinge, and one walker for
    # each player are made, and the walkers move as characters. The blade's
    # swing is played from its cooked graph, and its body carried to its
    # bone by kinematic targets, never teleported. Eight strollers walk by
    # root motion through their blend space, their heads turned by a stage
    # the server runs; a client's presented World plays those nine and
    # each walker's figure, twenty-five.
    add_test(NAME plaza_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/plaza.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(plaza_bots PROPERTIES
                         FIXTURES_REQUIRED plaza_content
                         PASS_REGULAR_EXPRESSION "\"bodiesMade\":33,\"bodiesRemoved\":0,\"bodiesRefused\":0,\"teleports\":0,.*\"targets\":[1-9][0-9]*,\"characterMoves\":[1-9][0-9]*,\"jointsMade\":1,\"jointsRemoved\":0,\"jointsRefused\":0.*\"instancesMade\":25,\"instancesRemoved\":0,\"animatorsRefused\":0,.*\"rootMotions\":[1-9][0-9]*,\"stagesRun\":[1-9][0-9]*")
    # Two bots play the sample 3D game while the first one's mirrored World
    # is seen in 3D: its client dresses every body it mirrors by its
    # shape, the mound as the game's own mesh (the strollers' figure the
    # third, the walkers' too, lowered), and sees them through its
    # walker's camera; every model is drawn or culled, none malformed or of
    # a mesh unknown; the strollers' lanterns light the frames;
    # the monitor's lens is seen into its render texture on demand, its
    # picture kept between; and no record
    # loses fields past the 32 a record carries.
    configure_file(tests/plaza_seen.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_seen.conf @ONLY)
    add_test(NAME plaza_seen
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/plaza_seen.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(plaza_seen PROPERTIES
                         FIXTURES_REQUIRED plaza_content
                         FAIL_REGULAR_EXPRESSION "\"truncated\""
                         PASS_REGULAR_EXPRESSION "\"frames\":[1-9][0-9]+,\"framesViewed\":[1-9][0-9]+,\"viewWidth\":1280,\"viewHeight\":720,\"modelsDrawn\":[1-9][0-9]+,\"culled\":[1-9][0-9]*,\"hidden\":[0-9]+,\"malformed\":0,\"unknownMeshes\":0,\"overLimit\":0,\"mostDraws\":[1-9][0-9]*,\"gameMeshes\":3,\"gameMaterials\":7,\"unknownMaterials\":0,\"materialTextures\":2,\"texturesReady\":2,\"pictures\":2,\"picturesReady\":2,\"lightsLit\":[1-9][0-9]*,\"lightsCulled\":[0-9]+,\"lightsOverLimit\":0,\"clusterOverflow\":0.*\"code\":\"scene_views_summary\"[^\n]*\"drawn\":[1-9][0-9]*,\"kept\":[1-9][0-9]+,\"missed\":[0-9]+,\"leftOut\":0,\"refused\":0")
    # At the low quality, the paving samples no texture: the planks
    # are the one texture read.
    configure_file(tests/plaza_seen_low.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_seen_low.conf @ONLY)
    add_test(NAME plaza_seen_low
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/plaza_seen_low.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(plaza_seen_low PROPERTIES
                         FIXTURES_REQUIRED plaza_content
                         PASS_REGULAR_EXPRESSION "\"gameMaterials\":7,\"unknownMaterials\":0,\"materialTextures\":1,\"texturesReady\":1,\"pictures\":2,")
    if(RAWFRAME_ARENA_DRAWS)
        # The plaza drawn on the one device offscreen: frames drawn,
        # its models in instanced calls, its meshes uploaded once each, its
        # ambient occlusion found, the monitor's lens drawn into its
        # render texture, and a picture read back lit in many shades;
        # the bots wander, so the last may be a camera against the ramp;
        # and the strollers' figures skinned as their animators
        # pose them. One frame in three is refused, and nothing is missing for it.
        set(CAPTURE ${CMAKE_CURRENT_BINARY_DIR}/plaza_drawn.tga)
        configure_file(tests/plaza_drawn.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_drawn.conf @ONLY)
        add_test(NAME plaza_drawn
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/plaza_drawn.conf
                         "\"code\":\"frames_made\"" 10
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(plaza_drawn PROPERTIES
                             FIXTURES_REQUIRED plaza_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"scene_drawing_summary\"[^\n]*\"frames\":[1-9][0-9]+,[^\n]*\"models\":[1-9][0-9]+,\"modelsSkinned\":[1-9][0-9]*,\"drawCalls\":[1-9][0-9]+,\"modelsLeftOut\":0,\"meshesUploaded\":([3-9]|1[0-9]),[^\n]*\"emittersDrawn\":[1-9][0-9]*,\"particlesDrawn\":[1-9][0-9]+,\"particlesLeftOut\":0,\"ribbonsDrawn\":[1-9][0-9]+,\"viewFrames\":[1-9][0-9]*.*\"code\":\"scene_effects_summary\"[^\n]*\"framesOccluded\":[1-9][0-9]+,[^\n]*\"postProcessesRun\":[1-9][0-9]+,\"postProcessesLeftOut\":0.*\"code\":\"frame_summary\"[^\n]*\"readBacks\":[1-9][0-9]*,[^\n]*\"mostColors\":[1-9][0-9][0-9]+,[^\n]*\"captured\":true.*\"code\":\"frames_left_out\"[^\n]*\"limits\":\"render.refuse_every\"")
        # The plaza as a player's window has it, its picture made beside the next
        # steps (host.drawing_beside): no picture is kept, which would have all
        # in one row. Its figures walk while they are drawn.
        configure_file(tests/plaza_beside.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_beside.conf @ONLY)
        add_test(NAME plaza_beside
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/plaza_beside.conf
                         "\"code\":\"frames_made\"" 5
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(plaza_beside PROPERTIES
                             FIXTURES_REQUIRED plaza_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"iteration_summary\"[^\n]*\"picturesBeside\":[1-9].*\"code\":\"scene_drawing_summary\"[^\n]*\"modelsSkinned\":[1-9][0-9]*,[^\n]*\"modelsLeftOut\":0,")
        # The plaza where the headset's runtime is absent, played flat and
        # drawn offscreen all the same; the headset itself is the client's
        # integration test. The configuration names a runtime that does not
        # exist.
        set(RAWFRAME_TEST_XR_RUNTIME "xr.runtime = no_runtime.json")
        configure_file(tests/plaza_headset.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_headset_absent.conf @ONLY)
        unset(RAWFRAME_TEST_XR_RUNTIME)
        if(RAWFRAME_ARENA_HEADSET)
            # Drawn flat where no runtime answers: any frame shows it, however
            # few a loaded machine draws (nine in a check rebuilding every
            # tree).
            add_test(NAME plaza_headset_absent
                     COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                             $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/plaza_headset_absent.conf
                             "\"code\":\"frames_made\"" 2
                     WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
            # A runtime named by the environment is ignored and said to be;
            # the one the configuration names does not exist.
            set_tests_properties(plaza_headset_absent PROPERTIES
                                 FIXTURES_REQUIRED plaza_content
                                 ENVIRONMENT "XR_RUNTIME_JSON=${CMAKE_CURRENT_BINARY_DIR}/elsewhere.json"
                                 SKIP_REGULAR_EXPRESSION "skip: no device"
                                 PASS_REGULAR_EXPRESSION
                                 "\"code\":\"xr_overrides_ignored\"[^\n]*\"variables\":\"XR_RUNTIME_JSON\".*\"code\":\"xr_unavailable\".*\"code\":\"scene_drawing_summary\"[^\n]*\"frames\":[1-9][0-9]*,.*\"code\":\"frame_summary\"[^\n]*\"width\":320,\"height\":180,[^\n]*\"headsetFrames\":0")
        endif()
        # A view too large for its device drawn at a falling render scale:
        # the scale changes to one lower than the whole, and the run
        # stops once it has. It needs a software rasterizer, which macOS
        # has none of.
        if(NOT APPLE)
            configure_file(tests/plaza_scaled.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_scaled.conf @ONLY)
            add_test(NAME plaza_scaled
                     COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                             $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/plaza_scaled.conf
                             "\"code\":\"render_scale_changed\""
                     WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
            set_tests_properties(plaza_scaled PROPERTIES
                                 FIXTURES_REQUIRED plaza_content
                                 SKIP_REGULAR_EXPRESSION "skip: no device"
                                 PASS_REGULAR_EXPRESSION
                                 "\"code\":\"render_scale_changed\"[^\n]*\"from\":100,\"to\":([2-9][05]),"
                                 FAIL_REGULAR_EXPRESSION "\"code\":\"frame_failed\"")
        endif()
        # Two bots play Stalls while the first one's view is drawn: the
        # lot, the stalls, and its cursor as models seen from above, its
        # coins' words given in the game's font and drawn, and a picture
        # read back.
        set(CAPTURE ${CMAKE_CURRENT_BINARY_DIR}/tycoon_drawn.tga)
        configure_file(tests/tycoon_drawn.conf.in ${CMAKE_CURRENT_BINARY_DIR}/tycoon_drawn.conf @ONLY)
        add_test(NAME tycoon_drawn
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/tycoon_drawn.conf
                         "\"code\":\"frames_made\"" 10
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(tycoon_drawn PROPERTIES
                             FIXTURES_REQUIRED tycoon_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"scene_drawing_summary\"[^\n]*\"models\":[1-9][0-9]+,[^\n]*\"modelsLeftOut\":0,.*\"code\":\"ui_drawing_summary\"[^\n]*\"glyphRuns\":[1-9][0-9]+,\"glyphs\":[1-9][0-9]+,\"glyphRunsWaiting\":0.*\"code\":\"ui_summary\"[^\n]*\"leftOut\":0,[^\n]*\"fontsRead\":1,\"texts\":[1-9][0-9]*,\"textsUnknown\":0,\"glyphRuns\":[1-9][0-9]*,\"glyphsLeftOut\":0,.*\"code\":\"frame_summary\"[^\n]*\"readBacks\":[1-9][0-9]*,[^\n]*\"colors\":[1-9][0-9]+,\"captured\":true")
        # Both bots' scenes drawn split-screen: each local player's
        # view drawn into its half, and the picture read back in many
        # shades. The second's frames are not required: under a loaded full
        # check its bot may not see its World in the run; the views'
        # placement is the GPU tests'.
        set(CAPTURE ${CMAKE_CURRENT_BINARY_DIR}/plaza_split.tga)
        configure_file(tests/plaza_split.conf.in ${CMAKE_CURRENT_BINARY_DIR}/plaza_split.conf @ONLY)
        # The Lighting Test, the constitution's lighting fixture:
        # cooked, drawn offscreen, and its last frame read for each lamp's
        # light: the red, green, and blue points, the spot, and the glow;
        # its view occluding, blooming, reflecting, and shading contacts.
        set(LIGHTING_CONTENT ${CMAKE_CURRENT_BINARY_DIR}/lighting_content)
        add_test(NAME lighting_cooked
                 COMMAND rawframe_host_cook_tool ${PROJECT_SOURCE_DIR}/games/lighting ${LIGHTING_CONTENT}
                         ${CMAKE_CURRENT_BINARY_DIR}/lighting_cook_cache)
        set_tests_properties(lighting_cooked PROPERTIES FIXTURES_SETUP lighting_content PASS_REGULAR_EXPRESSION "failed 0")
        set(CAPTURE ${CMAKE_CURRENT_BINARY_DIR}/lighting_drawn.tga)
        configure_file(tests/lighting_drawn.conf.in ${CMAKE_CURRENT_BINARY_DIR}/lighting_drawn.conf @ONLY)
        add_test(NAME lighting_drawn
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/lighting_seen.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/lighting_drawn.conf ${CAPTURE}
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(lighting_drawn PROPERTIES
                             FIXTURES_REQUIRED lighting_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"scene_drawing_summary\"[^\n]*\"modelsLeftOut\":0,[^\n]*\"probesDrawn\":[1-9][0-9]*,.*\"code\":\"scene_effects_summary\"[^\n]*\"framesOccluded\":[1-9][0-9]*,\"framesBloomed\":[1-9][0-9]*,\"framesReflected\":[1-9][0-9]*,[^\n]*\"framesContactShadowed\":[1-9][0-9]*,.*\"code\":\"scene_summary\"[^\n]*\"gameMaterials\":14,\"unknownMaterials\":0,[^\n]*\"picturesReady\":2,\"lightsLit\":[1-9][0-9]*,[^\n]*\"shadowSquares\":[1-9][0-9]*,.*lit by every lamp")
        # Shore: its water, a material as thick as the way to what lies
        # behind it, cooked by the toolchain and drawn by the renderer.
        set(SHORE_CONTENT ${CMAKE_CURRENT_BINARY_DIR}/shore_content)
        configure_file(tests/shore_drawn.conf.in ${CMAKE_CURRENT_BINARY_DIR}/shore_drawn.conf @ONLY)
        add_test(NAME shore_drawn
                 COMMAND ${RAWFRAME_SHELL} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cooked_drawn.sh
                         $<TARGET_FILE:rawframe_host_cook_tool> ${PROJECT_SOURCE_DIR}/games/shore ${SHORE_CONTENT}
                         ${CMAKE_CURRENT_BINARY_DIR}/shore_cook_cache ${Python3_EXECUTABLE}
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/shore_drawn.conf
                         "\"code\":\"frames_made\"" 10
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(shore_drawn PROPERTIES
                             SKIP_REGULAR_EXPRESSION "skip: no device;skip: no shader toolchain"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"scene_drawing_summary\"[^\n]*\"modelsLeftOut\":0,.*\"code\":\"scene_summary\"[^\n]*\"gameMaterials\":5,\"unknownMaterials\":0,")
        # Shore again, held still: two players side by side who look one way,
        # its water a mirror to both, against one alone. What a view keeps,
        # counts or tells for itself is found by the two not being as one.
        add_test(NAME shore_views
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/views_seen.py
                         $<TARGET_FILE:rawframe_host_cook_tool> $<TARGET_FILE:rawframe_host_arena>
                         ${PROJECT_SOURCE_DIR}/games/shore ${CMAKE_CURRENT_BINARY_DIR}/shore_views ${RAWFRAME_SHELL}
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(shore_views PROPERTIES
                             SKIP_REGULAR_EXPRESSION "skip: no device;skip: no shader toolchain"
                             PASS_REGULAR_EXPRESSION "two views are as one")
        add_test(NAME plaza_split
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/drawn.py
                         $<TARGET_FILE:rawframe_host_arena> ${CMAKE_CURRENT_BINARY_DIR}/plaza_split.conf
                         "\"code\":\"frames_made\"" 12
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
        set_tests_properties(plaza_split PROPERTIES
                             FIXTURES_REQUIRED plaza_content
                             SKIP_REGULAR_EXPRESSION "skip: no device"
                             PASS_REGULAR_EXPRESSION
                             "\"code\":\"scene_drawing_summary\"[^\n]*\"frames\":[1-9][0-9]*,[^\n]*\"regionFrames\":[1-9][0-9]+.*\"code\":\"scene_summary\"[^\n]*\"players\":2,\"playerFrames\":[0-9]+.*\"code\":\"frame_summary\"[^\n]*\"readBacks\":[1-9][0-9]*,[^\n]*\"colors\":[1-9][0-9][0-9]+,\"captured\":true")
    endif()
    # Four bots predict their walkers in 3D: at least a thousand ticks
    # confirmed, fewer rollbacks than that, and no checksum diverged. Run
    # alone it rolls back some thirty times; a prediction that missed every
    # tick would roll back each. Its bound is a real-time one, which a
    # loaded machine's late inputs pass (over a thousand rollbacks in a
    # debug tree at full load), so it is an integration test, played alone
    # in clang-development.
    add_test(NAME plaza_prediction
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/plaza_prediction.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(plaza_prediction PROPERTIES
                         FIXTURES_REQUIRED plaza_content
                         PROCESSORS 6
                         LABELS integration
                         RUN_SERIAL TRUE
                         PASS_REGULAR_EXPRESSION "\"confirmed\":[1-9][0-9][0-9][0-9],\"rollbacks\":[0-9]?[0-9]?[0-9],"
                         FAIL_REGULAR_EXPRESSION "\"checksumsDiverged\":[1-9]")
    # The ledges level cooked into the build tree: sixteen bots play
    # on its tiles, one static body of the level's solid runs, among twelve
    # crates its scatter strews and a lift riding a closed spline,
    # and one bot predicts its ball among the same tiles, read by
    # its client: mispredicting where it meets the crates the server moves,
    # as plaza's walkers do, and never diverging.
    set(LEDGES_CONTENT ${CMAKE_CURRENT_BINARY_DIR}/ledges_content)
    add_test(NAME ledges_cooked
             COMMAND rawframe_host_cook_tool ${PROJECT_SOURCE_DIR}/games/ledges ${LEDGES_CONTENT}
                     ${CMAKE_CURRENT_BINARY_DIR}/ledges_cook_cache)
    set_tests_properties(ledges_cooked PROPERTIES
                         FIXTURES_SETUP ledges_content
                         PASS_REGULAR_EXPRESSION "failed 0")
    configure_file(tests/ledges.conf.in ${CMAKE_CURRENT_BINARY_DIR}/ledges.conf @ONLY)
    configure_file(tests/ledges_prediction.conf.in ${CMAKE_CURRENT_BINARY_DIR}/ledges_prediction.conf @ONLY)
    add_test(NAME ledges_bots
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/ledges.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(ledges_bots PROPERTIES
                         FIXTURES_REQUIRED ledges_content
                         PASS_REGULAR_EXPRESSION "\"bodiesMade\":30,\"bodiesRemoved\":0,\"bodiesRefused\":0,.*\"targets\":[1-9][0-9]*,.*\"code\":\"spline_summary\"[^\n]*\"measured\":1}")
    add_test(NAME ledges_prediction
             COMMAND rawframe_host_arena --config ${CMAKE_CURRENT_BINARY_DIR}/ledges_prediction.conf
             WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    set_tests_properties(ledges_prediction PROPERTIES
                         FIXTURES_REQUIRED ledges_content
                         PROCESSORS 6
                         PASS_REGULAR_EXPRESSION "\"confirmed\":[1-9][0-9][0-9],\"rollbacks\":[0-9]?[0-9]?[0-9],"
                         FAIL_REGULAR_EXPRESSION "\"checksumsDiverged\":[1-9]")
endif()
