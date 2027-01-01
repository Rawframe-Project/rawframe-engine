# 2D physics in the World through Maul2D: the physics
# components, the step system, and the participant that adds them for a game
# with physics. Maul2D is linked privately, so no header above this module
# can include it.
rawframe_module(NAME physics2d
    SOURCES src/attachments.cpp src/characters.cpp src/components.cpp src/drives.cpp src/joints.cpp src/kept.cpp src/participant.cpp
            src/physics.cpp src/walks.cpp
    DEPS tilemap physics wind world_runtime world_snapshot world composition schema execution diagnostics result base
)
target_link_libraries(rawframe_physics2d PRIVATE maul2d::maul2d)

rawframe_module_tests(NAME physics2d SOURCES tests/character_test.cpp tests/laws_test.cpp tests/physics_test.cpp tests/state_test.cpp)
# A World restored, stepped and captured an input: fewer runs.
rawframe_module_fuzz(NAME physics2d TARGET state RUNS 500 MAX_LEN 128 SOURCES tests/fuzz_state.cpp)
