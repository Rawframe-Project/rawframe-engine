# 3D physics in the World through Maul3D: the physics
# components, the step system, and the participant that adds them for a game
# with 3D physics. Maul3D is linked privately, so no header above this
# module can include it.
rawframe_module(NAME physics3d
    SOURCES src/attachments.cpp src/characters.cpp src/components.cpp src/contacts.cpp src/drives.cpp src/geometry.cpp
            src/joints.cpp src/kept.cpp src/meshes.cpp
            src/participant.cpp src/physics.cpp src/probes.cpp src/walks.cpp
    DEPS terrain mesh physics wind world_runtime world_snapshot world composition schema execution diagnostics result base
)
target_link_libraries(rawframe_physics3d PRIVATE maul3d::maul3d)

rawframe_module_tests(NAME physics3d SOURCES tests/character_test.cpp tests/joint_test.cpp tests/laws_test.cpp tests/physics_test.cpp tests/state_test.cpp)
# A World restored, stepped and captured an input: fewer runs.
rawframe_module_fuzz(NAME physics3d TARGET state RUNS 500 MAX_LEN 128 SOURCES tests/fuzz_state.cpp)
